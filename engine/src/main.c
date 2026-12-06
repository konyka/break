#include <apps/engine_demo.h>
#include <engine.h>
#include <rhi/rhi.h>
#include "rhi/rhi_rollout.h"
#include <rhi/rhi_native_vulkan.h>
#include <renderer/camera.h>
#include <renderer/cull.h>
#include <renderer/csm.h>
#include <renderer/frustum_cull.h>
#include <renderer/skybox.h>
#include <renderer/particles.h>
#include <renderer/terrain.h>
#include <renderer/water.h>
#include <renderer/lighting.h>
#include <renderer/post_process.h>
#include <renderer/ssao.h>
#include <renderer/taa.h>
#include <renderer/ssr.h>
#include <renderer/dof.h>
#include <renderer/volumetric.h>
#include <renderer/tonemap.h>
#include <renderer/deferred.h>
#include <renderer/point_shadow.h>
#include <renderer/fxaa.h>
#include <renderer/ssgi.h>
#include <renderer/lens_flare.h>
#include <renderer/sharpen.h>
#include <renderer/motion_blur.h>
#include <renderer/contact_shadow.h>
#include <renderer/sss.h>
#include <renderer/upscale.h>
#include <renderer/color_grade.h>
#include <renderer/god_rays.h>
#include <renderer/debug_viz.h>
#include <renderer/lens_effects.h>
#include <renderer/cinematic.h>
#include <renderer/lod.h>
#include <renderer/lod_gen.h>
#include <renderer/lod_cache.h>
#include <renderer/lod_skin.h>
#include <renderer/combined_post_process.h>
#include <renderer/motion_history.h>
#include <renderer/occlusion_cull.h>
#include <scene/scene_serial.h>
#include <scene/scene_state.h>
#include <core/string.h>
#include <core/shader_io.h>
#include <renderer/indirect_draw.h>
#include <renderer/gpucull.h>
#include <asset/asset.h>
#include <asset/hotreload.h>
#include <asset/async_loader.h>
#include <asset/vfs.h>
#include <ecs/ecs.h>
#include <ecs/ecs_system.h>
#include <physics/physics.h>
#include <physics/character.h>
#include <physics/physics_task.h>
#include <task/task.h>
#include <audio/audio.h>
#include <audio/audio_stream.h>
#include <ui/debug_ui.h>
#include <ui/imgui.h>
#include <platform/input.h>
#include <platform/time.h>
#include <platform/platform_cpu.h>
#include <renderer/spec_preset.h>
#include <asset/mipmap_stream.h>
#include <core/alloc.h>
#include <script/script.h>
#include <script/script_lua.h>
#include <animation/skeleton.h>
#include <animation/animation.h>
#include <network/net_replication.h>
#include <network/network.h>
#include <core/localization.h>
#include <core/log.h>
#include <core/profiler.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static int cmp_f32(const void *a, const void *b) {
    f32 fa = *(const f32 *)a, fb = *(const f32 *)b;
    return (fa > fb) - (fa < fb);
}

/* R428: input is now RGBA (rhi_screenshot outputs 4 bytes/pixel in both
 * backends); alpha is dropped when writing the 24-bit BMP. */
static void save_bmp(const char *path, u32 w, u32 h, const u8 *rgba) {
    u32 row_sz = w * 3;
    u32 pad = (4 - (row_sz % 4)) % 4;
    u32 stride = row_sz + pad;
    u32 img_sz = stride * h;
    u8 hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    u32 fsize = 54 + img_sz;
    memcpy(hdr + 2, &fsize, 4);
    hdr[10] = 54; hdr[14] = 40;
    memcpy(hdr + 18, &w, 4);
    memcpy(hdr + 22, &h, 4);
    hdr[26] = 1; hdr[28] = 24;
    memcpy(hdr + 34, &img_sz, 4);
    memcpy(hdr + 38, &(u32){2835}, 4);
    memcpy(hdr + 42, &(u32){2835}, 4);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    u8 *row_buf = (u8 *)malloc(row_sz > 0 ? row_sz : 1);
    bool bmp_ok = fwrite(hdr, 1, 54, f) == 54 && row_buf != NULL;
    u8 padding[3] = {0};
    for (u32 y = 0; y < h && bmp_ok; y++) {
        const u8 *row = rgba + (usize)(h - 1 - y) * w * 4u;
        for (u32 x = 0; x < w; x++) memcpy(row_buf + x * 3, row + x * 4, 3);
        bmp_ok = fwrite(row_buf, 1, row_sz, f) == row_sz;
        if (bmp_ok && pad) bmp_ok = fwrite(padding, 1, pad, f) == (usize)pad;
    }
    free(row_buf);
    fclose(f);
    if (!bmp_ok) LOG_WARN("BMP write: partial write failure for %s", path);
}

/* R577: F12 defers the capture into the next frame — rhi_screenshot is legal
 * only while a swapchain image is acquired (frame_begin..present). */
static bool g_screenshot_pending = false;

/* R445: screenshot helper shared by the F12 key and BREAK_SCREENSHOT. The file
 * counter scans for existing screenshot_N.bmp on first use so repeated runs
 * never overwrite earlier captures. */
static void demo_save_screenshot(RHIDevice *dev, u32 w, u32 h) {
    if (!dev || w == 0 || h == 0) return;
    if (!rhi_screenshot_region_validate(0, 0, w, h, w, h, (usize)-1)) return;
    /* R428: (a) w*h*4 (~3.7MB at 720p RGBA) never fits the 256KB frame_arena —
     * malloc; (b) backends output RGBA, so size for 4 bytes/pixel. */
    usize pix_bytes = (usize)w * (usize)h * 4u;
    u8 *pixels = (u8 *)malloc(pix_bytes);
    if (!pixels) return;
    if (!rhi_screenshot(dev, 0, 0, w, h, pixels, pix_bytes)) {
        free(pixels);
        return;
    }
    /* No row flip here: rhi_screenshot hands back top-down rows on every
     * backend (see the contract in rhi.h) and save_bmp already emits BMP
     * rows bottom-up. The extra in-place flip this used to do cancelled
     * save_bmp's own, which mirrored every capture — and hid the mirrored
     * debug UI, since the UI is part of the same frame. */
    /* R446: swap R/B on both backends — rhi_screenshot delivers RGBA byte
     * order (GL glReadPixels GL_RGBA; VK explicitly swizzles BGRA->RGBA per
     * the R425 contract) while 24-bit BMP stores B,G,R. Every GL and VK
     * screenshot before this had red/blue swapped; a pure-red shader probe
     * proved it (came out blue in the BMP). */
    for (usize i = 0; i < (usize)w * (usize)h * 4u; i += 4u) {
        u8 t = pixels[i];
        pixels[i] = pixels[i + 2u];
        pixels[i + 2u] = t;
    }
    static i32 next_id = -1;
    if (next_id < 0) {
        next_id = 0;
        char probe[64];
        for (;;) {
            snprintf(probe, sizeof(probe), "screenshot_%d.bmp", next_id);
            FILE *f = fopen(probe, "rb");
            if (!f) break;
            fclose(f);
            next_id++;
        }
    }
    char spath[64];
    snprintf(spath, sizeof(spath), "screenshot_%d.bmp", next_id++);
    save_bmp(spath, w, h, pixels);
    LOG_INFO("Screenshot saved: %s (%ux%u)", spath, w, h);
    free(pixels);
}

enum {
    COMP_TRANSFORM   = 1,
    COMP_RIGID_BODY  = 2,
    COMP_MESH_REF    = 3,
};

typedef struct { f32 pos[3]; } CTransform;
typedef struct { PhysicsBodyHandle physics_id; } CRigidBody;
typedef struct { u32 mesh_index; } CMeshRef;

/* R600: mirrors the unconditional ForwardTemporal block the blinn_phong family
 * declares — {vec3 u_camera_pos; float pad; mat4 u_prev_vp; mat4
 * u_prev_model}. std140 and the D3D12 sidecar's cbuffer agree member for
 * member, so the same bytes feed all three backends. The camera position
 * LEADS so a stale rebind can never feed a zeroed camera to a shader that
 * expects the temporal pair (R589's rule). This buffer is deliberately NOT
 * rs->clustered_proj_ubo: the clustered family reads that one at a different
 * layout and must keep it. */
typedef struct {
    f32  cam_pos[3];
    f32  cam_pad;
    Mat4 prev_vp;
    Mat4 prev_model;
    /* R632: the instanced variant's lighting uniforms. They live here rather
     * than in the push block because D3D12's rhi_cmd_set_uniform_* only
     * writes root constants, and the instanced pass needs six push-block
     * words plus two mat4 -- 320 bytes, past the 244-byte ceiling two
     * descriptor tables leave (R616). Appending AFTER prev_model is what
     * makes this safe: the blinn_phong family reads u_camera_pos@0 and
     * u_prev_vp@16, and neither moves. */
    f32  light_dir[3];
    f32  light_dir_pad;
    f32  light_color[3];
    f32  light_color_pad;
    f32  ambient[3];
    f32  ambient_pad;
} ForwardTemporalUbo;

/* R655: the D3D12 clustered sidecar's b1 cbuffer (ClusterFrame in
 * pbr_clustered_hlsl.{vert,frag}). The frame constants cannot ride the push
 * block there -- 17 descriptor tables leave 47 root DWORDs -- so
 * forward_clustered_bind_frame fills this and binds it at b1. GL/VK keep the
 * {prev_vp, prev_model, proj} + factor tables layout of clustered_proj_ubo. */
typedef struct {
    Mat4 prev_vp;
    Mat4 prev_model;
    Mat4 proj;
    f32  camera_pos[4];
    f32  ambient[4];
    f32  fog_color[4];
    f32  fog[4];          /* near, far, underwater, pom */
    f32  screen[4];       /* w, h, near, far */
    f32  counts[4];       /* point, dir, shadow_bias, - */
    f32  far_planes[4];
} ClusterFrameUbo;

/* Writes the blinn forward path's frame UBO in one shot. Every path that draws
 * a blinn_phong shader must call this and bind the buffer: the camera position
 * lives there now, not in the push block, so a path that forgets renders with a
 * zeroed view vector. prev_model is identity here — mega verts are world-space
 * and static nodes match the blinn approximation; the instanced variant reads
 * per-instance prev_model from its SSBO. */
static void forward_temporal_ubo_write(RHIDevice *device, RHIBuffer ubo,
                                      const Vec3 *cam_pos,
                                      const Mat4 *prev_vp) {
    ForwardTemporalUbo data;
    if (!rhi_handle_valid(ubo) || cam_pos == NULL || prev_vp == NULL) return;
    memset(&data, 0, sizeof(data));
    data.cam_pos[0] = cam_pos->e[0];
    data.cam_pos[1] = cam_pos->e[1];
    data.cam_pos[2] = cam_pos->e[2];
    data.cam_pad = 0.0f;
    data.prev_vp = *prev_vp;
    data.prev_model = mat4_identity();
    rhi_buffer_update(device, ubo, &data, sizeof(data));
}

/* R632: the same block with the instanced pass's lighting uniforms filled in.
 * The blinn forward path calls forward_temporal_ubo_write and never reads
 * them; sharing one buffer means there is a single temporal block to bind on
 * every backend, and the members are appended so neither variant disturbs
 * the other's offsets. */
static void forward_temporal_ubo_write_lit(RHIDevice *device, RHIBuffer ubo,
                                          const Vec3 *cam_pos,
                                          const Mat4 *prev_vp,
                                          const Vec3 *light_dir,
                                          const Vec3 *light_color,
                                          const Vec3 *ambient) {
    ForwardTemporalUbo data;
    if (!rhi_handle_valid(ubo) || cam_pos == NULL || prev_vp == NULL ||
        light_dir == NULL || light_color == NULL || ambient == NULL) return;
    memset(&data, 0, sizeof(data));
    data.cam_pos[0] = cam_pos->e[0];
    data.cam_pos[1] = cam_pos->e[1];
    data.cam_pos[2] = cam_pos->e[2];
    data.prev_vp = *prev_vp;
    data.prev_model = mat4_identity();
    data.light_dir[0] = light_dir->e[0];
    data.light_dir[1] = light_dir->e[1];
    data.light_dir[2] = light_dir->e[2];
    data.light_color[0] = light_color->e[0];
    data.light_color[1] = light_color->e[1];
    data.light_color[2] = light_color->e[2];
    data.ambient[0] = ambient->e[0];
    data.ambient[1] = ambient->e[1];
    data.ambient[2] = ambient->e[2];
    rhi_buffer_update(device, ubo, &data, sizeof(data));
}

/* ECS system: copy simulated rigid-body positions back into transforms and
 * respawn anything that fell out of the world. Each entity touches only its own
 * physics body (unique physics_id), so chunks dispatch safely across workers. */
/* R694: physics runs at a fixed PHYS_FIXED_DT; the rendered transform is the
 * body position interpolated between the last two steps by g_phys_alpha
 * (accumulator remainder / step). g_phys_prev_pos holds each body's position
 * before the last step of this frame; NULL (no step yet / OOM) means "use the
 * current position" -- the pre-R694 behavior. */
/* 1/60: the engine's design rate (EngineConfig target_fps 60). The
 * integrator applies its 0.98 velocity damping once per step, so the step
 * size sets the terminal fall speed (~8 m/s at 60 Hz, ~4 at 120 Hz); 60 Hz
 * keeps the motion the demo was tuned for, now independent of render fps. */
#define PHYS_FIXED_DT     (1.0f / 60.0f)
#define PHYS_MAX_SUBSTEPS 8u
static Vec3 *g_phys_prev_pos = NULL;
static u32   g_phys_prev_cap = 0u;
static u32   g_phys_prev_count = 0u;
static f32   g_phys_alpha = 1.0f;

static void sys_sync_transform_from_physics(EcsChunkView *v, void *user) {
    PhysicsWorld *physics = (PhysicsWorld *)user;
    CTransform *xs = (CTransform *)ecs_chunk_column(v, COMP_TRANSFORM);
    CRigidBody *rs = (CRigidBody *)ecs_chunk_column(v, COMP_RIGID_BODY);
    if (!xs || !rs) return;
    for (u32 i = 0; i < v->count; i++) {
        PhysicsBodyHandle pid = rs[i].physics_id;
        RigidBody *body = physics_body_resolve(physics, pid);
        if (!body) continue;
        Vec3 cur = body->position;
        Vec3 shown = cur;
        if (g_phys_prev_pos && pid.index < g_phys_prev_count)
            shown = vec3_lerp(g_phys_prev_pos[pid.index], cur, g_phys_alpha);
        xs[i].pos[0] = shown.e[0];
        xs[i].pos[1] = shown.e[1];
        xs[i].pos[2] = shown.e[2];
        if (cur.e[1] < -20.0f) {
            xs[i].pos[0] = 0.0f; xs[i].pos[1] = 5.0f; xs[i].pos[2] = 0.0f;
            body->position = vec3(0.0f, 5.0f, 0.0f);
            body->velocity = vec3(0.0f, 0.0f, 0.0f);
            /* R694: a teleport must not interpolate across the world. */
            if (g_phys_prev_pos && pid.index < g_phys_prev_count)
                g_phys_prev_pos[pid.index] = vec3(0.0f, 5.0f, 0.0f);
            /* R375: resting/static skip BVH refit after fall-respawn teleport. */
            body->rest_frames = 0;
            physics->bvh_dirty = true;
        }
    }
}


#include <renderer/lighting.h>
#include <renderer/ibl.h>

/* R590: clustered uniform-location set (one per clustered pipeline variant). */
typedef struct {
    i32 cl_loc_model, cl_loc_view, cl_loc_proj, cl_loc_camera_pos;
    i32 cl_loc_ambient, cl_loc_screen_w, cl_loc_screen_h, cl_loc_near, cl_loc_far;
    i32 cl_loc_point_count, cl_loc_dir_count;
    i32 cl_loc_shadow_bias;
    i32 cl_loc_fog_color, cl_loc_fog_near, cl_loc_fog_far, cl_loc_underwater;
    i32 cl_loc_point_shadow_far_planes;
    i32 cl_loc_pom_enabled;
    i32 cl_loc_mr_factor;
    i32 cl_loc_occ_strength; /* R598 */
    i32 cl_loc_emissive_factor;
} ClusteredLocs;

typedef struct {
    RHIDevice    *device;
    /* 计划 E Task 2：render_init 填充的后端能力快照（F3 proj 统一、F4 hotreload）。 */
    RHICapabilities caps;
    RHIPipeline   pipeline;
    /* 计划 E Task 5 T1：每管线一份 reflection 物化表，替代零散的旧版
     * uniform-location 查询（loc_* 缓存保留，来源切换）。 */
    RHIPipelineBindings *bind_pipeline;
    RHIPipeline   clustered_pipeline;
    RHIPipelineBindings *bind_clustered;
    RHIPipeline   instanced_pipeline;
    RHIPipelineBindings *bind_instanced;
    RHIPipeline   skinned_pipeline;
    RHIPipelineBindings *bind_skinned;
    RHIPipeline   wire_pipeline;
    RHIPipeline   wire_instanced_pipeline;
    RHIPipeline   wire_skinned_pipeline;
    /* R441: material texture-array forward variant (blinn_phong_arr*), bound
     * once for the single-execute material-indirect mega draw. An invalid
     * handle disables that path (falls back to the R437 per-group loop). */
    RHIPipeline   arr_pipeline;
    RHIPipelineBindings *bind_arr;
    i32 arr_loc_model, arr_loc_view, arr_loc_proj;
    /* R600: no arr_loc_camera_pos — the camera rides forward_temporal_ubo
     * (see mega_mat_arrays_draw), so the name resolves -1 and there is
     * nothing left to write. */
    i32 arr_loc_light_dir, arr_loc_light_color, arr_loc_ambient;
    RHIBuffer     instance_buf[2]; /* R183: dual-slot vs in-flight instanced VS */
    RHISampler    sampler;
    RHISampler    nearest_sampler;
    RHITexture    fallback_tex;
    RHITexture    fallback_mr;
    RHITexture    fallback_normal;
    RHITexture    fallback_emissive;
    RHITexture    terrain_tex;
    RHIShadowMap  shadow_map;   /* 2048x2048 CSM atlas: 4 cascades in 2x2 quadrants */
    RHIPipeline   depth_pipeline;
    RHIPipelineBindings *bind_depth;
    Mat4          cascade_vp[4];
    f32           cascade_splits[5];
    f32           cascade_scale[4];
    f32           cascade_offset[4];
    Skeleton      skeleton;
    AnimClip      anim_clip;
    AnimClip      anim_clip2;   /* R445: second procedural clip for the blend demo */
    RHIBuffer     skinned_vbo;
    RHIBuffer     skinned_ibo;
    u32           skinned_index_count;
    i32 loc_model, loc_view, loc_proj;
    i32 loc_light_dir, loc_light_color, loc_ambient, loc_camera_pos;
    i32 loc_albedo, loc_shadow_map, loc_light_vp;
    /* R590: clustered uniform-location set — one per clustered pipeline
     * variant (cl = static, cli = instanced). Member names keep the cl_loc_*
     * prefix (contract markers + R589 comments stay accurate). */
    ClusteredLocs cl, cli;
    RHIPipeline   clustered_inst_pipeline;
    RHIPipelineBindings *bind_clustered_inst;
    /* R591: skinned variant (joints ride a vertex SSBO; skinned_vertex +
     * uses_storage, rhi_vk classification narrowed to the clustered table). */
    ClusteredLocs csk;
    RHIPipeline   clustered_skin_pipeline;
    RHIPipelineBindings *bind_clustered_skin;
    /* R592: texture-array variant (CLUSTERED_ARR frag branch; per-layer
     * factor tables ride the frame UBO's factor region at offsets 192+). */
    ClusteredLocs car;
    RHIPipeline   clustered_arr_pipeline;
    RHIPipelineBindings *bind_clustered_arr;
    /* R589: shared clustered frame UBO {prev_vp, prev_model, proj} — VK set
     * index differs per variant (static: set=2, instanced: set=3), but the
     * bind call resolves the pipeline's own ubo_set. */
    RHIBuffer     clustered_proj_ubo;
    /* R600: blinn_phong's own frame UBO {u_camera_pos, u_prev_vp,
     * u_prev_model}. Separate from clustered_proj_ubo, whose readers
     * (pbr_clustered{,_vk}.vert) use a different layout. */
    RHIBuffer     forward_temporal_ubo;
    /* R606: where forward_temporal_ubo has to be published. Copied from
     * caps.temporal_ubo_binding at init — 0 on GL/Vulkan (the GLSL
     * layout(binding = 0)), 1 on D3D12 (register b1; b0 is the push block). */
    u32           temporal_ubo_binding;
    i32 inst_loc_view, inst_loc_proj;
    i32 inst_loc_light_dir, inst_loc_light_color, inst_loc_ambient, inst_loc_camera_pos;
    i32 sk_loc_view, sk_loc_proj;
    i32 sk_loc_light_dir, sk_loc_light_color, sk_loc_ambient, sk_loc_camera_pos;
    i32 depth_loc_model, depth_loc_lvp;
    RHITexture     ssao_tex;
    DeferredSystem  deferred;
    RenderPath      render_path;
    IBLSystem       ibl;
    RHIBuffer       temporal_buf[2];
} RenderState;

static void render_shutdown(RenderState *rs);

/* R590: query the full clustered uniform-location set for one pipeline
 * variant (static cl / instanced cli — identical names, per-pipeline values
 * on GL; identical push offsets on VK). Plan E Task 5 T3: locations resolve
 * through the pipeline's RHIPipelineBindings table. */
static void clustered_query_locs(ClusteredLocs *L, const RHIPipelineBindings *b) {
    L->cl_loc_model       = rhi_pipeline_bindings_resolve(b, "u_model");
    L->cl_loc_view        = rhi_pipeline_bindings_resolve(b, "u_view");
    L->cl_loc_proj        = rhi_pipeline_bindings_resolve(b, "u_proj");
    L->cl_loc_camera_pos  = rhi_pipeline_bindings_resolve(b, "u_camera_pos");
    L->cl_loc_ambient     = rhi_pipeline_bindings_resolve(b, "u_ambient");
    L->cl_loc_screen_w    = rhi_pipeline_bindings_resolve(b, "u_screen_w");
    L->cl_loc_screen_h    = rhi_pipeline_bindings_resolve(b, "u_screen_h");
    L->cl_loc_near        = rhi_pipeline_bindings_resolve(b, "u_near");
    L->cl_loc_far         = rhi_pipeline_bindings_resolve(b, "u_far");
    L->cl_loc_point_count = rhi_pipeline_bindings_resolve(b, "u_point_count");
    L->cl_loc_dir_count   = rhi_pipeline_bindings_resolve(b, "u_dir_count");
    L->cl_loc_shadow_bias = rhi_pipeline_bindings_resolve(b, "u_shadow_bias");
    L->cl_loc_fog_color   = rhi_pipeline_bindings_resolve(b, "u_fog_color");
    L->cl_loc_fog_near    = rhi_pipeline_bindings_resolve(b, "u_fog_near");
    L->cl_loc_fog_far     = rhi_pipeline_bindings_resolve(b, "u_fog_far");
    L->cl_loc_underwater  = rhi_pipeline_bindings_resolve(b, "u_underwater");
    L->cl_loc_point_shadow_far_planes = rhi_pipeline_bindings_resolve(b, "u_point_shadow_far_planes");
    L->cl_loc_pom_enabled = rhi_pipeline_bindings_resolve(b, "u_pom_enabled");
    L->cl_loc_mr_factor   = rhi_pipeline_bindings_resolve(b, "u_mr_factor");
    L->cl_loc_occ_strength = rhi_pipeline_bindings_resolve(b, "u_occlusion_strength"); /* R598 */
    L->cl_loc_emissive_factor = rhi_pipeline_bindings_resolve(b, "u_emissive_factor");
}

static void bind_forward_temporal(RenderState *render, RHICmdBuffer *cmd,
                                  const Mat4 *previous_vp, const Mat4 *previous_model) {
    /* Forward MRT contract: clear attachment 1 with
     * rhi_cmd_clear_color_attachment(cmd, 1u, ...); postfx must use
     * rhi_offscreen_fbo_bind_load(cmd, &scene_fbo) when render_path is forward,
     * because single-output postfx pipelines are not MRT-compatible. */
    if (!render || !previous_vp || !previous_model) return;
    RHIBuffer slot = render->temporal_buf[rhi_frame_index(render->device) & 1u];
    if (!rhi_handle_valid(slot)) return;
    Mat4 data[2] = {*previous_vp, *previous_model};
    rhi_cmd_update_buffer(cmd, slot, 0u, data, sizeof(data));
    rhi_cmd_bind_uniform_buffer(cmd, slot, 0u);
}

static bool render_init(RenderState *rs, Platform *platform) {
    void *window_native = platform_window_native(platform);
    void *surface_native = platform_surface_native(platform);
    void *display = platform_display_native(platform);
    u32 w, h;
    platform_get_drawable_size(platform, &w, &h);
    rs->device = rhi_device_create_compiled(window_native, surface_native,
                                            display, w, h);
    if (!rs->device) return false;
#ifndef ENGINE_RHI_MULTI_BACKEND
    /* Multi-backend builds: the runtime chain already logged it. */
    {
        RHIRolloutEvent ev = {
            .event = "backend_selected",
            .backend = rhi_rollout_compiled_backend(),
            .reason = rhi_rollout_compiled_reason(),
            .config_version = ENGINE_RHI_ROLLOUT_CONFIG_VERSION,
            .result = "OK",
        };
        rhi_rollout_emit(&ev);
    }
#endif
    rhi_device_attach_wsi(rs->device, platform_wsi_surface(platform));
    RHICapabilities caps = {0};
    if (!rhi_device_get_capabilities(rs->device, &caps)) goto fail;
    rs->caps = caps;
    /* R606: the per-frame ForwardTemporal block has to be published at the
     * index/register the active shader declares — binding 0 in both GLSL
     * twins, register b1 in the D3D12 sidecars (b0 is the push block there).
     * The backend owns that number; the frame loop only forwards it. */
    rs->temporal_ubo_binding = caps.temporal_ubo_binding;

    RHIShader vs, fs;
    if (caps.shader_sidecar_paths) {
        /* R606: D3D12 never compiles GLSL. Its shaders are hand-authored HLSL
         * sidecars resolved from the requested path by the backend: the name
         * gains an idempotent "_hlsl" before the stage extension. This
         * pipeline declares two colour attachments, so it takes the MRT pair —
         * shaders/blinn_phong_mrt.vert resolves to blinn_phong_mrt_hlsl.vert,
         * the twin of blinn_phong.vert with FORWARD_MRT defined.
         * shader_variant cannot select this: D3D12 leaves it at the GLSL
         * default, identical to desktop GL. */
        LOG_INFO("blinn_phong: backend resolves shader sidecars; "
                 "loading shaders/blinn_phong_mrt.{vert,frag} as "
                 "blinn_phong_mrt_hlsl.{vert,frag}");
        if (lod_fade_seconds() > 0.0f) {
            vs = rhi_shader_create_path(rs->device, "shaders/blinn_phong_mrt_lodfade.vert", false);
            fs = rhi_shader_create_path(rs->device, "shaders/blinn_phong_mrt_lodfade.frag", true);
        } else {
            vs = rhi_shader_create_path(rs->device, "shaders/blinn_phong_mrt.vert", false);
            fs = rhi_shader_create_path(rs->device, "shaders/blinn_phong_mrt.frag", true);
        }
    } else {
        char vs_path[128], fs_path[128];
        if (!shader_variant_path("shaders/blinn_phong.vert", (RHIShaderVariant)caps.shader_variant, vs_path, sizeof(vs_path)) ||
            !shader_variant_path("shaders/blinn_phong.frag", (RHIShaderVariant)caps.shader_variant, fs_path, sizeof(fs_path)))
            goto fail;
        usize vs_len = 0, fs_len = 0;
        char *vs_src = shader_read_file(vs_path, &vs_len);
        char *fs_src = shader_read_file(fs_path, &fs_len);
        if (!vs_src || !fs_src) {
            LOG_FATAL("Failed to load shaders");
            free(vs_src);
            free(fs_src);
            goto fail; /* R359: device already live */
        }

        usize vs_mrt_len = 0, fs_mrt_len = 0;
        char *vs_mrt = shader_inject_define(vs_src, vs_len, "FORWARD_MRT", &vs_mrt_len);
        char *fs_mrt = shader_inject_define(fs_src, fs_len, "FORWARD_MRT", &fs_mrt_len);
        if (lod_fade_seconds() > 0.0f && vs_mrt && fs_mrt) {
            usize vfl = 0, ffl = 0;
            char *vf = shader_inject_define(vs_mrt, vs_mrt_len, "LOD_FADE", &vfl);
            char *ff = shader_inject_define(fs_mrt, fs_mrt_len, "LOD_FADE", &ffl);
            if (vf && ff) {
                free(vs_mrt); free(fs_mrt);
                vs_mrt = vf; vs_mrt_len = vfl; fs_mrt = ff; fs_mrt_len = ffl;
            } else {
                free(vf); free(ff);
            }
        }
        vs = rhi_shader_create(rs->device, vs_mrt ? vs_mrt : vs_src,
                               vs_mrt ? vs_mrt_len : vs_len, false);
        fs = rhi_shader_create(rs->device, fs_mrt ? fs_mrt : fs_src,
                               fs_mrt ? fs_mrt_len : fs_len, true);
        free(vs_mrt); free(fs_mrt);
        free(vs_src);
        free(fs_src);
    }

    if (!rhi_handle_valid(vs) || !rhi_handle_valid(fs)) {
        if (rhi_handle_valid(vs)) rhi_shader_destroy(rs->device, vs);
        if (rhi_handle_valid(fs)) rhi_shader_destroy(rs->device, fs);
        goto fail;
    }

    /* Scene geometry renders into the HDR offscreen FBO (R16F); pipelines must
     * be created render-pass-compatible with that color format. */
    RHIPipelineDesc pdesc = {.vert = vs, .frag = fs, .uses_textures = true,
                             .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                             .mrt_attachment_count = 2u,
                             .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT}};
    rs->pipeline = rhi_pipeline_create(rs->device, &pdesc);
    pdesc.wireframe = true;
    rs->wire_pipeline = rhi_pipeline_create(rs->device, &pdesc);
    rhi_shader_destroy(rs->device, vs);
    rhi_shader_destroy(rs->device, fs);

    if (!rhi_handle_valid(rs->pipeline)) goto fail;
    rs->bind_pipeline = rhi_pipeline_bindings_create(rs->device, rs->pipeline);
    if (!rs->bind_pipeline)
        LOG_WARN("blinn bindings create failed; uniform locations resolve -1");

    /* R441: material texture-array forward variant. Same uniforms/push layout
     * as blinn_phong, but u_albedo is a sampler2DArray and the vertex stage
     * forwards gl_BaseInstance(ARB) as the array layer. R606: D3D12 takes the
     * sidecar route exactly as the blinn_phong pair above does — the backend
     * derives blinn_phong_arr_hlsl.{vert,frag} from the same two GLSL paths,
     * and the sidecars carry the MRT behaviour already authored in, so no
     * FORWARD_MRT define is injected here (that injection is the GLSL-only
     * branch's job). */
    {
        RHIShader svs = RHI_HANDLE_NULL, sfs = RHI_HANDLE_NULL;
        if (caps.shader_sidecar_paths) {
            LOG_INFO("blinn_phong_arr: backend resolves shader sidecars; "
                     "loading shaders/blinn_phong_arr.{vert,frag} as "
                     "blinn_phong_arr_hlsl.{vert,frag}");
            svs = rhi_shader_create_path(rs->device, lod_fade_seconds() > 0.0f
                ? "shaders/blinn_phong_arr_lodfade.vert" : "shaders/blinn_phong_arr.vert", false);
            sfs = rhi_shader_create_path(rs->device, lod_fade_seconds() > 0.0f
                ? "shaders/blinn_phong_arr_lodfade.frag" : "shaders/blinn_phong_arr.frag", true);
        } else {
            usize avl = 0, afl = 0;
            char avs_path[128] = {0}, afs_path[128] = {0};
            shader_variant_path("shaders/blinn_phong_arr.vert", (RHIShaderVariant)caps.shader_variant, avs_path, sizeof(avs_path));
            shader_variant_path("shaders/blinn_phong_arr.frag", (RHIShaderVariant)caps.shader_variant, afs_path, sizeof(afs_path));
            char *avs = avs_path[0] ? shader_read_file(avs_path, &avl) : NULL;
            char *afs = afs_path[0] ? shader_read_file(afs_path, &afl) : NULL;
            if (avs && afs) {
                usize avm_len = 0, afm_len = 0;
                char *avm = shader_inject_define(avs, avl, "FORWARD_MRT", &avm_len);
                char *afm = shader_inject_define(afs, afl, "FORWARD_MRT", &afm_len);
                if (lod_fade_seconds() > 0.0f && avm && afm) {
                    usize vfl = 0, ffl = 0;
                    char *vf = shader_inject_define(avm, avm_len, "LOD_FADE", &vfl);
                    char *ff = shader_inject_define(afm, afm_len, "LOD_FADE", &ffl);
                    if (vf && ff) {
                        free(avm); free(afm);
                        avm = vf; avm_len = vfl; afm = ff; afm_len = ffl;
                    } else {
                        free(vf); free(ff);
                    }
                }
                svs = rhi_shader_create(rs->device, avm ? avm : avs,
                                        avm ? avm_len : avl, false);
                sfs = rhi_shader_create(rs->device, afm ? afm : afs,
                                        afm ? afm_len : afl, true);
                free(avm); free(afm);
            } else {
                LOG_WARN("MatIndirect: array shaders missing; single-execute path disabled");
            }
            free(avs);
            free(afs);
        }
        if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
            RHIPipelineDesc apd = {.vert = svs, .frag = sfs, .uses_textures = true,
                                   .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                                   .mrt_attachment_count = 2u,
                                   .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT}};
            rs->arr_pipeline = rhi_pipeline_create(rs->device, &apd);
        }
        /* The GLSL branch above already named the failure it hit; the sidecar
         * branch has no such line, and an unloadable sidecar otherwise
         * disables the whole material-array path with nothing in the log. */
        if (caps.shader_sidecar_paths &&
            !(rhi_handle_valid(svs) && rhi_handle_valid(sfs)))
            LOG_WARN("MatIndirect: blinn_phong_arr sidecars unusable; "
                     "single-execute path disabled");
        if (rhi_handle_valid(svs)) rhi_shader_destroy(rs->device, svs);
        if (rhi_handle_valid(sfs)) rhi_shader_destroy(rs->device, sfs);
    }
    if (rhi_handle_valid(rs->arr_pipeline)) {
        rs->bind_arr = rhi_pipeline_bindings_create(rs->device, rs->arr_pipeline);
        if (!rs->bind_arr)
            LOG_WARN("MatIndirect: array bindings create failed; locations resolve -1");
        rs->arr_loc_model       = rhi_pipeline_bindings_resolve(rs->bind_arr, "u_model");
        rs->arr_loc_view        = rhi_pipeline_bindings_resolve(rs->bind_arr, "u_view");
        rs->arr_loc_proj        = rhi_pipeline_bindings_resolve(rs->bind_arr, "u_proj");
        rs->arr_loc_light_dir   = rhi_pipeline_bindings_resolve(rs->bind_arr, "u_light_dir");
        rs->arr_loc_light_color = rhi_pipeline_bindings_resolve(rs->bind_arr, "u_light_color");
        rs->arr_loc_ambient     = rhi_pipeline_bindings_resolve(rs->bind_arr, "u_ambient");
    }

    rs->loc_model       = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_model");
    rs->loc_view        = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_view");
    rs->loc_proj        = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_proj");
    rs->loc_light_dir   = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_light_dir");
    rs->loc_light_color = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_light_color");
    rs->loc_ambient     = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_ambient");
    rs->loc_camera_pos  = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_camera_pos");
    rs->loc_albedo      = rhi_pipeline_bindings_resolve(rs->bind_pipeline, "u_albedo");

    /* R655: a sidecar backend (D3D12) builds the STATIC clustered pipeline
     * from pbr_clustered_hlsl.{vert,frag}. IBL, point-shadow cubes and
     * FORWARD_MRT are authored into the pair (the GLSL needs the defines
     * injected), and the instanced / skinned / array variants have no
     * sidecar, so those draws keep their blinn-family pipelines. */
    if (caps.shader_sidecar_paths) {
        RHIShader cvs = rhi_shader_create_path(rs->device, lod_fade_seconds() > 0.0f
            ? "shaders/pbr_clustered_lodfade.vert" : "shaders/pbr_clustered.vert", false);
        RHIShader cfs = rhi_shader_create_path(rs->device, lod_fade_seconds() > 0.0f
            ? "shaders/pbr_clustered_lodfade.frag" : "shaders/pbr_clustered.frag", true);
        if (rhi_handle_valid(cvs) && rhi_handle_valid(cfs)) {
            RHIPipelineDesc cpd = {.vert = cvs, .frag = cfs, .uses_textures = true, .uses_texel_buffer = true, .disable_culling = true,
                                   .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                                   .mrt_attachment_count = 2u,
                                   .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT}};
            rs->clustered_pipeline = rhi_pipeline_create(rs->device, &cpd);
            if (!rhi_handle_valid(rs->clustered_pipeline))
                LOG_WARN("clustered: D3D12 sidecar pipeline creation failed");
            /* R656: instanced variant. Same fragment object; the instance
             * rows are a structured buffer at t16 (see the shader header). */
            RHIShader civs = rhi_shader_create_path(rs->device, "shaders/pbr_clustered_inst.vert", false);
            if (rhi_handle_valid(civs)) {
                /* R703a/R703b: instanced and static mega pipelines use the fade
                 * pixel stage; skinned keeps a separate discard-free stage. */
                RHIShader cffs = lod_fade_seconds() > 0.0f
                    ? rhi_shader_create(rs->device, "pbr_clustered_lodfade_hlsl.frag", 0, true)
                    : RHI_HANDLE_NULL;
                cpd.vert = civs;
                cpd.uses_storage = true;
                if (rhi_handle_valid(cffs)) cpd.frag = cffs;
                rs->clustered_inst_pipeline = rhi_pipeline_create(rs->device, &cpd);
                cpd.frag = cfs;
                if (rhi_handle_valid(cffs)) rhi_shader_destroy(rs->device, cffs);
                if (!rhi_handle_valid(rs->clustered_inst_pipeline))
                    LOG_WARN("clustered: D3D12 instanced sidecar pipeline creation failed");
                rhi_shader_destroy(rs->device, civs);
            }
            /* R657: skinned variant. Joints are a structured buffer at t16;
             * the 64-byte joint vertex layout comes from .skinned_vertex. */
            /* R707c: with the skinned LOD fade on, the skinned variant takes
             * the fade vertex twin and the shared fade pixel stage (cfs). */
            const bool skin_fade = caps.indirect_first_instance_supported && lod_fade_seconds() > 0.0f;
            RHIShader csvs = rhi_shader_create_path(rs->device, skin_fade
                ? "shaders/pbr_clustered_skin_lodfade.vert" : "shaders/pbr_clustered_skin.vert", false);
            RHIShader csfs = (lod_fade_seconds() > 0.0f && !skin_fade)
                ? rhi_shader_create_path(rs->device, "shaders/pbr_clustered.frag", true)
                : RHI_HANDLE_NULL;
            if (rhi_handle_valid(csvs)) {
                cpd.vert = csvs;
                cpd.uses_storage = true;
                cpd.skinned_vertex = true;
                if (rhi_handle_valid(csfs)) cpd.frag = csfs;
                rs->clustered_skin_pipeline = rhi_pipeline_create(rs->device, &cpd);
                cpd.frag = cfs;
                if (!rhi_handle_valid(rs->clustered_skin_pipeline))
                    LOG_WARN("clustered: D3D12 skinned sidecar pipeline creation failed");
                rhi_shader_destroy(rs->device, csvs);
            }
            if (rhi_handle_valid(csfs)) rhi_shader_destroy(rs->device, csfs);
            /* R658: texture-array variant -- own pixel stage (Texture2DArray
             * registers, per-layer factor tables in the b1 cbuffer) and a
             * vertex stage that forwards first_instance as the layer. */
            {
                RHIShader cavs = rhi_shader_create_path(rs->device, lod_fade_seconds() > 0.0f
                    ? "shaders/pbr_clustered_arr_lodfade.vert" : "shaders/pbr_clustered_arr.vert", false);
                RHIShader cafs = rhi_shader_create_path(rs->device, lod_fade_seconds() > 0.0f
                    ? "shaders/pbr_clustered_arr_lodfade.frag" : "shaders/pbr_clustered_arr.frag", true);
                if (rhi_handle_valid(cavs) && rhi_handle_valid(cafs)) {
                    cpd.vert = cavs;
                    cpd.frag = cafs;
                    cpd.uses_storage = false;
                    cpd.skinned_vertex = false;
                    rs->clustered_arr_pipeline = rhi_pipeline_create(rs->device, &cpd);
                    if (!rhi_handle_valid(rs->clustered_arr_pipeline))
                        LOG_WARN("clustered: D3D12 array sidecar pipeline creation failed");
                }
                if (rhi_handle_valid(cavs)) rhi_shader_destroy(rs->device, cavs);
                if (rhi_handle_valid(cafs)) rhi_shader_destroy(rs->device, cafs);
            }
        } else {
            LOG_WARN("clustered: pbr_clustered sidecars unavailable");
        }
        if (rhi_handle_valid(cvs)) rhi_shader_destroy(rs->device, cvs);
        if (rhi_handle_valid(cfs)) rhi_shader_destroy(rs->device, cfs);
        if (rhi_handle_valid(rs->clustered_pipeline)) {
            RHIBufferDesc pjd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                                  .size = sizeof(ClusterFrameUbo) + 2u * 64u * 4u * sizeof(f32),
                                  .initial_data = NULL };
            rs->clustered_proj_ubo = rhi_buffer_create(rs->device, &pjd);
        }
    } else
    /* Clustered lighting pipelines (static + R590 instanced + R591 skinned + R592 array) */
    {
        usize cvl = 0, cfl = 0, civl = 0, csvl = 0, cavl = 0;
        char *cv = NULL, *cf = NULL, *civ = NULL, *csv = NULL, *cav = NULL;
        char cvp[128] = {0}, cfp[128] = {0}, civp[128] = {0}, csvp[128] = {0}, cavp[128] = {0};
        shader_variant_path("shaders/pbr_clustered.vert", (RHIShaderVariant)caps.shader_variant, cvp, sizeof(cvp));
        shader_variant_path("shaders/pbr_clustered.frag", (RHIShaderVariant)caps.shader_variant, cfp, sizeof(cfp));
        shader_variant_path("shaders/pbr_clustered_inst.vert", (RHIShaderVariant)caps.shader_variant, civp, sizeof(civp));
        shader_variant_path("shaders/pbr_clustered_skin.vert", (RHIShaderVariant)caps.shader_variant, csvp, sizeof(csvp));
        shader_variant_path("shaders/pbr_clustered_arr.vert", (RHIShaderVariant)caps.shader_variant, cavp, sizeof(cavp));
        cv  = cvp[0]  ? shader_read_file(cvp, &cvl) : NULL;
        cf  = cfp[0]  ? shader_read_file(cfp, &cfl) : NULL;
        civ = civp[0] ? shader_read_file(civp, &civl) : NULL;
        csv = csvp[0] ? shader_read_file(csvp, &csvl) : NULL;
        cav = cavp[0] ? shader_read_file(cavp, &cavl) : NULL;
        if (cv && cf) {
            /* Enable the split-sum IBL path and point-light shadows for the
             * clustered forward shader. The HAS_POINT_SHADOW path declares
             * samplerCube bindings but only samples when shadow_index >= 0.
             * R589: also inject FORWARD_MRT (both stages) and build against
             * the 2-attachment forward pass — the R579 终局 opt-in
             * (BREAK_FORWARD_CLUSTERED) draws inside the forward MRT render
             * pass, whose RT1 carries per-object velocity. */
            usize cfl_ibl = 0;
            char *cf_ibl = shader_inject_define(cf, cfl, "HAS_IBL", &cfl_ibl);
            usize cfl_ps = 0;
            char *cf_ps = cf_ibl ? shader_inject_define(cf_ibl, cfl_ibl, "HAS_POINT_SHADOW", &cfl_ps)
                                 : shader_inject_define(cf, cfl, "HAS_POINT_SHADOW", &cfl_ps);
            usize cvl_mrt = 0, cfl_mrt = 0;
            char *cv_mrt = shader_inject_define(cv, cvl, "FORWARD_MRT", &cvl_mrt);
            char *cf_mrt = cf_ps ? shader_inject_define(cf_ps, cfl_ps, "FORWARD_MRT", &cfl_mrt)
                                 : shader_inject_define(cf, cfl, "FORWARD_MRT", &cfl_mrt);
            RHIShader cvs = rhi_shader_create(rs->device, cv_mrt ? cv_mrt : cv,
                                              cv_mrt ? cvl_mrt : cvl, false);
            RHIShader cfs = cf_mrt ? rhi_shader_create(rs->device, cf_mrt, cfl_mrt, true)
                                   : (cf_ps ? rhi_shader_create(rs->device, cf_ps, cfl_ps, true)
                                            : rhi_shader_create(rs->device, cf, cfl, true));
            RHIShader cmvs = RHI_HANDLE_NULL, cmfs = RHI_HANDLE_NULL;
            if (lod_fade_seconds() > 0.0f && cv_mrt && cf_mrt) {
                usize vfl = 0, ffl = 0;
                char *vf = shader_inject_define(cv_mrt, cvl_mrt, "LOD_FADE", &vfl);
                char *ff = shader_inject_define(cf_mrt, cfl_mrt, "LOD_FADE", &ffl);
                if (vf && ff) {
                    cmvs = rhi_shader_create(rs->device, vf, vfl, false);
                    cmfs = rhi_shader_create(rs->device, ff, ffl, true);
                }
                free(vf); free(ff);
                if (!rhi_handle_valid(cmvs) || !rhi_handle_valid(cmfs)) {
                    LOG_WARN("LOD fade: clustered static LOD_FADE variant failed; using the plain variant");
                    if (rhi_handle_valid(cmvs)) rhi_shader_destroy(rs->device, cmvs);
                    if (rhi_handle_valid(cmfs)) rhi_shader_destroy(rs->device, cmfs);
                    cmvs = cmfs = RHI_HANDLE_NULL;
                }
            }
            /* R590: instanced variant vert (instances ride a vertex SSBO;
             * the frag object is SHARED with the static pipeline). */
            RHIShader civs = RHI_HANDLE_NULL, cifs = RHI_HANDLE_NULL;
            if (civ) {
                usize civm_len = 0;
                char *civ_mrt = shader_inject_define(civ, civl, "FORWARD_MRT", &civm_len);
                /* R703a: with the LOD cross-fade on, the instanced variant gets
                 * its own LOD_FADE vert + frag pair (dither discard); every
                 * other clustered pipeline keeps the shared discard-free frag. */
                if (lod_fade_seconds() > 0.0f && civ_mrt && cf_mrt) {
                    usize vfl = 0, ffl = 0;
                    char *vf = shader_inject_define(civ_mrt, civm_len, "LOD_FADE", &vfl);
                    char *ff = shader_inject_define(cf_mrt, cfl_mrt, "LOD_FADE", &ffl);
                    if (vf && ff) {
                        civs = rhi_shader_create(rs->device, vf, vfl, false);
                        cifs = rhi_shader_create(rs->device, ff, ffl, true);
                    }
                    free(vf); free(ff);
                    if (!rhi_handle_valid(civs) || !rhi_handle_valid(cifs)) {
                        LOG_WARN("LOD fade: clustered instanced LOD_FADE variant failed; using the plain variant");
                        if (rhi_handle_valid(civs)) rhi_shader_destroy(rs->device, civs);
                        if (rhi_handle_valid(cifs)) rhi_shader_destroy(rs->device, cifs);
                        civs = cifs = RHI_HANDLE_NULL;
                    }
                }
                if (!rhi_handle_valid(civs))
                    civs = rhi_shader_create(rs->device, civ_mrt ? civ_mrt : civ,
                                             civ_mrt ? civm_len : civl, false);
                free(civ_mrt);
            }
            /* R591: skinned variant vert (joints ride a vertex SSBO). */
            RHIShader csvs = RHI_HANDLE_NULL;
            /* R707c: skinned LOD cross-fade -- LOD_FADE vert + the LOD_FADE
             * frag shared with the instanced variant (cifs). */
            bool csk_fade = false;
            if (csv) {
                usize csvm_len = 0;
                char *csv_mrt = shader_inject_define(csv, csvl, "FORWARD_MRT", &csvm_len);
                if (caps.indirect_first_instance_supported && lod_fade_seconds() > 0.0f &&
                    csv_mrt && rhi_handle_valid(cifs)) {
                    usize vfl = 0;
                    char *vf = shader_inject_define(csv_mrt, csvm_len, "LOD_FADE", &vfl);
                    if (vf) csvs = rhi_shader_create(rs->device, vf, vfl, false);
                    free(vf);
                    csk_fade = rhi_handle_valid(csvs);
                    if (!csk_fade)
                        LOG_WARN("LOD fade: clustered skinned LOD_FADE variant failed; using the plain variant");
                }
                if (!rhi_handle_valid(csvs))
                    csvs = rhi_shader_create(rs->device, csv_mrt ? csv_mrt : csv,
                                             csv_mrt ? csvm_len : csvl, false);
                free(csv_mrt);
            }
            /* R592: texture-array variant — own frag object (CLUSTERED_ARR
             * define switches samplers to 2D_ARRAY + per-layer factor tables)
             * + layer-forwarding vert. */
            RHIShader cavs = RHI_HANDLE_NULL, cafs = RHI_HANDLE_NULL;
            char *cf_arr = NULL;
            if (cav) {
                usize cavm_len = 0, cfa_len = 0;
                char *cav_mrt = shader_inject_define(cav, cavl, "FORWARD_MRT", &cavm_len);
                cf_arr = cf_mrt ? shader_inject_define(cf_mrt, cfl_mrt, "CLUSTERED_ARR", &cfa_len) : NULL;
                char *cav_use = cav_mrt ? cav_mrt : cav;
                char *caf_use = cf_arr;
                usize cav_use_len = cav_mrt ? cavm_len : cavl;
                usize caf_use_len = cfa_len;
                if (lod_fade_seconds() > 0.0f && cav_mrt && cf_arr) {
                    usize vfl = 0, ffl = 0;
                    char *vf = shader_inject_define(cav_mrt, cavm_len, "LOD_FADE", &vfl);
                    char *ff = shader_inject_define(cf_arr, cfa_len, "LOD_FADE", &ffl);
                    if (vf && ff) {
                        cav_use = vf; cav_use_len = vfl; caf_use = ff; caf_use_len = ffl;
                    } else {
                        free(vf); free(ff);
                        vf = ff = NULL;
                    }
                    cavs = rhi_shader_create(rs->device, cav_use, cav_use_len, false);
                    if (caf_use) cafs = rhi_shader_create(rs->device, caf_use, caf_use_len, true);
                    free(vf); free(ff);
                } else {
                    cavs = rhi_shader_create(rs->device, cav_use, cav_use_len, false);
                    if (caf_use) cafs = rhi_shader_create(rs->device, caf_use, caf_use_len, true);
                }
                free(cav_mrt);
            }
            free(cv); free(cf); free(cf_ibl); free(cf_ps); free(cv_mrt); free(cf_mrt); free(civ); free(csv); free(cav); free(cf_arr);
            if (rhi_handle_valid(cvs) && rhi_handle_valid(cfs)) {
                RHIPipelineDesc cpd = {.vert = cvs, .frag = cfs, .uses_textures = true, .uses_texel_buffer = true, .disable_culling = true,
                                       .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                                       .mrt_attachment_count = 2u,
                                       .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT}};
                if (rhi_handle_valid(cmvs) && rhi_handle_valid(cmfs)) {
                    cpd.vert = cmvs; cpd.frag = cmfs;
                }
                rs->clustered_pipeline = rhi_pipeline_create(rs->device, &cpd);
                cpd.vert = cvs; cpd.frag = cfs;
                if (rhi_handle_valid(civs)) {
                    /* R590: NOT .is_instanced — that flag only reclassifies
                     * the uniform mapping to the blinn-instanced table (it
                     * has no vertex-input role, RHI source comment); the
                     * clustered table (uses_texel_buffer && !is_instanced)
                     * must apply. */
                    cpd.vert = civs;
                    cpd.uses_storage = true;
                    if (rhi_handle_valid(cifs)) cpd.frag = cifs;
                    rs->clustered_inst_pipeline = rhi_pipeline_create(rs->device, &cpd);
                    cpd.frag = cfs;
                }
                if (rhi_handle_valid(csvs)) {
                    /* R591: skinned variant — 64B joint vertex contract via
                     * .skinned_vertex; uses_storage keeps it off the
                     * skinned_gbuffer classification (R591 rhi_vk narrowing)
                     * so the clustered uniform table applies. */
                    cpd.vert = csvs;
                    cpd.uses_storage = true;
                    cpd.skinned_vertex = true;
                    if (csk_fade) cpd.frag = cifs;
                    rs->clustered_skin_pipeline = rhi_pipeline_create(rs->device, &cpd);
                    cpd.frag = cfs;
                }
                if (rhi_handle_valid(cavs) && rhi_handle_valid(cafs)) {
                    /* R592: array variant — no storage set (ubo stays at
                     * set=2 like the static pipeline); NOT .is_instanced
                     * (same R590 classification reason). */
                    cpd.vert = cavs;
                    cpd.frag = cafs;
                    cpd.uses_storage = false;
                    cpd.skinned_vertex = false;
                    rs->clustered_arr_pipeline = rhi_pipeline_create(rs->device, &cpd);
                }
                rhi_shader_destroy(rs->device, cvs);
                rhi_shader_destroy(rs->device, cfs);
            }
            if (rhi_handle_valid(cmvs)) rhi_shader_destroy(rs->device, cmvs);
            if (rhi_handle_valid(cmfs)) rhi_shader_destroy(rs->device, cmfs);
            if (rhi_handle_valid(civs)) rhi_shader_destroy(rs->device, civs);
            if (rhi_handle_valid(cifs)) rhi_shader_destroy(rs->device, cifs);
            if (rhi_handle_valid(csvs)) rhi_shader_destroy(rs->device, csvs);
            if (rhi_handle_valid(cavs)) rhi_shader_destroy(rs->device, cavs);
            if (rhi_handle_valid(cafs)) rhi_shader_destroy(rs->device, cafs);
        } else { free(cv); free(cf); free(civ); free(csv); free(cav); }
    }
    if (rhi_handle_valid(rs->clustered_pipeline)) {
        rs->bind_clustered = rhi_pipeline_bindings_create(rs->device, rs->clustered_pipeline);
        if (!rs->bind_clustered)
            LOG_WARN("clustered bindings create failed; locations resolve -1");
        clustered_query_locs(&rs->cl, rs->bind_clustered);
        if (!caps.shader_sidecar_paths) {
            /* R589: clustered frame UBO {prev_vp, prev_model, proj} — the RHI
             * binds one UBO descriptor set per call, so proj (VK) and the
             * FORWARD_MRT temporal pair share a single binding (VK set=2
             * binding=0, GL binding=0). The temporal pair leads so an
             * accidental rebind into a ForwardTemporal-expecting blinn
             * pipeline still reads correct values. Refreshed per frame.
             * R592: +2x64 vec4 factor tables (offsets 192..2240) consumed by
             * the CLUSTERED_ARR frag branch's per-layer factor lookups. */
            /* R600: the camera position left this block — it belongs to the
             * blinn family's forward_temporal_ubo, so the {prev_vp,
             * prev_model, proj} layout and the 192.. factor offsets below are
             * unchanged. */
            RHIBufferDesc pjd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                                  .size = 3u * sizeof(Mat4) + 2u * 64u * 4u * sizeof(f32),
                                  .initial_data = NULL };
            rs->clustered_proj_ubo = rhi_buffer_create(rs->device, &pjd);
        }
    }
    {
        /* R600: the blinn_phong pipeline's frame UBO. Created unconditionally
         * so the D3D12 sidecar can bind the same bytes as its b1 CBV. */
        RHIBufferDesc ftd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                              .size = sizeof(ForwardTemporalUbo),
                              .initial_data = NULL };
        rs->forward_temporal_ubo = rhi_buffer_create(rs->device, &ftd);
    }
    if (rhi_handle_valid(rs->clustered_inst_pipeline)) {
        rs->bind_clustered_inst = rhi_pipeline_bindings_create(rs->device, rs->clustered_inst_pipeline);
        if (!rs->bind_clustered_inst)
            LOG_WARN("clustered-inst bindings create failed; locations resolve -1");
        clustered_query_locs(&rs->cli, rs->bind_clustered_inst);
    }
    if (rhi_handle_valid(rs->clustered_skin_pipeline)) {
        rs->bind_clustered_skin = rhi_pipeline_bindings_create(rs->device, rs->clustered_skin_pipeline);
        if (!rs->bind_clustered_skin)
            LOG_WARN("clustered-skin bindings create failed; locations resolve -1");
        clustered_query_locs(&rs->csk, rs->bind_clustered_skin);
    }
    if (rhi_handle_valid(rs->clustered_arr_pipeline)) {
        rs->bind_clustered_arr = rhi_pipeline_bindings_create(rs->device, rs->clustered_arr_pipeline);
        if (!rs->bind_clustered_arr)
            LOG_WARN("clustered-arr bindings create failed; locations resolve -1");
        clustered_query_locs(&rs->car, rs->bind_clustered_arr);
    }

    RHISamplerDesc sdesc = {
        .min_filter = RHI_FILTER_LINEAR,
        .mag_filter = RHI_FILTER_LINEAR,
        .wrap_u = RHI_WRAP_REPEAT,
        .wrap_v = RHI_WRAP_REPEAT,
        .wrap_w = RHI_WRAP_REPEAT,
    };
    rs->sampler = rhi_sampler_create(rs->device, &sdesc);
    sdesc.min_filter = RHI_FILTER_NEAREST;
    sdesc.mag_filter = RHI_FILTER_NEAREST;
    rs->nearest_sampler = rhi_sampler_create(rs->device, &sdesc);

    u8 white[] = {255, 255, 255, 255};
    RHITextureDesc tdesc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = white };
    rs->fallback_tex = rhi_texture_create(rs->device, &tdesc);

    u8 mr_default[] = {255, 128, 0, 255};
    RHITextureDesc mr_desc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = mr_default };
    rs->fallback_mr = rhi_texture_create(rs->device, &mr_desc);

    u8 flat_normal[] = {128, 128, 255, 255};
    RHITextureDesc nrm_desc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = flat_normal };
    rs->fallback_normal = rhi_texture_create(rs->device, &nrm_desc);

    u8 black[] = {0, 0, 0, 255};
    RHITextureDesc em_desc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = black };
    rs->fallback_emissive = rhi_texture_create(rs->device, &em_desc);

    u8 terrain_col[] = {140, 165, 100, 255};
    RHITextureDesc ttdesc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = terrain_col };
    rs->terrain_tex = rhi_texture_create(rs->device, &ttdesc);

    /* Single 2048x2048 depth atlas; the 4 CSM cascades render into its four
     * 1024x1024 quadrants (replacing 4 separate maps + 3 wasted shadow passes). */
    rs->shadow_map = rhi_shadow_map_create(rs->device, 2048, 2048);
    /* R358: CSM pass / bind_shadow_map require a valid atlas FBO. */
    if (!rhi_handle_valid(rs->shadow_map.fbo)) {
        LOG_WARN("Shadow atlas creation failed; CSM depth pass disabled");
    }

    rs->cascade_splits[0] = 0.1f;
    {
        f32 zn = 0.1f, zf = 100.0f;
        f32 lambda = 0.75f;
        for (int i = 1; i <= 4; i++) {
            f32 p = (f32)i / 4.0f;
            f32 log_split = zn * powf(zf / zn, p);
            f32 uni_split = zn + (zf - zn) * p;
            rs->cascade_splits[i] = lambda * log_split + (1.0f - lambda) * uni_split;
        }
    }

    {
        RHIPipelineDesc dpd;
        RHIShader dvs = RHI_HANDLE_NULL, dfs = RHI_HANDLE_NULL;
        bool stages_ok;
        memset(&dpd, 0, sizeof(dpd));
        dpd.depth_write_disable = false;
        dpd.is_shadow_depth = true;
        if (caps.shader_sidecar_paths) {
            /* R613: on D3D12 the shadow cascade had no pipeline at all, so
             * render.depth_pipeline stayed invalid and every cascade drew
             * with depth_loc_model/lvp at -1 -- the guards at the call site
             * swallow those writes silently, which is why this showed up as
             * "shadows look fine but never update" rather than a crash.
             *
             * vertex_stride is set explicitly here and left at 0 in the GLSL
             * branch below, because the cascade binds terrain.vbo (pos3 +
             * nrm3 + uv2 = 32B). rhi_d3d12_input_layout turns 0 into the same
             * 32B layout, so this states the contract rather than relying on
             * that fallback, and the GLSL path stays byte-identical.
             *
             * No fragment stage: is_shadow_depth drops every render target,
             * and depth_only.frag is an empty main() anyway. */
            dvs = rhi_shader_create_path(rs->device, "shaders/depth_only.vert",
                                         false);
            dpd.vert = dvs;
            dpd.frag = RHI_HANDLE_NULL;
            dpd.vertex_stride = 32u;
        } else {
            usize dvl = 0, dfl = 0;
            char *dv = shader_read_file("shaders/depth_only.vert", &dvl);
            char *df = shader_read_file("shaders/depth_only.frag", &dfl);
            if (dv && df) {
                dvs = rhi_shader_create(rs->device, dv, dvl, false);
                dfs = rhi_shader_create(rs->device, df, dfl, true);
                free(dv); free(df);
                dpd.vert = dvs; dpd.frag = dfs;
            }
        }
        /* RHIHandle is a struct, so "no fragment stage" cannot be spelled as a
         * comparison; each branch states whether its stages must all exist. */
        stages_ok = caps.shader_sidecar_paths
                        ? rhi_handle_valid(dpd.vert)
                        : (rhi_handle_valid(dvs) && rhi_handle_valid(dfs));
        if (stages_ok) {
            rs->depth_pipeline = rhi_pipeline_create(rs->device, &dpd);
            rs->bind_depth = rhi_pipeline_bindings_create(rs->device, rs->depth_pipeline);
            if (!rs->bind_depth)
                LOG_WARN("depth bindings create failed; locations resolve -1");
            rs->depth_loc_model = rhi_pipeline_bindings_resolve(rs->bind_depth, "u_model");
            rs->depth_loc_lvp   = rhi_pipeline_bindings_resolve(rs->bind_depth, "u_light_vp");
        } else {
            LOG_WARN("depth_only: shader unavailable -- shadow cascades disabled");
        }
        if (rhi_handle_valid(dvs)) rhi_shader_destroy(rs->device, dvs);
        if (rhi_handle_valid(dfs)) rhi_shader_destroy(rs->device, dfs);
    }

    {
        /* R632/R636: the D3D12 twin of this GLSL pair is the MRT variant,
         * because the GLSL path below injects FORWARD_MRT unconditionally.
         *
         * The sidecar has to be named directly. rhi_shader_create_path
         * derives "<base>_hlsl<suffix>" from the GLSL path, which for
         * "shaders/instanced.vert" is "instanced_hlsl.vert" -- a file that
         * does not exist, because the only twin of this shader is the MRT
         * one. The name mismatch was silent: the demo logged "instanced
         * sidecars unavailable; instanced draws disabled" and drew none of
         * these meshes, while the path looked ported. */
        if (caps.shader_sidecar_paths) {
            RHIShader ivs = rhi_shader_create(rs->device,
                                              "instanced_mrt_hlsl.vert", 0, false);
            /* R703a: LOD cross-fade twin of the pixel stage (dither discard). */
            RHIShader ifs = rhi_shader_create(rs->device,
                                              lod_fade_seconds() > 0.0f
                                                  ? "instanced_mrt_lodfade_hlsl.frag"
                                                  : "instanced_mrt_hlsl.frag", 0, true);
            if (rhi_handle_valid(ivs) && rhi_handle_valid(ifs)) {
                RHIPipelineDesc ipd = {
                    .vert = ivs, .frag = ifs,
                    .uses_textures = true,
                    .uses_texel_buffer = true,
                    .is_instanced = true,
                    .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                    .mrt_attachment_count = 2u,
                    .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT},
                };
                rs->instanced_pipeline = rhi_pipeline_create(rs->device, &ipd);
                ipd.wireframe = true;
                rs->wire_instanced_pipeline = rhi_pipeline_create(rs->device, &ipd);
                rhi_shader_destroy(rs->device, ivs);
                rhi_shader_destroy(rs->device, ifs);
            } else {
                LOG_WARN("instanced sidecars unavailable; instanced draws disabled");
                if (rhi_handle_valid(ivs)) rhi_shader_destroy(rs->device, ivs);
                if (rhi_handle_valid(ifs)) rhi_shader_destroy(rs->device, ifs);
            }
            goto instanced_pipeline_done;
        }
    }
    {
        usize ivl = 0, ifl = 0;
        char *iv = NULL, *ifl_src = NULL;
        char ivp[128] = {0}, ifp[128] = {0};
        shader_variant_path("shaders/instanced.vert", (RHIShaderVariant)caps.shader_variant, ivp, sizeof(ivp));
        shader_variant_path("shaders/instanced.frag", (RHIShaderVariant)caps.shader_variant, ifp, sizeof(ifp));
        iv = ivp[0] ? shader_read_file(ivp, &ivl) : NULL;
        ifl_src = ifp[0] ? shader_read_file(ifp, &ifl) : NULL;
        if (iv && ifl_src) {
            usize ivm_len = 0, ifm_len = 0;
            char *ivm = shader_inject_define(iv, ivl, "FORWARD_MRT", &ivm_len);
            char *ifm = shader_inject_define(ifl_src, ifl, "FORWARD_MRT", &ifm_len);
            /* R703a: LOD cross-fade (dither discard) when the fade is on. */
            if (lod_fade_seconds() > 0.0f && ivm && ifm) {
                usize a = 0, b = 0;
                char *ivf = shader_inject_define(ivm, ivm_len, "LOD_FADE", &a);
                char *iff = shader_inject_define(ifm, ifm_len, "LOD_FADE", &b);
                if (ivf && iff) {
                    free(ivm); free(ifm);
                    ivm = ivf; ivm_len = a;
                    ifm = iff; ifm_len = b;
                } else {
                    free(ivf); free(iff);
                }
            }
            RHIShader ivs = rhi_shader_create(rs->device, ivm ? ivm : iv,
                                               ivm ? ivm_len : ivl, false);
            RHIShader ifs = rhi_shader_create(rs->device, ifm ? ifm : ifl_src,
                                               ifm ? ifm_len : ifl, true);
            free(ivm); free(ifm);
            free(iv); free(ifl_src);
            if (rhi_handle_valid(ivs) && rhi_handle_valid(ifs)) {
                RHIPipelineDesc ipd = {
                    .vert = ivs, .frag = ifs,
                    .uses_textures = true,
                    .uses_texel_buffer = true,
                    .is_instanced = true,
                    .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                    .mrt_attachment_count = 2u,
                    .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT},
                };
                rs->instanced_pipeline = rhi_pipeline_create(rs->device, &ipd);
                ipd.wireframe = true;
                rs->wire_instanced_pipeline = rhi_pipeline_create(rs->device, &ipd);
                rhi_shader_destroy(rs->device, ivs);
                rhi_shader_destroy(rs->device, ifs);
            }
        } else { free(iv); free(ifl_src); }
    }
instanced_pipeline_done:
    if (rhi_handle_valid(rs->instanced_pipeline)) {
        rs->bind_instanced = rhi_pipeline_bindings_create(rs->device, rs->instanced_pipeline);
        if (!rs->bind_instanced)
            LOG_WARN("instanced bindings create failed; locations resolve -1");
        rs->inst_loc_view       = rhi_pipeline_bindings_resolve(rs->bind_instanced, "u_view");
        rs->inst_loc_proj       = rhi_pipeline_bindings_resolve(rs->bind_instanced, "u_proj");
        rs->inst_loc_light_dir  = rhi_pipeline_bindings_resolve(rs->bind_instanced, "u_light_dir");
        rs->inst_loc_light_color = rhi_pipeline_bindings_resolve(rs->bind_instanced, "u_light_color");
        rs->inst_loc_ambient    = rhi_pipeline_bindings_resolve(rs->bind_instanced, "u_ambient");
        rs->inst_loc_camera_pos = rhi_pipeline_bindings_resolve(rs->bind_instanced, "u_camera_pos");
    }

    {
        RHIBufferDesc bdesc = {0};
        /* R590: STORAGE added — the clustered-instanced variant binds the
         * same dual-slot buffer as a vertex SSBO (blinn path keeps the
         * texel view). lighting.c grid buffers use the same combo. */
        bdesc.usage = RHI_BUFFER_USAGE_TEXEL | RHI_BUFFER_USAGE_STORAGE;
        bdesc.size = 10000 * 8 * 4 * sizeof(f32);
        rs->instance_buf[0] = rhi_buffer_create(rs->device, &bdesc);
        rs->instance_buf[1] = rhi_buffer_create(rs->device, &bdesc);
    }

    /* R634/R636: the D3D12 twin is skinned_mrt_hlsl.{vert,frag}. Only the
     * MRT variant is needed -- the GLSL path below injects FORWARD_MRT
     * unconditionally, so the non-MRT form of this shader is never built.
     * The CBV layout and the lighting move are the same as R632's instanced
     * port; see skinned_mrt_hlsl.vert for why the block is not made
     * unconditional.
     *
     * R636: the sidecar is named directly for the same reason as the
     * instanced pair above -- rhi_shader_create_path would derive
     * "skinned_hlsl.vert", which does not exist, and the skinned meshes
     * were silently not drawn on this backend. */
    if (caps.shader_sidecar_paths) {
        /* R707c: skinned LOD cross-fade twins (first_instance dither). */
        const bool skin_fade = caps.indirect_first_instance_supported && lod_fade_seconds() > 0.0f;
        RHIShader svs = rhi_shader_create(rs->device, skin_fade
                                           ? "skinned_mrt_lodfade_hlsl.vert"
                                           : "skinned_mrt_hlsl.vert", 0, false);
        RHIShader sfs = rhi_shader_create(rs->device, skin_fade
                                           ? "skinned_mrt_lodfade_hlsl.frag"
                                           : "skinned_mrt_hlsl.frag", 0, true);
        if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
            RHIPipelineDesc spd = {
                .vert = svs, .frag = sfs,
                .uses_textures = true,
                .uses_texel_buffer = true,
                .skinned_vertex = true,
                .is_instanced = true,
                .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                .mrt_attachment_count = 2u,
                .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT},
            };
            rs->skinned_pipeline = rhi_pipeline_create(rs->device, &spd);
            spd.wireframe = true;
            rs->wire_skinned_pipeline = rhi_pipeline_create(rs->device, &spd);
            rhi_shader_destroy(rs->device, svs);
            rhi_shader_destroy(rs->device, sfs);
        } else {
            LOG_WARN("skinned sidecars unavailable; skinned draws disabled");
            if (rhi_handle_valid(svs)) rhi_shader_destroy(rs->device, svs);
            if (rhi_handle_valid(sfs)) rhi_shader_destroy(rs->device, sfs);
        }
    } else {
    {
        usize svl = 0, sfl = 0;
        char *sv = NULL, *sf = NULL;
        char svp[128] = {0}, sfp[128] = {0};
        shader_variant_path("shaders/skinned.vert", (RHIShaderVariant)caps.shader_variant, svp, sizeof(svp));
        shader_variant_path("shaders/skinned.frag", (RHIShaderVariant)caps.shader_variant, sfp, sizeof(sfp));
        sv = svp[0] ? shader_read_file(svp, &svl) : NULL;
        sf = sfp[0] ? shader_read_file(sfp, &sfl) : NULL;
        if (sv && sf) {
            usize svm_len = 0, sfm_len = 0;
            char *svm = shader_inject_define(sv, svl, "FORWARD_MRT", &svm_len);
            char *sfm = shader_inject_define(sf, sfl, "FORWARD_MRT", &sfm_len);
            /* R707c: skinned LOD cross-fade (dither discard) when it can run. */
            if (caps.indirect_first_instance_supported && lod_fade_seconds() > 0.0f && svm && sfm) {
                usize a = 0, b = 0;
                char *svf = shader_inject_define(svm, svm_len, "LOD_FADE", &a);
                char *sff = shader_inject_define(sfm, sfm_len, "LOD_FADE", &b);
                if (svf && sff) {
                    free(svm); free(sfm);
                    svm = svf; svm_len = a;
                    sfm = sff; sfm_len = b;
                } else {
                    free(svf); free(sff);
                }
            }
            RHIShader svs = rhi_shader_create(rs->device, svm ? svm : sv,
                                               svm ? svm_len : svl, false);
            RHIShader sfs = rhi_shader_create(rs->device, sfm ? sfm : sf,
                                               sfm ? sfm_len : sfl, true);
            free(svm); free(sfm);
            free(sv); free(sf);
            if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
                RHIPipelineDesc spd = {
                    .vert = svs, .frag = sfs,
                    .uses_textures = true,
                    .uses_texel_buffer = true,
                    .skinned_vertex = true,
                    .is_instanced = true,
                    .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT,
                    .mrt_attachment_count = 2u,
                    .mrt_formats = {RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT},
                };
                rs->skinned_pipeline = rhi_pipeline_create(rs->device, &spd);
                spd.wireframe = true;
                rs->wire_skinned_pipeline = rhi_pipeline_create(rs->device, &spd);
                rhi_shader_destroy(rs->device, svs);
                rhi_shader_destroy(rs->device, sfs);
            }
        } else { free(sv); free(sf); }
    }
    }
    if (rhi_handle_valid(rs->skinned_pipeline)) {
        rs->bind_skinned = rhi_pipeline_bindings_create(rs->device, rs->skinned_pipeline);
        if (!rs->bind_skinned)
            LOG_WARN("skinned bindings create failed; locations resolve -1");
        rs->sk_loc_view       = rhi_pipeline_bindings_resolve(rs->bind_skinned, "u_view");
        rs->sk_loc_proj       = rhi_pipeline_bindings_resolve(rs->bind_skinned, "u_proj");
        rs->sk_loc_light_dir  = rhi_pipeline_bindings_resolve(rs->bind_skinned, "u_light_dir");
        rs->sk_loc_light_color = rhi_pipeline_bindings_resolve(rs->bind_skinned, "u_light_color");
        rs->sk_loc_ambient    = rhi_pipeline_bindings_resolve(rs->bind_skinned, "u_ambient");
        rs->sk_loc_camera_pos = rhi_pipeline_bindings_resolve(rs->bind_skinned, "u_camera_pos");
    }

    RHIBufferDesc temporal_desc = {
        .usage = RHI_BUFFER_USAGE_UNIFORM,
        .size = sizeof(Mat4) * 2u,
    };
    for (u32 i = 0; i < 2u; i++) {
        rs->temporal_buf[i] = rhi_buffer_create(rs->device, &temporal_desc);
        if (!rhi_handle_valid(rs->temporal_buf[i])) goto fail;
    }

    {
        /* R445: 4-joint procedural "arm" (base joint + 3 segments, 1m each)
         * instead of the old 2-joint swinging box, so the animation blend
         * and two-bone IK paths have a real >=3-joint skeleton to drive
         * with the default asset (test.glb has no joints). The arm stands
         * at (3.5, 1.4, -3), just right of the multi-material array — the
         * base y matches the default-seed terrain height there (~1.17m;
         * terrain_init runs AFTER render_init so it cannot be sampled
         * here). The root joint's local translation carries the offset so
         * joint world transforms (and therefore the IK solver) stay
         * coherent. */
        skeleton_init(&rs->skeleton, rs->device);
        u32 parents[] = {UINT32_MAX, 0, 1, 2};
        Mat4 inv_bind[] = {
            mat4_translation(-3.5f, -1.4f,  3.0f),
            mat4_translation(-3.5f, -2.4f,  3.0f),
            mat4_translation(-3.5f, -3.4f,  3.0f),
            mat4_translation(-3.5f, -4.4f,  3.0f),
        };
        skeleton_set_joints(&rs->skeleton, 4, parents, inv_bind);

        /* Rest-pose local translations (single keyframe): root carries the
         * world offset, joints 1-3 stack 1m above their parent. BOTH clips
         * share these channels — anim_blend_evaluate resets unanimated
         * bones to a zero-translation bind pose, which would collapse the
         * chain. */
        f32 rest_t[] = {0.0f};
        f32 rest_pos[4][4] = {
            {3.5f, 1.4f, -3.0f, 0},
            {0.0f, 1.0f,  0.0f, 0},
            {0.0f, 1.0f,  0.0f, 0},
            {0.0f, 1.0f,  0.0f, 0},
        };

        /* Clip A: lateral swing around Z on joints 1-2 (counter-phased). */
        anim_clip_init(&rs->anim_clip, 2.0f, true);
        for (u32 j = 0; j < 4; j++)
            anim_clip_add_channel(&rs->anim_clip, j, ANIM_PATH_TRANSLATION, 1, rest_t, rest_pos[j]);
        f32 times[] = {0, 0.5f, 1.0f, 1.5f, 2.0f};
        f32 rot_z1[][4] = {
            {0, 0, 0, 1},
            {0, 0, 0.383f, 0.924f},
            {0, 0, 0, 1},
            {0, 0, -0.383f, 0.924f},
            {0, 0, 0, 1},
        };
        f32 rot_z2[][4] = {
            {0, 0, 0, 1},
            {0, 0, -0.259f, 0.966f},
            {0, 0, 0, 1},
            {0, 0, 0.259f, 0.966f},
            {0, 0, 0, 1},
        };
        anim_clip_add_channel(&rs->anim_clip, 1, ANIM_PATH_ROTATION, 5, times, &rot_z1[0][0]);
        anim_clip_add_channel(&rs->anim_clip, 2, ANIM_PATH_ROTATION, 5, times, &rot_z2[0][0]);

        /* R445: clip B — forward/back bend around X on a slower 3s cycle.
         * Different axis, period and joint set from clip A so the default
         * sinusoidal crossfade between the two is plainly visible. */
        anim_clip_init(&rs->anim_clip2, 3.0f, true);
        for (u32 j = 0; j < 4; j++)
            anim_clip_add_channel(&rs->anim_clip2, j, ANIM_PATH_TRANSLATION, 1, rest_t, rest_pos[j]);
        f32 times_b[] = {0, 0.75f, 1.5f, 2.25f, 3.0f};
        f32 rot_x1[][4] = {
            {0, 0, 0, 1},
            {0.342f, 0, 0, 0.940f},
            {0, 0, 0, 1},
            {-0.342f, 0, 0, 0.940f},
            {0, 0, 0, 1},
        };
        f32 rot_x2[][4] = {
            {0, 0, 0, 1},
            {0.259f, 0, 0, 0.966f},
            {0, 0, 0, 1},
            {-0.259f, 0, 0, 0.966f},
            {0, 0, 0, 1},
        };
        f32 rot_x3[][4] = {
            {0, 0, 0, 1},
            {0.174f, 0, 0, 0.985f},
            {0, 0, 0, 1},
            {-0.174f, 0, 0, 0.985f},
            {0, 0, 0, 1},
        };
        anim_clip_add_channel(&rs->anim_clip2, 1, ANIM_PATH_ROTATION, 5, times_b, &rot_x1[0][0]);
        anim_clip_add_channel(&rs->anim_clip2, 2, ANIM_PATH_ROTATION, 5, times_b, &rot_x2[0][0]);
        anim_clip_add_channel(&rs->anim_clip2, 3, ANIM_PATH_ROTATION, 5, times_b, &rot_x3[0][0]);

        /* R445: geometry — 4 stacked segments (0.4m square section, 1m
         * tall), segment i skinned to joint i with its top edge blended
         * 50/50 into joint i+1 so bends distribute across the joint. */
        f32 box_norm[6][3] = {{0,0,-1},{0,0,1},{-1,0,0},{1,0,0},{0,1,0},{0,-1,0}};
        u32 box_idx[] = {
            0,1,2, 0,2,3,  5,4,7, 5,7,6,
            4,0,3, 4,3,7,  1,5,6, 1,6,2,
            3,2,6, 3,6,7,  4,5,1, 4,1,0,
        };
        f32 box_uvs[8][2] = {{0,0},{1,0},{1,1},{0,1},{0,0},{1,0},{1,1},{0,1}};

        const u32 seg_count = 4;
        u32 vcount = 24 * seg_count;
        u32 icount = 36 * seg_count;
        usize vb_bytes = (usize)vcount * 64;
        /* Single alloc: vdata (96*64B) + idata (144*4B) */
        u8 *geo_buf = (u8 *)calloc(1, vb_bytes + (usize)icount * 4);
        if (!geo_buf) goto fail;
        u8 *vdata   = geo_buf;
        u32 *idata  = (u32 *)(geo_buf + vb_bytes);
        u32 vi = 0;
        for (u32 s = 0; s < seg_count; s++) {
            f32 y0 = 1.4f + (f32)s;
            f32 seg_pos[8][3] = {
                {3.3f, y0, -3.2f}, {3.7f, y0, -3.2f}, {3.7f, y0 + 1.0f, -3.2f}, {3.3f, y0 + 1.0f, -3.2f},
                {3.3f, y0, -2.8f}, {3.7f, y0, -2.8f}, {3.7f, y0 + 1.0f, -2.8f}, {3.3f, y0 + 1.0f, -2.8f},
            };
            u32 ja = s;
            u32 jb = (s + 1 < seg_count) ? s + 1 : s;
            for (u32 fi = 0; fi < 6; fi++) {
                /* Face fi is two triangles (a,b,c, a,c,d): its four corners
                 * are indices 0,1,2,5 of the face's six. */
                static const u32 corner_slot[4] = { 0u, 1u, 2u, 5u };
                for (u32 fj = 0; fj < 4; fj++) {
                    u32 oi = box_idx[fi * 6 + corner_slot[fj]];
                    f32 *vp = (f32 *)(vdata + vi * 64);
                    memcpy(vp, seg_pos[oi], 12);
                    memcpy(vp + 3, box_norm[fi], 12);
                    memcpy(vp + 6, box_uvs[fj], 8);
                    u32 *joints = (u32 *)(vdata + vi * 64 + 32);
                    /* R445: bottom-edge verts (oi 0,1,4,5) skin fully to
                     * joint s; top-edge verts (oi 2,3,6,7) blend into the
                     * next joint up (clamped at the tip segment). */
                    bool top = (oi == 2 || oi == 3 || oi == 6 || oi == 7);
                    bool blend = top && jb != ja;
                    joints[0] = ja;
                    joints[1] = blend ? jb : ja;
                    joints[2] = 0; joints[3] = 0;
                    f32 *weights = (f32 *)(vdata + vi * 64 + 48);
                    weights[0] = blend ? 0.5f : 1.0f;
                    weights[1] = blend ? 0.5f : 0.0f;
                    weights[2] = 0; weights[3] = 0;
                    vi++;
                }
            }
        }

        /* Two triangles per 4-vertex face. The old idata[i] = i drew 144
         * indices into 96 vertices: an out-of-bounds vertex fetch every frame
         * (reported by GPU-assisted validation), and the arm drew only the
         * first two thirds of its faces. */
        for (u32 f = 0; f < icount / 6u; f++) {
            u32 b = f * 4u;
            idata[f * 6u + 0u] = b + 0u; idata[f * 6u + 1u] = b + 1u; idata[f * 6u + 2u] = b + 2u;
            idata[f * 6u + 3u] = b + 0u; idata[f * 6u + 4u] = b + 2u; idata[f * 6u + 5u] = b + 3u;
        }

        RHIBufferDesc vbdesc = {0};
        vbdesc.usage = RHI_BUFFER_USAGE_VERTEX;
        vbdesc.size = vcount * 64;
        vbdesc.initial_data = vdata;
        rs->skinned_vbo = rhi_buffer_create(rs->device, &vbdesc);

        RHIBufferDesc ibdesc = {0};
        ibdesc.usage = RHI_BUFFER_USAGE_INDEX;
        ibdesc.size = icount * 4;
        ibdesc.initial_data = idata;
        rs->skinned_ibo = rhi_buffer_create(rs->device, &ibdesc);
        free(geo_buf); /* single alloc: vdata + idata */
        rs->skinned_index_count = icount;
    }

    /* Deferred rendering path (off by default; forward is the engine's primary path). */
    rs->render_path = RENDER_PATH_FORWARD;
    deferred_init(&rs->deferred, rs->device, w, h);
    /* R442: scripted deferred selection for headless smoke runs (the 'p' key
     * toggle isn't reachable without input). Ignored when deferred init failed. */
    { const char *e = getenv("BREAK_RENDER_PATH");
      if (e && strcmp(e, "deferred") == 0) {
          if (rs->deferred.initialized) rs->render_path = RENDER_PATH_DEFERRED;
          else LOG_WARN("BREAK_RENDER_PATH=deferred ignored: deferred init failed");
      } }

    /* IBL precomputation system (BRDF LUT + irradiance + prefilter).
     * Capture the procedural sky into the environment cubemap using the demo's
     * default sun, then convolve it into real irradiance/prefilter maps so the
     * PBR HAS_IBL path samples a true environment instead of a per-pixel
     * approximation.  The light vector travels sun-to-scene, whereas the sky
     * capture expects a to-sun direction; convert once here. The IBL remains
     * static, so a moving sun won't re-converge. */
    ibl_init(&rs->ibl, rs->device);
    {
        const f32 init_sun_az = 1.03f, init_sun_el = 0.93f;
        f32 sdir[3] = {
            cosf(init_sun_el) * sinf(init_sun_az),
            -sinf(init_sun_el),
            cosf(init_sun_el) * cosf(init_sun_az)
        };
        f32 sl = sqrtf(sdir[0]*sdir[0] + sdir[1]*sdir[1] + sdir[2]*sdir[2]);
        if (sl > 0.0f) { sdir[0] /= sl; sdir[1] /= sl; sdir[2] /= sl; }
        f32 st = fmaxf(0.0f, fminf(init_sun_el, 1.0f));
        f32 scol[3] = { 0.8f + 0.2f*st, 0.4f + 0.55f*st, 0.2f + 0.7f*st };
        f32 sky_sun_dir[3] = { -sdir[0], -sdir[1], -sdir[2] };
        ibl_capture_env_sky(&rs->ibl, rs->device, sky_sun_dir, scol);
        ibl_generate(&rs->ibl, rs->device, rs->ibl.env_map);
    }

    return true;
fail:
    /* R359: early returns used to leak the RHI device and partial GPU objects. */
    render_shutdown(rs);
    return false;
}

static void render_shutdown(RenderState *rs) {
    if (!rs || !rs->device) return;
    ibl_destroy(&rs->ibl, rs->device);
    deferred_destroy(&rs->deferred, rs->device);
    rhi_shadow_map_destroy(rs->device, &rs->shadow_map);
    /* 计划 E Task 5 T4: destroy each pipeline's bindings table (NULL-safe). */
    if (rs->bind_depth)         rhi_pipeline_bindings_destroy(rs->device, rs->bind_depth);
    if (rs->bind_skinned)       rhi_pipeline_bindings_destroy(rs->device, rs->bind_skinned);
    if (rs->bind_instanced)     rhi_pipeline_bindings_destroy(rs->device, rs->bind_instanced);
    if (rs->bind_clustered)     rhi_pipeline_bindings_destroy(rs->device, rs->bind_clustered);
    if (rs->bind_clustered_inst) rhi_pipeline_bindings_destroy(rs->device, rs->bind_clustered_inst);
    if (rs->bind_clustered_skin) rhi_pipeline_bindings_destroy(rs->device, rs->bind_clustered_skin);
    if (rs->bind_clustered_arr) rhi_pipeline_bindings_destroy(rs->device, rs->bind_clustered_arr);
    if (rs->bind_arr)           rhi_pipeline_bindings_destroy(rs->device, rs->bind_arr);
    if (rs->bind_pipeline)      rhi_pipeline_bindings_destroy(rs->device, rs->bind_pipeline);
    if (rhi_handle_valid(rs->depth_pipeline)) rhi_pipeline_destroy(rs->device, rs->depth_pipeline);
    if (rhi_handle_valid(rs->skinned_pipeline)) rhi_pipeline_destroy(rs->device, rs->skinned_pipeline);
    if (rhi_handle_valid(rs->wire_skinned_pipeline)) rhi_pipeline_destroy(rs->device, rs->wire_skinned_pipeline);
    if (rhi_handle_valid(rs->skinned_ibo)) rhi_buffer_destroy(rs->device, rs->skinned_ibo);
    if (rhi_handle_valid(rs->skinned_vbo)) rhi_buffer_destroy(rs->device, rs->skinned_vbo);
    skeleton_shutdown(&rs->skeleton);
    if (rhi_handle_valid(rs->instanced_pipeline)) rhi_pipeline_destroy(rs->device, rs->instanced_pipeline);
    if (rhi_handle_valid(rs->wire_instanced_pipeline)) rhi_pipeline_destroy(rs->device, rs->wire_instanced_pipeline);
    if (rhi_handle_valid(rs->instance_buf[0])) rhi_buffer_destroy(rs->device, rs->instance_buf[0]);
    if (rhi_handle_valid(rs->instance_buf[1])) rhi_buffer_destroy(rs->device, rs->instance_buf[1]);
    if (rhi_handle_valid(rs->clustered_pipeline)) rhi_pipeline_destroy(rs->device, rs->clustered_pipeline);
    if (rhi_handle_valid(rs->clustered_inst_pipeline)) rhi_pipeline_destroy(rs->device, rs->clustered_inst_pipeline);
    if (rhi_handle_valid(rs->clustered_skin_pipeline)) rhi_pipeline_destroy(rs->device, rs->clustered_skin_pipeline);
    if (rhi_handle_valid(rs->clustered_arr_pipeline)) rhi_pipeline_destroy(rs->device, rs->clustered_arr_pipeline);
    if (rhi_handle_valid(rs->clustered_proj_ubo)) rhi_buffer_destroy(rs->device, rs->clustered_proj_ubo);
    if (rhi_handle_valid(rs->forward_temporal_ubo)) rhi_buffer_destroy(rs->device, rs->forward_temporal_ubo);
    if (rhi_handle_valid(rs->terrain_tex))  rhi_texture_destroy(rs->device, rs->terrain_tex);
    if (rhi_handle_valid(rs->fallback_tex)) rhi_texture_destroy(rs->device, rs->fallback_tex);
    if (rhi_handle_valid(rs->fallback_mr)) rhi_texture_destroy(rs->device, rs->fallback_mr);
    if (rhi_handle_valid(rs->fallback_normal)) rhi_texture_destroy(rs->device, rs->fallback_normal);
    if (rhi_handle_valid(rs->fallback_emissive)) rhi_texture_destroy(rs->device, rs->fallback_emissive);
    if (rhi_handle_valid(rs->sampler)) rhi_sampler_destroy(rs->device, rs->sampler);
    if (rhi_handle_valid(rs->nearest_sampler)) rhi_sampler_destroy(rs->device, rs->nearest_sampler);
    if (rhi_handle_valid(rs->pipeline)) rhi_pipeline_destroy(rs->device, rs->pipeline);
    if (rhi_handle_valid(rs->wire_pipeline)) rhi_pipeline_destroy(rs->device, rs->wire_pipeline);
    if (rhi_handle_valid(rs->arr_pipeline)) rhi_pipeline_destroy(rs->device, rs->arr_pipeline); /* R441 */
    for (u32 i = 0; i < 2u; i++)
        if (rhi_handle_valid(rs->temporal_buf[i])) rhi_buffer_destroy(rs->device, rs->temporal_buf[i]);
    {
        RHIResult destroy_result = rhi_device_destroy_ex(rs->device);
        if (destroy_result != RHI_RESULT_OK)
            LOG_ERROR("rhi_device_destroy_ex: %d", (int)destroy_result);
    }
    rs->device = NULL;
}

/* Frame-level point shadow cache — gathered once per frame, consumed by
 * bind_material, clustered_set_point_shadow_uniforms, and terrain. */
static struct { RHITexture tex[4]; f32 far_planes[4]; u32 count; } g_psc;
/* R589: per-frame count of clustered forward static-pass emissions
 * (BREAK_FORWARD_CLUSTERED) — logged next to the R438 counter, then reset.
 * Declared here: forward_clustered_bind_frame below increments it. */
static u32 g_fwd_clustered_taken;

static u32 point_shadow_gather(const PointShadowSystem *pt, RHITexture *psc, f32 psc_far_planes[4]) {
    for (u32 i = 0u; i < 4u; i++) psc_far_planes[i] = 25.0f;
    if (!pt || !pt->ready || pt->active_count == 0u) return 0u;
    u32 psc_n = pt->active_count;
    if (psc_n > 4u) psc_n = 4u;
    for (u32 i = 0u; i < psc_n; i++) {
        if (psc && rhi_handle_valid(pt->cubemap_fbos[i].depth_tex))
            psc[i] = pt->cubemap_fbos[i].depth_tex;
        psc_far_planes[i] = pt->far_planes[i];
    }
    return psc_n;
}

/* G-Buffer camera uniforms on the bound gbuffer_pipeline: u_view / u_proj on
 * GL and VK, the folded u_vp on the D3D12 sidecar (R644), u_prev_mvp on all. */
static void gbuffer_upload_camera(RHICmdBuffer *cmd, const DeferredSystem *dsys,
                                  const Mat4 *view, const Mat4 *proj,
                                  const Mat4 *prev_view_proj) {
    if (dsys->_loc_gbuf_view >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_view, &view->e[0][0]);
    if (dsys->_loc_gbuf_proj >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_proj, &proj->e[0][0]);
    if (dsys->_loc_gbuf_prev_mvp >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_prev_mvp, &prev_view_proj->e[0][0]);
    if (dsys->_loc_gbuf_vp >= 0) {
        Mat4 gvp = mat4_mul(*proj, *view);
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_vp, &gvp.e[0][0]);
    }
}

static void bind_material(RHICmdBuffer *cmd, RenderState *rs, Material *mat, Scene *scene) {
    RHITexture alb = (mat && rhi_handle_valid(mat->albedo)) ? mat->albedo : rs->fallback_tex;
    RHITexture mr  = (mat && rhi_handle_valid(mat->metallic_roughness)) ? mat->metallic_roughness : rs->fallback_mr;
    RHITexture nrm = (mat && rhi_handle_valid(mat->normal_map)) ? mat->normal_map : rs->fallback_normal;
    RHITexture em  = (mat && rhi_handle_valid(mat->emissive)) ? mat->emissive : rs->fallback_emissive;
    /* R583: occlusion falls back to the white 1x1 (r=1.0 = no occlusion,
     * glTF); the gbuffer shader's mix(1.0, tex.r, strength) then yields 1.0
     * for textureless materials — same as the retired scalar-only channel. */
    RHITexture occ = (mat && rhi_handle_valid(mat->occlusion)) ? mat->occlusion : rs->fallback_tex;
    RHITexture shadow = rs->shadow_map.depth_tex;
    /* The IBL cubemaps are always created in ibl_init (black until generated),
     * so bind them unconditionally: the HAS_IBL shader path declares
     * samplerCube at bindings 7/8 and must never receive a 2D fallback view. */
    RHITexture brdf_lut = rs->ibl.brdf_lut;
    RHICubemap irr_map  = rs->ibl.irradiance_map;
    RHICubemap pref_map = rs->ibl.prefilter_map;
    rhi_cmd_bind_material_textures_ibl(cmd, alb, mr, nrm, em, occ, shadow, rs->ssao_tex, rs->sampler,
                                        brdf_lut, irr_map, pref_map,
                                        g_psc.count > 0u ? g_psc.tex : NULL, g_psc.count);
    /* R579-D: the u_mr_factor write was REMOVED from this shared helper —
     * bind_material serves skinned/base/megabuffer pipelines whose push
     * layouts alias offset 232 with u_ambient.z (R216-B hazard), and the
     * clustered pipeline it was resolved for is never bound for drawing
     * (vestigial — see R579-D docs). The factor uniform, shader multiply
     * and unit-locked reference stay in place for when the clustered path
     * is actually wired. */
    (void)scene;
    /* R216-B: Do not write cl_loc_pom_enabled here — offset is clustered@224,
     * which aliases blinn_phong u_ambient; clustered draws are skipped (R75-1). */
    (void)scene;
}

/* R589: clustered-pipeline material bind — the BREAK_FORWARD_CLUSTERED
 * counterpart of bind_material. Texture binding is shared (the common helper
 * already feeds the full IBL/shadow/point-shadow layout R586 verified in
 * TEST 7c/7d); on top it writes the per-material glTF factor uniforms the
 * shared helper must NOT emit for blinn-family pipelines (R579-D ambient
 * aliasing): u_mr_factor + u_emissive_factor. The emissive composition is
 * CPU-precomposed rgb = emissiveFactor x emissiveStrength (R582 deferred
 * semantics), with the white-1x1 substitution for factor-only materials
 * (R580 precedent) since the shared emissive fallback is black. */
static void clustered_bind_material(RHICmdBuffer *cmd, RenderState *rs,
                                    const ClusteredLocs *L,
                                    Material *mat, Scene *scene) {
    Material sub;
    f32 er = 0.0f, eg = 0.0f, eb = 0.0f;
    if (mat) {
        er = mat->emissive_factor[0] * mat->emissive_strength;
        eg = mat->emissive_factor[1] * mat->emissive_strength;
        eb = mat->emissive_factor[2] * mat->emissive_strength;
        if (!rhi_handle_valid(mat->emissive) &&
            (er != 0.0f || eg != 0.0f || eb != 0.0f)) {
            sub = *mat;
            sub.emissive = rs->fallback_tex; /* white 1x1 */
            mat = &sub;
        }
    }
    bind_material(cmd, rs, mat, scene);
    rhi_cmd_set_uniform_vec2(cmd, L->cl_loc_mr_factor,
                             mat ? mat->metallic_factor : 1.0f,
                             mat ? mat->roughness_factor : 1.0f);
    /* R598: glTF occlusion strength (was hardcoded 1.0 in the non-arr
     * clustered variants — R586's residual boundary). */
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_occ_strength,
                            mat ? mat->occlusion_strength : 1.0f);
    rhi_cmd_set_uniform_vec3(cmd, L->cl_loc_emissive_factor, er, eg, eb);
}

/* R589: bind the clustered pipeline and emit every per-frame uniform it
 * consumes, plus the light-grid texel buffers and the shared frame UBO.
 * Called at each forward static-pass entry — after a compact compute or a
 * blinn-family draw the pipeline/descriptor state must be re-established.
 * Uniform VALUES persist across pipeline binds (VK push bytes are host-side
 * until the next draw flush, GL uniforms are program state), so per-material
 * sites only need clustered_bind_material.
 * R590: parameterized on (pipe, L) so the static and instanced variants
 * share the emitter. */
static void forward_clustered_bind_frame(RHICmdBuffer *cmd, RenderState *rs,
                                         RHIPipeline pipe, const ClusteredLocs *L,
                                         const LightSystem *ls,
                                         const Mat4 *view, const Mat4 *proj,
                                         const Mat4 *prev_vp,
                                         const Vec3 *cam_pos, const Vec3 *ambient,
                                         f32 near_p, f32 far_p,
                                         bool fog_on, f32 fog_n, f32 fog_f,
                                         const Vec3 *fog_col, bool underwater,
                                         u32 screen_w, u32 screen_h, f32 shadow_bias) {
    rhi_cmd_bind_pipeline(cmd, pipe);
    rhi_cmd_set_uniform_mat4(cmd, L->cl_loc_view, &view->e[0][0]);
    if (rs->caps.shader_sidecar_paths) {
        /* R655: D3D12 -- one cbuffer instead of ~30 loose uniforms. */
        ClusterFrameUbo fr;
        memset(&fr, 0, sizeof(fr));
        fr.prev_vp = *prev_vp;
        fr.prev_model = mat4_identity();
        fr.proj = *proj;
        fr.camera_pos[0] = cam_pos->e[0]; fr.camera_pos[1] = cam_pos->e[1];
        fr.camera_pos[2] = cam_pos->e[2];
        fr.ambient[0] = ambient->e[0]; fr.ambient[1] = ambient->e[1];
        fr.ambient[2] = ambient->e[2];
        fr.fog_color[0] = fog_col->e[0]; fr.fog_color[1] = fog_col->e[1];
        fr.fog_color[2] = fog_col->e[2];
        fr.fog[0] = fog_on ? fog_n : 1e6f;
        fr.fog[1] = fog_on ? fog_f : 2e6f;
        fr.fog[2] = underwater ? 1.0f : 0.0f;
        fr.screen[0] = (f32)screen_w; fr.screen[1] = (f32)screen_h;
        fr.screen[2] = near_p; fr.screen[3] = far_p;
        fr.counts[0] = (f32)ls->point_count; fr.counts[1] = (f32)ls->dir_count;
        fr.counts[2] = shadow_bias;
        for (u32 q = 0u; q < 4u; ++q) fr.far_planes[q] = g_psc.far_planes[q];
        if (rhi_handle_valid(rs->clustered_proj_ubo)) {
            rhi_buffer_update(rs->device, rs->clustered_proj_ubo, &fr, sizeof(fr));
            rhi_cmd_bind_uniform_buffer(cmd, rs->clustered_proj_ubo,
                                        (u32)rs->temporal_ubo_binding);
        }
        rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(ls),
                                   light_system_grid_slot(ls));
        g_fwd_clustered_taken++;
        return;
    }
    /* Frame UBO {prev_vp, prev_model(identity — mega verts are world-space
     * and static nodes match the blinn bind_forward_temporal approximation;
     * the instanced variant reads per-instance prev_model from its SSBO),
     * proj} — one buffer, one binding, both backends (RHI single-UBO model).
     * R600 left this layout alone: the camera position moved to
     * forward_temporal_ubo, which only the blinn family binds. */
    if (rhi_handle_valid(rs->clustered_proj_ubo)) {
        Mat4 ubo_data[3];
        ubo_data[0] = *prev_vp;
        ubo_data[1] = mat4_identity();
        ubo_data[2] = *proj;
        rhi_buffer_update(rs->device, rs->clustered_proj_ubo, ubo_data, sizeof(ubo_data));
        rhi_cmd_bind_uniform_buffer(cmd, rs->clustered_proj_ubo, 0u);
    }
    if (!rs->caps.push_constants_supported)
        rhi_cmd_set_uniform_mat4(cmd, L->cl_loc_proj, &proj->e[0][0]);
    rhi_cmd_set_uniform_vec3(cmd, L->cl_loc_camera_pos, cam_pos->e[0], cam_pos->e[1], cam_pos->e[2]);
    rhi_cmd_set_uniform_vec3(cmd, L->cl_loc_ambient, ambient->e[0], ambient->e[1], ambient->e[2]);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_screen_w, (f32)screen_w);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_screen_h, (f32)screen_h);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_near, near_p);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_far, far_p);
    rhi_cmd_set_uniform_i32(cmd, L->cl_loc_point_count, (i32)ls->point_count);
    rhi_cmd_set_uniform_i32(cmd, L->cl_loc_dir_count, (i32)ls->dir_count);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_shadow_bias, shadow_bias);
    rhi_cmd_set_uniform_vec3(cmd, L->cl_loc_fog_color, fog_col->e[0], fog_col->e[1], fog_col->e[2]);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_fog_near, fog_on ? fog_n : 1e6f);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_fog_far,  fog_on ? fog_f : 2e6f);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_underwater, underwater ? 1.0f : 0.0f);
    /* Point-shadow far planes ride g_psc (gathered earlier this frame). */
    rhi_cmd_set_uniform_vec4(cmd, L->cl_loc_point_shadow_far_planes,
                             g_psc.far_planes[0], g_psc.far_planes[1],
                             g_psc.far_planes[2], g_psc.far_planes[3]);
    rhi_cmd_set_uniform_f32(cmd, L->cl_loc_pom_enabled, 0.0f);
    rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(ls),
                               light_system_grid_slot(ls));
    g_fwd_clustered_taken++;
}

/* R580: G-Buffer pass variant of bind_material — additionally feeds the
 * per-material glTF metallic/roughness factors to the gbuffer shaders via
 * the deferred system's factor UBO (the deferred counterpart of R579's
 * forward u_mr_factor, extended by R581 with AO strength + emissive flag
 * and by R582 with the emissive color channel). Factors ride the auxiliary
 * uniform buffer because the gbuffer vertex stage fills all 256B of push
 * space (R204-A); this is safe to use from the shared helper's call sites
 * ONLY in the deferred G-Buffer pass — forward pipelines alias UBO binding
 * 0 with ForwardTemporal.
 * Fallback/textureless materials get (1,1,1,0)+(0,0,0) = passthrough.
 * R582 emissive composition: rgb = emissiveFactor x emissiveStrength,
 * flag = "emits" (any rgb != 0). A material without an emissive texture
 * still emits its factor color per glTF, so the white 1x1 fallback is
 * substituted for the shader's texture x factor composition (the shared
 * fallback_emissive is black and would zero it). */
static void gbuffer_bind_material(RHICmdBuffer *cmd, RenderState *rs, Material *mat, Scene *scene) {
    Material sub;
    f32 er = 0.0f, eg = 0.0f, eb = 0.0f;
    if (mat) {
        er = mat->emissive_factor[0] * mat->emissive_strength;
        eg = mat->emissive_factor[1] * mat->emissive_strength;
        eb = mat->emissive_factor[2] * mat->emissive_strength;
        if (!rhi_handle_valid(mat->emissive) &&
            (er != 0.0f || eg != 0.0f || eb != 0.0f)) {
            sub = *mat;
            sub.emissive = rs->fallback_tex; /* white 1x1 */
            mat = &sub;
        }
    }
    f32 flag = (er != 0.0f || eg != 0.0f || eb != 0.0f) ? 1.0f : 0.0f;
    bind_material(cmd, rs, mat, scene);
    deferred_bind_gbuffer_factors(&rs->deferred, rs->device, cmd,
                                  mat ? mat->metallic_factor : 1.0f,
                                  mat ? mat->roughness_factor : 1.0f,
                                  mat ? mat->occlusion_strength : 1.0f,
                                  flag, er, eg, eb);
}

/* ---- Precomputed node bounding sphere ---- */
typedef struct { f32 cx, cy, cz, r; } NodeSphere;

/* ---- Task-parallel visibility culling ---- */
typedef struct {
    u8               *node_vis;
    const NodeSphere *spheres;
    u32               start;
    u32               end;
    Frustum           frustum;
    Vec3              cam_pos;
    const LODSystem  *lod;
} VisTaskCtx;

static void vis_task_fn(void *raw)
{
    VisTaskCtx *v = (VisTaskCtx *)raw;
    for (u32 ni = v->start; ni < v->end; ni++) {
        if (v->spheres[ni].r < 0.0f) continue;
        Vec3 ctr = {{ v->spheres[ni].cx, v->spheres[ni].cy, v->spheres[ni].cz }};
        if (!frustum_test_sphere(&v->frustum, ctr, v->spheres[ni].r)) continue;
        if (v->lod->count > 0 && ni < LOD_MAX_GROUPS) {
            u32 grp = v->lod->entity_to_group[ni];
            f32 cd  = v->lod->groups[grp].thresholds[0] * 2.0f;
            f32 dx  = ctr.e[0] - v->cam_pos.e[0];
            f32 dy  = ctr.e[1] - v->cam_pos.e[1];
            f32 dz  = ctr.e[2] - v->cam_pos.e[2];
            if (dx*dx + dy*dy + dz*dz > cd * cd) continue;
        }
        v->node_vis[ni] = 1;
    }
}

/* ---- Round 10: mipmap streaming demo plumbing ---- */
typedef struct { RHIDevice *dev; RHITexture tex; } MipUploadCtx;

/* Pushes a streamed mip level to the GPU (real upload via the RHI). */
static void demo_mip_upload(void *ctx, i32 tex_idx, u32 level, u32 w, u32 h,
                            const void *data, u32 size) {
    (void)tex_idx;
    MipUploadCtx *c = (MipUploadCtx *)ctx;
    if (!c || !rhi_handle_valid(c->tex)) return;
    rhi_texture_upload_mip(c->dev, c->tex, level, w, h, data, size);
}

/* R407: cap procedural stream texture dimension (demo uses 256; guard against
 * accidental huge `size` or future call sites). */
#define DEMO_STREAM_TEX_MAX_SIZE 4096u

/* Writes a procedural RGBA8 texture as a raw, sequential mip chain so the
 * streaming system has a real file to stream level ranges out of. Returns the
 * number of mip levels written, or 0 on failure. */
static u32 demo_write_stream_texture(const char *path, u32 size) {
    if (!path || size == 0u || size > DEMO_STREAM_TEX_MAX_SIZE) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    u32 mips = 0;
    usize chain_bytes = 0;
    for (u32 s = size; s >= 1; s >>= 1) {
        usize level_pix = (usize)s * (usize)s;
        usize wbytes = level_pix * 4u;
        if (wbytes / 4u != level_pix ||
            chain_bytes + wbytes < chain_bytes ||
            chain_bytes + wbytes > (usize)VFS_MAX_FILE_BYTES) {
            fclose(f);
            return 0;
        }
        u8 *buf = (u8 *)malloc(wbytes);
        if (!buf) { fclose(f); return 0; }
        for (u32 y = 0; y < s; y++) {
            for (u32 x = 0; x < s; x++) {
                u8 *p = &buf[(y * s + x) * 4u];
                /* checkerboard tinted per-mip so levels are visually distinct */
                u8 c = ((x ^ y) & 1u) ? 220 : 40;
                p[0] = (u8)(c);
                p[1] = (u8)(c / (mips + 1));
                p[2] = (u8)(60 + mips * 30);
                p[3] = 255;
            }
        }
        if (fwrite(buf, 1, wbytes, f) != wbytes) {
            free(buf); fclose(f);
            LOG_WARN("Stream texture write: partial write failure for %s", path);
            return 0;
        }
        free(buf);
        chain_bytes += wbytes;
        mips++;
        if (s == 1) break;
    }
    fclose(f);
    return mips;
}

/* Writes a mono 16-bit PCM WAV containing a fading sine sweep so the demo has a
 * real file to stream and spatialize. Returns true on success. */
static bool demo_write_sine_wav(const char *path, u32 sample_rate, f32 seconds, f32 freq) {
    u32 channels = 1, bits = 16;
    u32 frames = (u32)(seconds * (f32)sample_rate);
    u32 data_bytes = frames * channels * (bits / 8);
    u32 byte_rate = sample_rate * channels * (bits / 8);
    u16 block_align = (u16)(channels * (bits / 8));

    FILE *f = fopen(path, "wb");
    if (!f) return false;

    /* RIFF/WAVE header */
    u32 riff = 36 + data_bytes, fmt_len = 16, sr = sample_rate, br = byte_rate;
    u16 fmt_tag = 1, ch = (u16)channels, bps = (u16)bits, ba = block_align;
    bool wav_ok = true;
    wav_ok &= fwrite("RIFF", 1, 4, f) == 4; wav_ok &= fwrite(&riff, 4, 1, f) == 1; wav_ok &= fwrite("WAVE", 1, 4, f) == 4;
    wav_ok &= fwrite("fmt ", 1, 4, f) == 4; wav_ok &= fwrite(&fmt_len, 4, 1, f) == 1;
    wav_ok &= fwrite(&fmt_tag, 2, 1, f) == 1; wav_ok &= fwrite(&ch, 2, 1, f) == 1; wav_ok &= fwrite(&sr, 4, 1, f) == 1;
    wav_ok &= fwrite(&br, 4, 1, f) == 1; wav_ok &= fwrite(&ba, 2, 1, f) == 1; wav_ok &= fwrite(&bps, 2, 1, f) == 1;
    wav_ok &= fwrite("data", 1, 4, f) == 4; wav_ok &= fwrite(&data_bytes, 4, 1, f) == 1;

    for (u32 i = 0; i < frames && wav_ok; i++) {
        f32 t = (f32)i / (f32)sample_rate;
        f32 env = 0.6f * (0.5f + 0.5f * sinf(t * 1.5f)); /* gentle tremolo */
        /* R445: 5% attack / 15% release so short one-shots (the 0.2s sfx
         * blip) don't click at the endpoints. */
        f32 fade = 1.0f;
        u32 attack = frames / 20, release = frames / 7;
        if (attack > 0 && i < attack) fade = (f32)i / (f32)attack;
        if (release > 0 && i > frames - release) {
            f32 r = (f32)(frames - i) / (f32)release;
            if (r < fade) fade = r;
        }
        f32 s = fade * env * sinf(6.2831853f * freq * t);
        i16 sample = (i16)(s * 32000.0f);
        wav_ok = fwrite(&sample, 2, 1, f) == 1;
    }
    fclose(f);
    if (!wav_ok) LOG_WARN("WAV write: partial write failure for %s", path);
    return wav_ok; /* R433: don't hand a corrupt WAV to audio_stream_open_3d */
}

/* Occlusion: node map + helpers (file scope). */
#define OCC_NODE_MAP_INVALID 0xFFFFFFFFu
static u32 occ_idx_by_node[16384];
OcclusionCullSystem occ_sys = {0};
bool occ_cull_enabled = true;

/* Frame-level persistent visibility buffers — shared across shadow/forward/deferred
 * paths (executed sequentially within a frame, never concurrently).
 * Replaces 11 stack-allocated 16-64KB arrays to prevent stack overflow on
 * constrained stacks (WASM 256KB, worker threads 512KB). */
/* Mega-buffer command capacity: one cmd per (static node x LOD level). The
 * unified cull's object table is one entry per cmd, so GPUCull is sized to
 * match. */
#define MEGA_MAX_CMDS 16384u
_Static_assert(GPUCULL_MAX_OBJECTS >= MEGA_MAX_CMDS && GPUCULL_MAX_DRAWS >= MEGA_MAX_CMDS,
               "GPUCull capacity must cover every mega cmd");
static u32 g_vis_flags[MEGA_MAX_CMDS];   /* 64KB: used by mega_mat_groups_* and CPU cull */
static u32 g_draw_vis[MEGA_MAX_CMDS];    /* 64KB: used by unified vis paths */
static u8  g_node_vis[16384];    /* 16KB: used by legacy node vis paths */
/* R438: per-frame count of forward mega-branch executions — logged next to
 * the R437 compact-dispatch log, then reset. */
static u32 g_fwd_mega_taken;
/* R441: indirect executes issued by the forward mega scene block this frame
 * (1 = material-array single-execute path; G = R437 per-group loop). */
static u32 g_fwd_exec_draws;
/* R442: indirect executes issued by the deferred G-Buffer mega block this
 * frame (same semantics as g_fwd_exec_draws). */
static u32 g_def_exec_draws;
static f32 g_cull_positions[GPUCULL_MAX_OBJECTS * 3]; /* 48KB: gpucull positions */
static f32 g_cull_radii[GPUCULL_MAX_OBJECTS];         /* 16KB: gpucull radii */
static ObjectAABB g_occ_aabbs[OCCLUSION_MAX_OBJECTS]; /* 512KB: occlusion AABB upload */
static u32 g_occ_aabbs_count = 0;  /* R82-2: cached at init (scene data is static) */

static void occ_rebuild_node_map(const Scene *scene) {
    u32 n = scene->node_count < 16384u ? scene->node_count : 16384u;
    for (u32 i = 0; i < n; i++) occ_idx_by_node[i] = OCC_NODE_MAP_INVALID;
    u32 occ_idx = 0;
    for (u32 ni = 0; ni < n && occ_idx < OCCLUSION_MAX_OBJECTS; ni++) {
        const SceneNode *nd = &scene->nodes[ni];
        if (!nd->has_mesh || nd->skinned) continue;
        if (nd->mesh_index >= scene->mesh_count) continue;
        occ_idx_by_node[ni] = occ_idx++;
    }
}

static bool node_occ_visible(u32 ni) {
    if (!occ_cull_enabled || !occ_sys.enabled) return true;
    if (ni >= 16384u) return true;
    u32 oi = occ_idx_by_node[ni];
    if (oi == OCC_NODE_MAP_INVALID) return true;
    return occlusion_cull_is_visible(&occ_sys, oi);
}

/* Round 12: unified GPU cull + compact (single dispatch). */
#define MEGA_MAX_MAT_GROUPS 64

/* R441: material texture-array set — one albedo sampler2DArray replacing the
 * per-group texture binds, so the whole forward mega draw costs 1 execute.
 * Layer 0 is a white fallback (materials without a readable albedo texture);
 * material albedos are read back once at bake, nearest-resampled to the array
 * extent, and deduplicated by handle.
 * R442: mr_array added for the deferred G-Buffer path — one layer carries
 * the albedo AND the metallic-roughness texture of a material (a single
 * gl_BaseInstance layer index drives the sampler2DArrays), so dedup is by
 * texture handle set. R582: emissive_array added — the same layer index
 * now drives three arrays (albedo/MR/emissive); R583: occlusion_array —
 * four arrays (layer 0 and textureless occlusion layers white-filled so
 * the shader's mix(1.0, tex.r, strength) yields 1.0). MR layer 0 is the neutral
 * {255,128,0,255} —
 * matching fallback_mr (gbuffer shaders sample .bg: b=0 → metallic 0,
 * g=128 → roughness ~0.5), the same neutral the forward path binds for
 * materials without an MR texture. */
#define MAT_ARR_MAX_LAYERS 64u
#define MAT_ARR_MAX_SIZE   2048u

typedef struct {
    RHITexture albedo_array;
    RHITexture mr_array;     /* R442 */
    RHITexture emissive_array; /* R582 */
    RHITexture occlusion_array; /* R583: glTF occlusion (R channel); layer 0
                                 * and textureless layers white-filled so
                                 * mix(1.0, tex.r, strength) = 1.0 */
    RHITexture normal_array; /* R594: tangent-space normal maps; layer 0 and
                              * textureless layers flat-filled (128,128,255)
                              * so perturb_normal's TBN*(0,0,1) = N. Consumed
                              * by the clustered arr variant (R592 slot) — the
                              * only engine path that perturbs normals. */
    u32        width, height, layers;
    bool       ready;
    /* R580/R581: per-layer glTF material factors, same layer indexing as
     * the texture arrays (layer 0 = neutral (1,1,1,0)). Each vec4 packs
     * x metallic factor, y roughness factor, z AO strength, w emissive
     * flag. Consumed by the deferred gbuffer_arr path via
     * deferred_set_gbuffer_factor_array(); part of the layer dedup key, so
     * materials sharing a texture pair but with different factors get
     * distinct layers. */
    f32        mat_factors[MAT_ARR_MAX_LAYERS][4];
    /* R582: per-layer emissive table (rgb = emissiveFactor x strength,
     * w = flag), layer 0 = black. Textureless layers white-fill their
     * emissive texels so the shader's texture x factor composition yields
     * exactly the factor (glTF factor-only emission). Handed to the
     * deferred path via deferred_set_gbuffer_emissive_array(). */
    f32        emissive_factors[MAT_ARR_MAX_LAYERS][4];
} MatArraySet;

/* R580: the deferred factor table must hold one entry per array layer. */
_Static_assert(MAT_ARR_MAX_LAYERS == DEFERRED_FACTOR_MAX_LAYERS,
               "MatArraySet layers vs deferred factor table mismatch");

/* R442: handle equality treating invalid==invalid as equal. */
static bool mat_arr_tex_same(RHITexture a, RHITexture b) {
    bool va = rhi_handle_valid(a), vb = rhi_handle_valid(b);
    if (va != vb) return false;
    return !va || (a.index == b.index && a.generation == b.generation);
}

/* CPU nearest-neighbour RGBA8 resample (small/fallback textures are blown up
 * to the array extent; oversized ones shrink). */
static void mat_arr_resample_rgba8(const u8 *src, u32 sw, u32 sh, u8 *dst, u32 dw, u32 dh) {
    for (u32 y = 0; y < dh; y++) {
        u32 sy = y * sh / dh;
        for (u32 x = 0; x < dw; x++) {
            u32 sx = x * sw / dw;
            memcpy(dst + ((usize)y * dw + x) * 4u, src + ((usize)sy * sw + sx) * 4u, 4u);
        }
    }
}

/* R442: fill one array layer from a texture (readback + nearest resample) or,
 * when the handle is invalid, with a solid RGBA8 color. */
static bool mat_arr_fill_layer(RHIDevice *dev, RHITexture tex, const u8 solid[4],
                               u8 *layer_buf, u32 arr_w, u32 arr_h) {
    usize layer_bytes = (usize)arr_w * arr_h * 4u;
    u32 sw = 0, sh = 0;
    if (rhi_handle_valid(tex) &&
        rhi_texture_get_size(dev, tex, &sw, &sh) && sw > 0 && sh > 0) {
        usize src_bytes = (usize)sw * sh * 4u;
        u8 *src = (u8 *)malloc(src_bytes);
        if (!src) return false;
        bool ok = rhi_texture_read_pixels(dev, tex, src, src_bytes);
        if (!ok) {
            LOG_WARN("MatArray: texture readback failed (%u:%u)",
                     tex.index, tex.generation);
        } else if (sw == arr_w && sh == arr_h) {
            memcpy(layer_buf, src, layer_bytes);
        } else {
            mat_arr_resample_rgba8(src, sw, sh, layer_buf, arr_w, arr_h);
        }
        free(src);
        return ok;
    }
    for (u32 p = 0; p < arr_w * arr_h; p++)
        memcpy(layer_buf + (usize)p * 4u, solid, 4u);
    return true;
}

/* Build the arrays from the bake-time material groups. Fills
 * out_group_layer[g] with the array layer for group g (0 = fallback).
 * Returns false (and leaves set->ready false) on any failure — callers fall
 * back to the R437 per-group path. */
static bool mat_array_set_build(MatArraySet *set, RHIDevice *dev, const Scene *scene,
                                const u32 *mat_indices, u32 group_count,
                                u32 *out_group_layer) {
    memset(set, 0, sizeof(*set));
    for (u32 g = 0; g < group_count; g++) out_group_layer[g] = 0u;
    if (!dev || !scene || group_count == 0) return false;

    /* Collect unique readable (albedo, MR, emissive, occlusion, normal)
     * texture quintuples (handle dedup). A texture that fails the size query
     * degrades to "absent" for that channel (the layer then carries the
     * channel's neutral fill). */
    RHITexture uniq_alb[MAT_ARR_MAX_LAYERS - 1u];
    RHITexture uniq_mr[MAT_ARR_MAX_LAYERS - 1u];
    RHITexture uniq_em[MAT_ARR_MAX_LAYERS - 1u]; /* R582 */
    RHITexture uniq_occ[MAT_ARR_MAX_LAYERS - 1u]; /* R583 */
    RHITexture uniq_nrm[MAT_ARR_MAX_LAYERS - 1u]; /* R594 */
    f32        uniq_fac[MAT_ARR_MAX_LAYERS - 1u][4];  /* R580/R581: part of the dedup key */
    f32        uniq_efac[MAT_ARR_MAX_LAYERS - 1u][4]; /* R582: rgb x strength, w flag */
    u32 ntex = 0;
    u32 arr_w = 1u, arr_h = 1u;
    for (u32 g = 0; g < group_count && ntex < MAT_ARR_MAX_LAYERS - 1u; g++) {
        u32 mi = mat_indices[g];
        if (mi >= scene->material_count) continue;
        RHITexture alb = scene->materials[mi].albedo;
        RHITexture mr  = scene->materials[mi].metallic_roughness;
        RHITexture em  = scene->materials[mi].emissive; /* R582 */
        RHITexture occ = scene->materials[mi].occlusion; /* R583 */
        RHITexture nrm = scene->materials[mi].normal_map; /* R594 */
        u32 tw = 0, th = 0;
        if (rhi_handle_valid(alb) &&
            (!rhi_texture_get_size(dev, alb, &tw, &th) || tw == 0 || th == 0))
            alb = RHI_HANDLE_NULL;
        if (rhi_handle_valid(alb)) {
            if (tw > MAT_ARR_MAX_SIZE) tw = MAT_ARR_MAX_SIZE;
            if (th > MAT_ARR_MAX_SIZE) th = MAT_ARR_MAX_SIZE;
            if (tw > arr_w) arr_w = tw;
            if (th > arr_h) arr_h = th;
        }
        tw = th = 0;
        if (rhi_handle_valid(mr) &&
            (!rhi_texture_get_size(dev, mr, &tw, &th) || tw == 0 || th == 0))
            mr = RHI_HANDLE_NULL;
        if (rhi_handle_valid(mr)) {
            if (tw > MAT_ARR_MAX_SIZE) tw = MAT_ARR_MAX_SIZE;
            if (th > MAT_ARR_MAX_SIZE) th = MAT_ARR_MAX_SIZE;
            if (tw > arr_w) arr_w = tw;
            if (th > arr_h) arr_h = th;
        }
        tw = th = 0;
        if (rhi_handle_valid(em) &&
            (!rhi_texture_get_size(dev, em, &tw, &th) || tw == 0 || th == 0))
            em = RHI_HANDLE_NULL;
        if (rhi_handle_valid(em)) {
            if (tw > MAT_ARR_MAX_SIZE) tw = MAT_ARR_MAX_SIZE;
            if (th > MAT_ARR_MAX_SIZE) th = MAT_ARR_MAX_SIZE;
            if (tw > arr_w) arr_w = tw;
            if (th > arr_h) arr_h = th;
        }
        tw = th = 0;
        if (rhi_handle_valid(occ) &&
            (!rhi_texture_get_size(dev, occ, &tw, &th) || tw == 0 || th == 0))
            occ = RHI_HANDLE_NULL;
        if (rhi_handle_valid(occ)) {
            if (tw > MAT_ARR_MAX_SIZE) tw = MAT_ARR_MAX_SIZE;
            if (th > MAT_ARR_MAX_SIZE) th = MAT_ARR_MAX_SIZE;
            if (tw > arr_w) arr_w = tw;
            if (th > arr_h) arr_h = th;
        }
        tw = th = 0;
        if (rhi_handle_valid(nrm) &&
            (!rhi_texture_get_size(dev, nrm, &tw, &th) || tw == 0 || th == 0))
            nrm = RHI_HANDLE_NULL;
        if (rhi_handle_valid(nrm)) {
            if (tw > MAT_ARR_MAX_SIZE) tw = MAT_ARR_MAX_SIZE;
            if (th > MAT_ARR_MAX_SIZE) th = MAT_ARR_MAX_SIZE;
            if (tw > arr_w) arr_w = tw;
            if (th > arr_h) arr_h = th;
        }
        /* R580/R581/R582: textureless materials keep layer 0 ONLY when
         * their factors are also neutral; otherwise they need a real layer
         * (neutral-filled textures + their own factors) so the factors
         * survive. The emissive flag = "emits" (any emissiveFactor x
         * strength component nonzero). R583: an occlusion texture alone
         * also forces a real layer (its texels would otherwise be lost).
         * R594: same for a normal texture. */
        f32 fac_m  = scene->materials[mi].metallic_factor;
        f32 fac_r  = scene->materials[mi].roughness_factor;
        f32 fac_ao = scene->materials[mi].occlusion_strength;
        f32 er = scene->materials[mi].emissive_factor[0] * scene->materials[mi].emissive_strength;
        f32 eg = scene->materials[mi].emissive_factor[1] * scene->materials[mi].emissive_strength;
        f32 eb = scene->materials[mi].emissive_factor[2] * scene->materials[mi].emissive_strength;
        f32 fac_em = (er != 0.0f || eg != 0.0f || eb != 0.0f) ? 1.0f : 0.0f;
        if (!rhi_handle_valid(alb) && !rhi_handle_valid(mr) &&
            !rhi_handle_valid(em) && !rhi_handle_valid(occ) &&
            !rhi_handle_valid(nrm) &&
            fac_m == 1.0f && fac_r == 1.0f && fac_ao == 1.0f && fac_em == 0.0f)
            continue; /* layer 0 */
        bool dup = false;
        for (u32 i = 0; i < ntex; i++)
            if (mat_arr_tex_same(uniq_alb[i], alb) && mat_arr_tex_same(uniq_mr[i], mr) &&
                mat_arr_tex_same(uniq_em[i], em) && mat_arr_tex_same(uniq_occ[i], occ) &&
                mat_arr_tex_same(uniq_nrm[i], nrm) &&
                uniq_fac[i][0] == fac_m && uniq_fac[i][1] == fac_r &&
                uniq_fac[i][2] == fac_ao && uniq_fac[i][3] == fac_em &&
                uniq_efac[i][0] == er && uniq_efac[i][1] == eg && uniq_efac[i][2] == eb) {
                dup = true;
                break;
            }
        if (dup) continue;
        uniq_alb[ntex] = alb;
        uniq_mr[ntex]  = mr;
        uniq_em[ntex]  = em;
        uniq_occ[ntex] = occ;
        uniq_nrm[ntex] = nrm;
        uniq_fac[ntex][0] = fac_m;
        uniq_fac[ntex][1] = fac_r;
        uniq_fac[ntex][2] = fac_ao;
        uniq_fac[ntex][3] = fac_em;
        uniq_efac[ntex][0] = er;
        uniq_efac[ntex][1] = eg;
        uniq_efac[ntex][2] = eb;
        uniq_efac[ntex][3] = fac_em;
        ntex++;
    }

    set->albedo_array = rhi_texture_array_create(dev, arr_w, arr_h, ntex + 1u,
                                                 RHI_FORMAT_R8G8B8A8_UNORM);
    set->mr_array     = rhi_texture_array_create(dev, arr_w, arr_h, ntex + 1u,
                                                 RHI_FORMAT_R8G8B8A8_UNORM);
    set->emissive_array = rhi_texture_array_create(dev, arr_w, arr_h, ntex + 1u,
                                                   RHI_FORMAT_R8G8B8A8_UNORM); /* R582 */
    set->occlusion_array = rhi_texture_array_create(dev, arr_w, arr_h, ntex + 1u,
                                                    RHI_FORMAT_R8G8B8A8_UNORM); /* R583 */
    set->normal_array  = rhi_texture_array_create(dev, arr_w, arr_h, ntex + 1u,
                                                  RHI_FORMAT_R8G8B8A8_UNORM); /* R594 */
    if (!rhi_handle_valid(set->albedo_array) || !rhi_handle_valid(set->mr_array) ||
        !rhi_handle_valid(set->emissive_array) || !rhi_handle_valid(set->occlusion_array) ||
        !rhi_handle_valid(set->normal_array)) {
        LOG_WARN("MatArray: array create failed (%ux%ux%u)", arr_w, arr_h, ntex + 1u);
        if (rhi_handle_valid(set->albedo_array))
            rhi_texture_destroy(dev, set->albedo_array);
        if (rhi_handle_valid(set->mr_array))
            rhi_texture_destroy(dev, set->mr_array);
        if (rhi_handle_valid(set->emissive_array))
            rhi_texture_destroy(dev, set->emissive_array);
        if (rhi_handle_valid(set->occlusion_array))
            rhi_texture_destroy(dev, set->occlusion_array);
        if (rhi_handle_valid(set->normal_array))
            rhi_texture_destroy(dev, set->normal_array);
        set->albedo_array    = RHI_HANDLE_NULL;
        set->mr_array        = RHI_HANDLE_NULL;
        set->emissive_array  = RHI_HANDLE_NULL;
        set->occlusion_array = RHI_HANDLE_NULL;
        set->normal_array    = RHI_HANDLE_NULL;
        return false;
    }

    usize layer_bytes = (usize)arr_w * arr_h * 4u;
    u8 *layer_buf = (u8 *)malloc(layer_bytes);
    if (!layer_buf) {
        rhi_texture_destroy(dev, set->albedo_array);
        rhi_texture_destroy(dev, set->mr_array);
        rhi_texture_destroy(dev, set->emissive_array);
        rhi_texture_destroy(dev, set->occlusion_array);
        rhi_texture_destroy(dev, set->normal_array);
        set->albedo_array    = RHI_HANDLE_NULL;
        set->mr_array        = RHI_HANDLE_NULL;
        set->emissive_array  = RHI_HANDLE_NULL;
        set->occlusion_array = RHI_HANDLE_NULL;
        set->normal_array    = RHI_HANDLE_NULL;
        return false;
    }

    /* Layer 0: white albedo fallback (bind_material uses a 1x1 white; here it
     * must fill the whole layer) + neutral MR {255,128,0,255} (R442: the
     * fallback_mr neutral — metallic 0, roughness ~0.5) + white emissive
     * (R582: the white x factor convention; layer0's emissive factor is
     * zero, so the texel is irrelevant but the rule stays uniform) + white
     * occlusion (R583: r=1 -> ao=1 regardless of strength) + flat normal
     * (R594: tangent (0,0,1) — perturb_normal identity). */
    static const u8 white_rgba[4]      = {255u, 255u, 255u, 255u};
    static const u8 neutral_mr[4]      = {255u, 128u, 0u, 255u};
    static const u8 flat_normal_rgba[4] = {128u, 128u, 255u, 255u};
    bool ok = mat_arr_fill_layer(dev, RHI_HANDLE_NULL, white_rgba,
                                 layer_buf, arr_w, arr_h);
    if (ok) rhi_texture_array_upload_layer(dev, set->albedo_array, 0u, layer_buf, layer_bytes);
    if (ok) ok = mat_arr_fill_layer(dev, RHI_HANDLE_NULL, neutral_mr,
                                    layer_buf, arr_w, arr_h);
    if (ok) rhi_texture_array_upload_layer(dev, set->mr_array, 0u, layer_buf, layer_bytes);
    if (ok) ok = mat_arr_fill_layer(dev, RHI_HANDLE_NULL, white_rgba,
                                    layer_buf, arr_w, arr_h);
    if (ok) rhi_texture_array_upload_layer(dev, set->emissive_array, 0u, layer_buf, layer_bytes);
    if (ok) ok = mat_arr_fill_layer(dev, RHI_HANDLE_NULL, white_rgba,
                                    layer_buf, arr_w, arr_h);
    if (ok) rhi_texture_array_upload_layer(dev, set->occlusion_array, 0u, layer_buf, layer_bytes);
    if (ok) ok = mat_arr_fill_layer(dev, RHI_HANDLE_NULL, flat_normal_rgba,
                                    layer_buf, arr_w, arr_h);
    if (ok) rhi_texture_array_upload_layer(dev, set->normal_array, 0u, layer_buf, layer_bytes);

    for (u32 i = 0; i < ntex && ok; i++) {
        ok = mat_arr_fill_layer(dev, uniq_alb[i], white_rgba, layer_buf, arr_w, arr_h);
        if (ok) rhi_texture_array_upload_layer(dev, set->albedo_array, i + 1u, layer_buf, layer_bytes);
        if (ok) ok = mat_arr_fill_layer(dev, uniq_mr[i], neutral_mr, layer_buf, arr_w, arr_h);
        if (ok) rhi_texture_array_upload_layer(dev, set->mr_array, i + 1u, layer_buf, layer_bytes);
        /* R582: textureless emissive channels white-fill so factor-only
         * materials emit exactly their factor (glTF). */
        if (ok) ok = mat_arr_fill_layer(dev, uniq_em[i], white_rgba, layer_buf, arr_w, arr_h);
        if (ok) rhi_texture_array_upload_layer(dev, set->emissive_array, i + 1u, layer_buf, layer_bytes);
        /* R583: textureless occlusion channels white-fill so the shader's
         * mix(1.0, tex.r, strength) yields 1.0 (no occlusion, glTF). */
        if (ok) ok = mat_arr_fill_layer(dev, uniq_occ[i], white_rgba, layer_buf, arr_w, arr_h);
        if (ok) rhi_texture_array_upload_layer(dev, set->occlusion_array, i + 1u, layer_buf, layer_bytes);
        /* R594: textureless normal channels flat-fill so perturb_normal is
         * the identity on that layer (same convention as fallback_normal). */
        if (ok) ok = mat_arr_fill_layer(dev, uniq_nrm[i], flat_normal_rgba, layer_buf, arr_w, arr_h);
        if (ok) rhi_texture_array_upload_layer(dev, set->normal_array, i + 1u, layer_buf, layer_bytes);
    }
    free(layer_buf);

    if (!ok) {
        rhi_texture_destroy(dev, set->albedo_array);
        rhi_texture_destroy(dev, set->mr_array);
        rhi_texture_destroy(dev, set->emissive_array);
        rhi_texture_destroy(dev, set->occlusion_array);
        rhi_texture_destroy(dev, set->normal_array);
        set->albedo_array    = RHI_HANDLE_NULL;
        set->mr_array        = RHI_HANDLE_NULL;
        set->emissive_array  = RHI_HANDLE_NULL;
        set->occlusion_array = RHI_HANDLE_NULL;
        set->normal_array    = RHI_HANDLE_NULL;
        return false;
    }

    /* R580/R581: per-layer factor table (layer 0 = glTF-neutral (1,1,1,0)). */
    set->mat_factors[0][0] = 1.0f;
    set->mat_factors[0][1] = 1.0f;
    set->mat_factors[0][2] = 1.0f;
    set->mat_factors[0][3] = 0.0f;
    /* R582: per-layer emissive table (layer 0 = black). */
    set->emissive_factors[0][0] = 0.0f;
    set->emissive_factors[0][1] = 0.0f;
    set->emissive_factors[0][2] = 0.0f;
    set->emissive_factors[0][3] = 0.0f;
    for (u32 i = 0; i < ntex; i++) {
        set->mat_factors[i + 1u][0] = uniq_fac[i][0];
        set->mat_factors[i + 1u][1] = uniq_fac[i][1];
        set->mat_factors[i + 1u][2] = uniq_fac[i][2];
        set->mat_factors[i + 1u][3] = uniq_fac[i][3];
        set->emissive_factors[i + 1u][0] = uniq_efac[i][0];
        set->emissive_factors[i + 1u][1] = uniq_efac[i][1];
        set->emissive_factors[i + 1u][2] = uniq_efac[i][2];
        set->emissive_factors[i + 1u][3] = uniq_efac[i][3];
    }

    /* Group -> layer mapping (materials without a unique quintuple stay 0). */
    for (u32 g = 0; g < group_count; g++) {
        u32 mi = mat_indices[g];
        if (mi >= scene->material_count) continue;
        RHITexture alb = scene->materials[mi].albedo;
        RHITexture mr  = scene->materials[mi].metallic_roughness;
        RHITexture em  = scene->materials[mi].emissive; /* R582 */
        RHITexture occ = scene->materials[mi].occlusion; /* R594: drift repair */
        RHITexture nrm = scene->materials[mi].normal_map; /* R594 */
        /* R442: same degradation as the collect pass — a texture that fails
         * the size query counts as absent so the key matches. R594: the
         * occlusion/normal channels join the key — the R583 wiring grew the
         * collect pass to a texture quad but left this pass at the R582-era
         * triple, so materials differing only in their occlusion texture
         * collapsed onto the first matching layer (the second material's
         * occlusion texels were never sampled). */
        u32 qw = 0, qh = 0;
        if (rhi_handle_valid(alb) &&
            (!rhi_texture_get_size(dev, alb, &qw, &qh) || qw == 0 || qh == 0))
            alb = RHI_HANDLE_NULL;
        qw = qh = 0;
        if (rhi_handle_valid(mr) &&
            (!rhi_texture_get_size(dev, mr, &qw, &qh) || qw == 0 || qh == 0))
            mr = RHI_HANDLE_NULL;
        qw = qh = 0;
        if (rhi_handle_valid(em) &&
            (!rhi_texture_get_size(dev, em, &qw, &qh) || qw == 0 || qh == 0))
            em = RHI_HANDLE_NULL;
        qw = qh = 0;
        if (rhi_handle_valid(occ) &&
            (!rhi_texture_get_size(dev, occ, &qw, &qh) || qw == 0 || qh == 0))
            occ = RHI_HANDLE_NULL;
        qw = qh = 0;
        if (rhi_handle_valid(nrm) &&
            (!rhi_texture_get_size(dev, nrm, &qw, &qh) || qw == 0 || qh == 0))
            nrm = RHI_HANDLE_NULL;
        /* R580/R581/R582/R594: same key as the collect pass — texture
         * quintuple + factors; a textureless material with neutral factors
         * stays on layer 0. */
        f32 fac_m  = scene->materials[mi].metallic_factor;
        f32 fac_r  = scene->materials[mi].roughness_factor;
        f32 fac_ao = scene->materials[mi].occlusion_strength;
        f32 er = scene->materials[mi].emissive_factor[0] * scene->materials[mi].emissive_strength;
        f32 eg = scene->materials[mi].emissive_factor[1] * scene->materials[mi].emissive_strength;
        f32 eb = scene->materials[mi].emissive_factor[2] * scene->materials[mi].emissive_strength;
        f32 fac_em = (er != 0.0f || eg != 0.0f || eb != 0.0f) ? 1.0f : 0.0f;
        if (!rhi_handle_valid(alb) && !rhi_handle_valid(mr) &&
            !rhi_handle_valid(em) && !rhi_handle_valid(occ) &&
            !rhi_handle_valid(nrm) &&
            fac_m == 1.0f && fac_r == 1.0f && fac_ao == 1.0f && fac_em == 0.0f)
            continue;
        for (u32 i = 0; i < ntex; i++) {
            if (mat_arr_tex_same(uniq_alb[i], alb) && mat_arr_tex_same(uniq_mr[i], mr) &&
                mat_arr_tex_same(uniq_em[i], em) && mat_arr_tex_same(uniq_occ[i], occ) &&
                mat_arr_tex_same(uniq_nrm[i], nrm) &&
                uniq_fac[i][0] == fac_m && uniq_fac[i][1] == fac_r &&
                uniq_fac[i][2] == fac_ao && uniq_fac[i][3] == fac_em &&
                uniq_efac[i][0] == er && uniq_efac[i][1] == eg && uniq_efac[i][2] == eb) {
                out_group_layer[g] = i + 1u;
                break;
            }
        }
    }

    set->width = arr_w;
    set->height = arr_h;
    set->layers = ntex + 1u;
    set->ready = true;
    LOG_INFO("MatArray: %u layers (%ux%u) for %u material groups",
             set->layers, arr_w, arr_h, group_count);
    return true;
}

/* ---- Runtime mesh LOD for the mega buffer (phase 1) ----
 * Each static mega node bakes LOD0 plus up to LOD_GEN_MAX_LEVELS-1
 * simplified index lists that reuse the node's LOD0 vertices (absolute
 * indices, vertex_offset 0 -- the R687 convention). Commands are laid out
 * node-major: node b owns [node_cmd_base[b], node_cmd_base[b] + levels).
 * Every frame mega_lod_select picks a level per node from its screen-space
 * geometric error and writes the per-cmd masks every consumer path ANDs with
 * its visibility (camera: selected[], shadow passes: shadow_selected[]).
 * BREAK_LOD=0 bakes LOD0 only and leaves `active` false, which keeps every
 * path on its pre-LOD code. */
#define MEGA_LOD_LEVELS LOD_GEN_MAX_LEVELS

typedef struct {
    bool  active;              /* levels baked and BREAK_LOD on */
    u32   node_count;          /* dense mega nodes, bake order */
    u32   cmd_count;
    u32  *node_scene;          /* [node] scene node index */
    u32  *node_cmd_base;       /* [node] first cmd */
    u8   *node_level_count;    /* [node] 1..MEGA_LOD_LEVELS */
    u8   *node_level;          /* [node] camera level (hysteresis state) */
    u8   *node_shadow_level;   /* [node] min(level + shadow bias, count - 1) */
    f32  *node_err;            /* [node * MEGA_LOD_LEVELS] world-space error vs LOD0 */
    u32  *node_tris;           /* [node * MEGA_LOD_LEVELS] triangles per level */
    u32  *node_vbase;          /* [node] first LOD0 vertex (validation) */
    u32  *node_vcount;         /* [node] LOD0 vertex count (validation) */
    u32  *cmd_node;            /* [cmd] dense node */
    u8   *cmd_level;           /* [cmd] level */
    u32  *cmd_vbase;           /* [cmd] first vertex (authored levels differ from LOD0) */
    u32  *cmd_vcount;          /* [cmd] vertex count */
    u32  *selected;            /* [cmd] 1 = camera-visible level (two while fading) */
    u32  *shadow_selected;     /* [cmd] 1 = shadow level, always instantaneous */
    LodFade *fade;             /* [node] R703b; NULL when BREAK_LOD_FADE_MS=0 */
    i8   *cmd_dither;          /* [cmd] signed k, uploaded in first_instance high bits */
    DrawIndexedIndirectCmd *cmd_upload;   /* [cmd] bake-order upload scratch */
    DrawIndexedIndirectCmd *group_upload; /* [cmd] group-order upload scratch */
    f32   fade_s;
    /* last selection */
    u32   level_nodes[MEGA_LOD_LEVELS];   /* nodes per camera level */
    u32   level_tris[MEGA_LOD_LEVELS];    /* triangles per camera level (all nodes) */
    u32   vis_tris;            /* frustum-visible commands, both levels while fading */
    u32   vis_tris_lod0;       /* same nodes at LOD0 */
    u32   transitions;         /* camera level changes this frame */
    u32   fading;              /* nodes with two camera-visible commands */
    u32   shadow_tris;         /* all nodes at their shadow level */
    f64   select_ms;
    /* session totals (LOD_STATS at shutdown) */
    u64   frames;
    f64   select_ms_sum;
    u64   vis_tris_sum, vis_tris_lod0_sum, transitions_sum, fading_sum, shadow_tris_sum;
} MegaLod;

static MegaLod g_mega_lod;
static LodCache g_lod_cache;
static bool mega_lod_enabled = true;       /* BREAK_LOD (default 1) */
static f32  mega_lod_pixel_error = 1.0f;   /* BREAK_LOD_PIXEL_ERROR */
static u32  mega_lod_shadow_bias = 1u;     /* BREAK_LOD_SHADOW_BIAS */
static i32  mega_lod_trace_node = -1;      /* BREAK_LOD_TRACE=<dense node>: per-frame level log */
static bool mega_lod_selftest = false;     /* BREAK_LOD_SELFTEST=1: bake-table check */

typedef struct {
    RHIBuffer vbo;
    RHIBuffer ibo;
    u32       draw_cmd_count;
    u32       total_index_count;
    u32       lod0_index_count;   /* indices of the LOD0 cmds only (== total without LOD levels) */
    bool      valid;

    /* R437: single merged system holding ALL groups' cmds (group-sorted).
     * One compact dispatch per pass replaces the old G per-group
     * IndirectDrawSystem compacts; execute still loops groups (material
     * binds), with per-group offsets from group_cmd_offsets. */
    IndirectDrawSystem group_system;
    bool      group_system_ready;
    /* R441: separate ungrouped system for the material-array forward path —
     * cmds in bake order with first_instance = array layer. Kept apart from
     * group_system so the R437 grouped mechanism stays byte-identical as the
     * fallback (and keeps serving the deferred path). */
    IndirectDrawSystem array_system;
    bool      array_system_ready;
    MatArraySet mats;
    u32       mat_indices[MEGA_MAX_MAT_GROUPS];
    u32       mat_group_count;
    i32       cmd_mat_group[MEGA_MAX_CMDS];
    /* cmd -> scene node; one-to-many once a node bakes several LOD levels. */
    u32       cmd_node_index[MEGA_MAX_CMDS];
    NodeSphere node_spheres[16384];
    u32       sphere_count;
    /* R75-2: Pre-built inverse index — group→cmd list. Eliminates O(N×G)
     * linear scan in mega_mat_groups_draw/indirect (called 12-17×/frame). */
    u32       group_cmd_offsets[MEGA_MAX_MAT_GROUPS + 1]; /* prefix sums */
    u32       group_cmd_list[MEGA_MAX_CMDS];             /* sorted by group */
    /* R688: CPU copy of the baked draw cmds. Point-shadow faces (24 per
     * frame) and CSM cascades draw these directly after a CPU sphere test;
     * a per-face GPU cull + compact costs more than it saves. Heap, sized to
     * draw_cmd_count (was a fixed 64-entry array that switched the direct
     * path off for larger scenes). */
    DrawIndexedIndirectCmd *direct_cmds;
    bool      direct_ready;
    /* Runtime LOD tables (node x level layout + per-frame selection). */
    MegaLod  *lod;
} MegaBuffer;

static inline bool mega_lod_on(const MegaBuffer *mb) {
    return mb && mb->lod && mb->lod->active;
}

/* 1 when cmd ci is the camera-selected LOD level of its node (always 1 with
 * LOD off). */
static inline u32 mega_cmd_selected(const MegaBuffer *mb, u32 ci) {
    return mega_lod_on(mb) ? mb->lod->selected[ci] : 1u;
}

bool unified_cull_enabled = false;
bool unified_forward_enabled = false;
bool unified_deferred_enabled = false;
bool unified_shadow_enabled = false;
bool gpucull_enabled = false;
/* R441: material-indirect single-execute forward (texture array). Default on;
 * BREAK_MAT_INDIRECT=0 falls back to the R437 per-group loop. */
bool mat_indirect_enabled = true;

bool mega_direct_shadow_enabled = true;

/* R688: point-shadow faces (and, R691, CSM cascades) use
 * mega_draw_direct_culled when this holds. */
static bool mega_use_direct_shadow(const MegaBuffer *mb) {
    return mega_direct_shadow_enabled && mb && mb->valid && mb->direct_ready;
}

/* Draws every baked cmd whose node sphere passes the frustum. The mega VBO /
 * IBO and the depth pipeline must already be bound. Returns the draw count. */
static u32 mega_draw_direct_culled(const MegaBuffer *mb, RHICmdBuffer *cmd,
                                   const Mat4 *vp) {
    Frustum f = frustum_from_vp(vp);
    u32 n = 0u;
    if (mega_lod_on(mb)) {
        /* Runtime LOD: one draw per node, its shadow-selected level. */
        const MegaLod *L = mb->lod;
        for (u32 b = 0; b < L->node_count; b++) {
            u32 ni = L->node_scene[b];
            const NodeSphere *ns = &mb->node_spheres[ni];
            if (ns->r < 0.0f) continue;
            Vec3 ctr = {{ ns->cx, ns->cy, ns->cz }};
            if (!frustum_test_sphere(&f, ctr, ns->r)) continue;
            const DrawIndexedIndirectCmd *dc =
                &mb->direct_cmds[L->node_cmd_base[b] + L->node_shadow_level[b]];
            rhi_cmd_draw_indexed_base(cmd, dc->index_count, 1u, dc->first_index,
                                      dc->vertex_offset);
            n++;
        }
        return n;
    }
    for (u32 ci = 0; ci < mb->draw_cmd_count; ci++) {
        u32 ni = mb->cmd_node_index[ci];
        if (ni >= 16384u) continue;
        const NodeSphere *ns = &mb->node_spheres[ni];
        if (ns->r < 0.0f) continue;
        Vec3 ctr = {{ ns->cx, ns->cy, ns->cz }};
        if (!frustum_test_sphere(&f, ctr, ns->r)) continue;
        rhi_cmd_draw_indexed_base(cmd, mb->direct_cmds[ci].index_count, 1u,
                                  mb->direct_cmds[ci].first_index,
                                  mb->direct_cmds[ci].vertex_offset);
        n++;
    }
    return n;
}

static bool mega_use_unified_shadow(const MegaBuffer *mb) {
    return unified_shadow_enabled && gpucull_enabled && mb && mb->valid &&
           mb->mat_group_count > 0u;
}

static bool mega_use_unified_vis(bool deferred_pass) {
    if (!gpucull_enabled) return false;
    if (deferred_pass)
        return unified_deferred_enabled || unified_forward_enabled;
    return unified_forward_enabled;
}

static bool mega_unified_cull_draw(GPUCullSystem *gc, RHIDevice *dev, RHICmdBuffer *cmd,
                                   const f32 *vp, u32 vis_count,
                                   OcclusionCullSystem *occ,
                                   RHIPipeline restore_pipe,
                                   u32 sel_kind /* GPUCULL_SELECT_* LOD mask */) {
    if (!gc->unified_ready || !unified_cull_enabled ||
        vis_count == 0 || vis_count > MEGA_MAX_CMDS) {
        return false;
    }
    gpucull_set_selection_kind(gc, sel_kind);
    RHITexture hi_z = RHI_HANDLE_NULL;
    u32 hz_w = 0u, hz_h = 0u;
    if (occ && occ->enabled && rhi_handle_valid(occ->hi_z_texture)) {
        hi_z = occ->hi_z_texture;
        hz_w = occ->hi_z_width;
        hz_h = occ->hi_z_height;
    }
    gpucull_dispatch_unified(gc, cmd, vp, NULL, hi_z, hz_w, hz_h, RHI_HANDLE_NULL, true, false);
    /* R233-B: GL compute glUseProgram replaces the graphics program; VK uses a
     * separate bind point so this rebind is a cheap no-op on cache hit. */
    if (rhi_handle_valid(restore_pipe))
        rhi_cmd_bind_pipeline(cmd, restore_pipe);
    gpucull_execute_indirect_draws(gc, dev);
    return true;
}

static bool mega_unified_vis_flags(GPUCullSystem *gc, RHICmdBuffer *cmd,
                                   const f32 *vp, u32 vis_count,
                                   OcclusionCullSystem *occ, u32 *out_flags) {
    if (!gc->unified_ready || !unified_cull_enabled ||
        vis_count == 0 || vis_count > MEGA_MAX_CMDS || !out_flags) {
        return false;
    }
    gpucull_set_selection_kind(gc, GPUCULL_SELECT_CAMERA);
    RHITexture hi_z = RHI_HANDLE_NULL;
    u32 hz_w = 0u, hz_h = 0u;
    if (occ && occ->enabled && rhi_handle_valid(occ->hi_z_texture)) {
        hi_z = occ->hi_z_texture;
        hz_w = occ->hi_z_width;
        hz_h = occ->hi_z_height;
    }
    /* R169: Read previous-frame staging BEFORE recording this frame's dispatch
     * (Vulkan CB not yet submitted). First frame → all visible. */
    bool have = gpucull_read_vis_flags(gc, vis_count, out_flags);
    gpucull_dispatch_unified(gc, cmd, vp, NULL, hi_z, hz_w, hz_h,
                             gc->visible_flags_ssbo, false /* flags-only */,
                             true /* stage_readback */);
    if (!have) {
        for (u32 i = 0; i < vis_count; i++) out_flags[i] = 1u;
    }
    return true;
}

static u32 mega_mat_groups_draw(RHICmdBuffer *cmd, RenderState *render, Scene *scene,
                                MegaBuffer *mb,
                                const u32 *draw_vis,
                                RHIPipeline restore_pipe,
                                /* R589: non-NULL = clustered forward mode
                                 * (BREAK_FORWARD_CLUSTERED): rebind the light
                                 * grid texel buffers after the compact compute
                                 * and feed per-material glTF factors via the
                                 * clustered wrapper. NULL = legacy behavior. */
                                const LightSystem *cl_lights) {
    u32 calls = 0u;
    if (!mb || !mb->valid || !mb->group_system_ready) return 0u;
    /* R437: ONE merged compact for all groups (was G per-group compacts).
     * Visibility is uploaded in group-sorted order, matching the grouped cmd
     * upload at bake time. R76-3's single-barrier batching is preserved —
     * trivially, since there is only one compact left. */
    u32 total = mb->group_cmd_offsets[mb->mat_group_count];
    for (u32 ci = 0; ci < total; ci++) {
        g_vis_flags[ci] = draw_vis ? draw_vis[mb->group_cmd_list[ci]]
                                   : mega_cmd_selected(mb, mb->group_cmd_list[ci]);
    }
    indirect_draw_upload_visibility(&mb->group_system, render->device, g_vis_flags, total);
    indirect_draw_compact_no_barrier(&mb->group_system, render->device, cmd);
    rhi_cmd_memory_barrier(cmd);
    /* R234-A: GL compute glUseProgram replaces the graphics program; bind_material
     * only binds textures. Rebind before indirect execute (VK cache hit is cheap). */
    if (rhi_handle_valid(restore_pipe))
        rhi_cmd_bind_pipeline(cmd, restore_pipe);
    if (cl_lights) {
        /* The compact dispatch binds its own storage descriptor sets; rebind
         * the clustered light grid (set 1) before the grouped executes. */
        rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(cl_lights),
                                   light_system_grid_slot(cl_lights));
    }
    for (u32 g = 0; g < mb->mat_group_count; g++) {
        u32 mat_idx = mb->mat_indices[g];
        Material *mat = (mat_idx < scene->material_count) ? &scene->materials[mat_idx] : NULL;
        if (cl_lights) clustered_bind_material(cmd, render, &render->cl, mat, scene);
        else           bind_material(cmd, render, mat, scene);
        indirect_draw_execute_group(&mb->group_system, render->device, g);
        calls++;
    }
    return calls;
}

/* R441: single-execute material-array forward draw. One ungrouped compact
 * (bake-order cmds, first_instance = array layer), one material bind (array +
 * shared shadow/SSAO/IBL slots), one indirect execute — replaces the R437
 * per-group bind+execute loop when mat_indirect_enabled. draw_vis is indexed
 * in bake (cmd) order, unlike the grouped path's group-sorted order. */
static u32 mega_mat_arrays_draw(RHICmdBuffer *cmd, RenderState *render, MegaBuffer *mb,
                                const u32 *draw_vis,
                                const Mat4 *view, const Mat4 *proj,
                                const Vec3 *light_dir, const Vec3 *light_color,
                                const Vec3 *ambient, const Vec3 *cam_pos,
                                /* R600: prev-frame view-proj for the blinn (non-
                                 * clustered) arm's ForwardTemporal block. */
                                const Mat4 *prev_vp,
                                /* R592: true = clustered forward mode
                                 * (BREAK_FORWARD_CLUSTERED): bind the
                                 * CLUSTERED_ARR variant pipeline, publish the
                                 * per-layer factor tables, and feed all five
                                 * texture arrays. The call site emits the
                                 * frame state (emitter + light grid). */
                                bool clustered_arr) {
    if (!mb || !mb->valid || !mb->array_system_ready || !mb->mats.ready) return 0u;
    if (clustered_arr && !rhi_handle_valid(render->clustered_arr_pipeline))
        clustered_arr = false;
    if (!clustered_arr && !rhi_handle_valid(render->arr_pipeline)) return 0u;

    u32 total = mb->draw_cmd_count;
    for (u32 ci = 0; ci < total; ci++)
        g_vis_flags[ci] = draw_vis ? draw_vis[ci] : mega_cmd_selected(mb, ci);
    indirect_draw_upload_visibility(&mb->array_system, render->device, g_vis_flags, total);
    indirect_draw_compact_no_barrier(&mb->array_system, render->device, cmd);
    rhi_cmd_memory_barrier(cmd);

    /* R234-A: GL compute clobbers the graphics program — rebind, then push
     * the same lighting uniforms the blinn path set (arr pipeline locations). */
    rhi_cmd_bind_pipeline(cmd, clustered_arr ? render->clustered_arr_pipeline
                                             : render->arr_pipeline);
    /* R551-B: GL element/vertex buffer bindings are VAO state — the mega
     * VBO/IBO binds at the call site landed on the previous pipeline's VAO,
     * so the arr VAO has no element buffer and the indirect-count draw below
     * raises GL_INVALID_OPERATION (and would read a stale VBO). Rebind onto
     * this pipeline's VAO; VK binds are global so this is a no-op there. */
    rhi_cmd_bind_vertex_buffer(cmd, mb->vbo, 0);
    rhi_cmd_bind_index_buffer(cmd, mb->ibo, 0, true);
    Mat4 idm = mat4_identity(); /* mega verts are pre-transformed to world space */
    if (clustered_arr) {
        /* R592: frame state was emitted at the call site (uniform VALUES
         * persist across the compact compute on both backends). Publish the
         * per-layer factor tables into the frame UBO's factor region
         * (offsets 192+; R592 layout note at the buffer's creation). */
        rhi_cmd_set_uniform_mat4(cmd, render->car.cl_loc_model, &idm.e[0][0]);
        if (rhi_handle_valid(render->clustered_proj_ubo)) {
            /* R600: unchanged — the camera never entered this buffer. */
            const u32 factor_base = render->caps.shader_sidecar_paths
                                        ? (u32)sizeof(ClusterFrameUbo)
                                        : 3u * (u32)sizeof(Mat4);
            rhi_buffer_update_region(render->device, render->clustered_proj_ubo,
                                     factor_base,
                                     mb->mats.mat_factors, sizeof(mb->mats.mat_factors));
            rhi_buffer_update_region(render->device, render->clustered_proj_ubo,
                                     factor_base + (u32)sizeof(mb->mats.mat_factors),
                                     mb->mats.emissive_factors, sizeof(mb->mats.emissive_factors));
        }
        /* One bind for the whole pass: the five baked arrays (2D_ARRAY views
         * ride the shared COMBINED_IMAGE_SAMPLER layout unchanged) — R594:
         * the normal slot now receives the baked per-layer normal array
         * (flat-filled where a material has no normal map) instead of the
         * 1-layer flat fallback — plus the same shadow/SSAO/IBL/point-shadow
         * slots bind_material would use. */
        rhi_cmd_bind_material_textures_ibl(cmd,
            mb->mats.albedo_array, mb->mats.mr_array, mb->mats.normal_array,
            mb->mats.emissive_array, mb->mats.occlusion_array,
            render->shadow_map.depth_tex, render->ssao_tex,
            render->sampler, render->ibl.brdf_lut, render->ibl.irradiance_map,
            render->ibl.prefilter_map, g_psc.count > 0u ? g_psc.tex : NULL, g_psc.count);
    } else {
    rhi_cmd_set_uniform_mat4(cmd, render->arr_loc_model, &idm.e[0][0]);
    rhi_cmd_set_uniform_mat4(cmd, render->arr_loc_view, &view->e[0][0]);
    rhi_cmd_set_uniform_mat4(cmd, render->arr_loc_proj, &proj->e[0][0]);
    rhi_cmd_set_uniform_vec3(cmd, render->arr_loc_light_dir,
                             light_dir->e[0], light_dir->e[1], light_dir->e[2]);
    rhi_cmd_set_uniform_vec3(cmd, render->arr_loc_light_color,
                             light_color->e[0], light_color->e[1], light_color->e[2]);
    rhi_cmd_set_uniform_vec3(cmd, render->arr_loc_ambient,
                             ambient->e[0], ambient->e[1], ambient->e[2]);
    /* R600: u_camera_pos left this path's loose-uniform set for the
     * ForwardTemporal block, so the camera is published and bound here the
     * way the blinn_phong frame path does it — not written as a uniform that
     * resolves -1 on every backend now. R606: at the index the active shader
     * declares (binding 0 in GLSL, register b1 on D3D12). */
    forward_temporal_ubo_write(render->device, render->forward_temporal_ubo,
                               cam_pos, prev_vp);
    rhi_cmd_bind_uniform_buffer(cmd, render->forward_temporal_ubo,
                                render->temporal_ubo_binding);

    /* One bind for the whole pass: slot 0 = array, the rest reuse the same
     * fallback/shadow/SSAO/IBL slots bind_material would use. */
    rhi_cmd_bind_material_textures_ibl(cmd,
        mb->mats.albedo_array, render->fallback_mr, render->fallback_normal,
        render->fallback_emissive, render->fallback_tex,
        render->shadow_map.depth_tex, render->ssao_tex,
        render->sampler, render->ibl.brdf_lut, render->ibl.irradiance_map,
        render->ibl.prefilter_map, g_psc.count > 0u ? g_psc.tex : NULL, g_psc.count);
    }

    indirect_draw_execute(&mb->array_system, render->device);
    return 1u;
}

/* R442: single-execute material-array G-Buffer draw — the deferred counterpart
 * of mega_mat_arrays_draw. Reuses the same ungrouped array_system (bake-order
 * cmds, first_instance = array layer); one bind puts the albedo array on slot
 * 0 and the MR array on slot 2 (the only two samplers gbuffer_arr reads), one
 * indirect execute writes all 4 MRT attachments. draw_vis is bake-ordered. */
static u32 mega_mat_arrays_draw_gbuffer(RHICmdBuffer *cmd, RenderState *render,
                                        DeferredSystem *dsys, MegaBuffer *mb,
                                        const u32 *draw_vis,
                                        const Mat4 *view, const Mat4 *proj,
                                        const Mat4 *prev_mvp) {
    if (!mb || !mb->valid || !mb->array_system_ready || !mb->mats.ready) return 0u;
    if (!dsys || !rhi_handle_valid(dsys->gbuffer_arr_pipeline)) return 0u;

    u32 total = mb->draw_cmd_count;
    for (u32 ci = 0; ci < total; ci++)
        g_vis_flags[ci] = draw_vis ? draw_vis[ci] : mega_cmd_selected(mb, ci);
    indirect_draw_upload_visibility(&mb->array_system, render->device, g_vis_flags, total);
    indirect_draw_compact_no_barrier(&mb->array_system, render->device, cmd);
    rhi_cmd_memory_barrier(cmd);

    /* R234-A: GL compute clobbers the graphics program — rebind, then push. */
    rhi_cmd_bind_pipeline(cmd, dsys->gbuffer_arr_pipeline);
    /* R551-B: same VAO-state rebind as mega_mat_arrays_draw — the gbuffer_arr
     * VAO otherwise has no element buffer for the indirect-count draw. */
    rhi_cmd_bind_vertex_buffer(cmd, mb->vbo, 0);
    rhi_cmd_bind_index_buffer(cmd, mb->ibo, 0, true);
    Mat4 idm = mat4_identity(); /* mega verts are pre-transformed to world space */
    if (dsys->_loc_gbuf_arr_model >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_arr_model, &idm.e[0][0]);
    if (dsys->_loc_gbuf_arr_view >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_arr_view, &view->e[0][0]);
    if (dsys->_loc_gbuf_arr_proj >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_arr_proj, &proj->e[0][0]);
    if (dsys->_loc_gbuf_arr_prev_mvp >= 0)
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_arr_prev_mvp, &prev_mvp->e[0][0]);
    if (dsys->_loc_gbuf_arr_vp >= 0) {
        /* R658: the D3D12 sidecar's folded view*proj (R644 for the static
         * pipeline). */
        Mat4 vp = mat4_mul(*proj, *view);
        rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_arr_vp, &vp.e[0][0]);
    }

    /* One bind for the whole pass: slot 0 = albedo array, slot 2 = MR array,
     * slot 3 = normal array (R595: R594's baked per-layer normal maps drive
     * the gbuffer_arr perturbation), slot 4 = emissive array (R582),
     * slot 15/9 = occlusion array (R583); the rest reuse the shared
     * fallback/shadow/SSAO/IBL slots (unsampled by the gbuffer_arr shaders). */
    rhi_cmd_bind_material_textures_ibl(cmd,
        mb->mats.albedo_array, mb->mats.mr_array, mb->mats.normal_array,
        mb->mats.emissive_array, mb->mats.occlusion_array,
        render->shadow_map.depth_tex, render->ssao_tex,
        render->sampler, render->ibl.brdf_lut, render->ibl.irradiance_map,
        render->ibl.prefilter_map, g_psc.count > 0u ? g_psc.tex : NULL, g_psc.count);

    /* R580/R581: bind the per-layer factor UBO (uploads when the bake staged
     * a new table) before the single execute — layer i scales the MR texel,
     * AO and emissive flag of array layer i in gbuffer_arr.{frag,_vk.frag}. */
    deferred_bind_gbuffer_factor_array(dsys, cmd);

    indirect_draw_execute(&mb->array_system, render->device);
    return 1u;
}

static u32 mega_count_visible_draws(const MegaBuffer *mb, const u32 *draw_vis) {
    if (!mb || !mb->valid) return 0u;
    u32 n = mb->draw_cmd_count;
    if (!draw_vis) return mega_lod_on(mb) ? mb->lod->node_count : n;
    u32 vis = 0u;
    for (u32 i = 0; i < n; i++)
        if (draw_vis[i]) vis++;
    return vis;
}

static u32 mega_count_visible_node_vis(const MegaBuffer *mb, const u8 *node_vis) {
    if (!mb || !mb->valid || !node_vis) return mega_count_visible_draws(mb, NULL);
    u32 vis = 0u;
    for (u32 ci = 0; ci < mb->draw_cmd_count; ci++) {
        u32 ni = mb->cmd_node_index[ci];
        /* R155: Guard against ni >= 16384 — g_node_vis is [16384] but cmd_node_index
         * stores original node indices which can exceed 16384 when scene.node_count > 16384. */
        if (!mega_cmd_selected(mb, ci)) continue;
        if (ni >= 16384 || node_vis[ni]) vis++;
    }
    return vis;
}

/* Runtime LOD, R169 flags-only path: the read-back flags are last frame's
 * cull masked by last frame's selection. Fold them back to the node (visible
 * if any level was visible) and apply THIS frame's selection, so a level
 * switch never leaves a frame where neither level draws. */
static void mega_lod_fold_vis(const MegaBuffer *mb, u32 *draw_vis) {
    if (!mega_lod_on(mb) || !draw_vis) return;
    const MegaLod *L = mb->lod;
    for (u32 b = 0; b < L->node_count; b++) {
        u32 base = L->node_cmd_base[b], lc = L->node_level_count[b];
        u32 any = 0u;
        for (u32 l = 0; l < lc; l++) any |= draw_vis[base + l];
        for (u32 l = 0; l < lc; l++)
            draw_vis[base + l] = (any && L->selected[base + l]) ? 1u : 0u;
    }
}

static void mega_lod_free(MegaLod *L) {
    if (!L) return;
    free(L->node_scene); free(L->node_cmd_base); free(L->node_level_count);
    free(L->node_level); free(L->node_shadow_level); free(L->node_err);
    free(L->node_tris); free(L->node_vbase); free(L->node_vcount);
    free(L->cmd_node); free(L->cmd_level); free(L->cmd_vbase); free(L->cmd_vcount);
    free(L->selected); free(L->shadow_selected);
    free(L->fade); free(L->cmd_dither); free(L->cmd_upload); free(L->group_upload);
    memset(L, 0, sizeof(*L));
}

static bool mega_lod_alloc(MegaLod *L, u32 node_count, u32 cmd_count) {
    memset(L, 0, sizeof(*L));
    L->node_count = node_count;
    L->cmd_count = cmd_count;
    L->node_scene        = (u32 *)calloc(node_count, sizeof(u32));
    L->node_cmd_base     = (u32 *)calloc(node_count, sizeof(u32));
    L->node_level_count  = (u8 *)calloc(node_count, 1);
    L->node_level        = (u8 *)calloc(node_count, 1);
    L->node_shadow_level = (u8 *)calloc(node_count, 1);
    L->node_err          = (f32 *)calloc((usize)node_count * MEGA_LOD_LEVELS, sizeof(f32));
    L->node_tris         = (u32 *)calloc((usize)node_count * MEGA_LOD_LEVELS, sizeof(u32));
    L->node_vbase        = (u32 *)calloc(node_count, sizeof(u32));
    L->node_vcount       = (u32 *)calloc(node_count, sizeof(u32));
    L->cmd_node          = (u32 *)calloc(cmd_count, sizeof(u32));
    L->cmd_level         = (u8 *)calloc(cmd_count, 1);
    L->cmd_vbase         = (u32 *)calloc(cmd_count, sizeof(u32));
    L->cmd_vcount        = (u32 *)calloc(cmd_count, sizeof(u32));
    L->selected          = (u32 *)calloc(cmd_count, sizeof(u32));
    L->shadow_selected   = (u32 *)calloc(cmd_count, sizeof(u32));
    if (!L->node_scene || !L->node_cmd_base || !L->node_level_count || !L->node_level ||
        !L->node_shadow_level || !L->node_err || !L->node_tris || !L->node_vbase ||
        !L->node_vcount || !L->cmd_node || !L->cmd_level || !L->cmd_vbase ||
        !L->cmd_vcount || !L->selected ||
        !L->shadow_selected) {
        mega_lod_free(L);
        return false;
    }
    L->fade_s = lod_fade_seconds();
    if (L->fade_s > 0.0f) {
        L->fade = (LodFade *)calloc(node_count, sizeof(LodFade));
        L->cmd_dither = (i8 *)calloc(cmd_count, 1);
        L->cmd_upload = (DrawIndexedIndirectCmd *)malloc((usize)cmd_count * sizeof(DrawIndexedIndirectCmd));
        L->group_upload = (DrawIndexedIndirectCmd *)malloc((usize)cmd_count * sizeof(DrawIndexedIndirectCmd));
        if (!L->fade || !L->cmd_dither || !L->cmd_upload || !L->group_upload) {
            LOG_WARN("Mega LOD: fade scratch alloc failed; level switches pop");
            free(L->fade); free(L->cmd_dither); free(L->cmd_upload); free(L->group_upload);
            L->fade = NULL; L->cmd_dither = NULL; L->cmd_upload = NULL; L->group_upload = NULL;
            L->fade_s = 0.0f;
        }
    }
    return true;
}

/* R705: glTF MSFT_lod levels (asset.c links them on the base Mesh). Each
 * authored level keeps its own vertices; its error is the measured symmetric
 * deviation from LOD0 (lod_authored_error, local units), made non-decreasing
 * so the shared screen-error selection, hysteresis and fade apply unchanged.
 * rel_error is stored relative to scale = local AABB diagonal so that
 * rel_error * scale reproduces the measured value like simplifier levels.
 * MSFT_screencoverage is not used. Returns false (ml = LOD0 only) on failure. */
static bool mesh_lod_authored(RHIDevice *dev, const Scene *scene, const Mesh *m,
                              LodMeshLevels *ml) {
    if (m->authored_lod_count == 0u || m->vertex_count == 0u || m->index_count < 3u) return false;
    memset(ml, 0, sizeof(*ml));
    ml->level_count = 1u;
    ml->index_count[0] = m->index_count;
    usize bvb = (usize)m->vertex_count * 32u, bib = (usize)m->index_count * sizeof(u32);
    f32 *base = (f32 *)malloc(bvb);
    u32 *base_i = (u32 *)malloc(bib);
    if (!base || !base_i || !rhi_buffer_read(dev, m->vertex_buf, base, 0, bvb) ||
        !rhi_buffer_read(dev, m->index_buf, base_i, 0, bib)) {
        free(base); free(base_i);
        return false;
    }
    Vec3 ext = vec3_sub(m->aabb_max, m->aabb_min);
    f32 diag = vec3_len(ext);
    ml->scale = diag > 1e-6f ? diag : 1.0f;
    bool ok = true;
    u32 n = m->authored_lod_count < MEGA_LOD_LEVELS - 1u ? m->authored_lod_count : MEGA_LOD_LEVELS - 1u;
    for (u32 l = 1; l <= n && ok; l++) {
        u32 alt_index = m->authored_lod[l - 1u];
        if (alt_index >= scene->mesh_count) { ok = false; break; }
        const Mesh *alt = &scene->meshes[alt_index];
        if (!alt->vertex_count || alt->index_count < 3u || alt->index_count % 3u != 0u) {
            ok = false;
            break;
        }
        u32 *indices = (u32 *)malloc((usize)alt->index_count * sizeof(u32));
        f32 *verts = (f32 *)malloc((usize)alt->vertex_count * 32u);
        if (!indices || !verts ||
            !rhi_buffer_read(dev, alt->index_buf, indices, 0, (usize)alt->index_count * sizeof(u32)) ||
            !rhi_buffer_read(dev, alt->vertex_buf, verts, 0, (usize)alt->vertex_count * 32u)) {
            free(indices); free(verts);
            ok = false;
            break;
        }
        f32 err = lod_authored_error(base, m->vertex_count, base_i, m->index_count,
                                     verts, alt->vertex_count, indices, alt->index_count, 32u);
        free(verts);
        if (err < 0.0f) { free(indices); ok = false; break; }
        f32 rel = err / ml->scale;
        if (rel < ml->rel_error[l - 1u]) rel = ml->rel_error[l - 1u];
        ml->indices[l] = indices;
        ml->index_count[l] = alt->index_count;
        ml->rel_error[l] = rel;
        ml->level_count = l + 1u;
    }
    free(base); free(base_i);
    if (!ok) {
        lod_mesh_levels_free(ml);
        ml->level_count = 1u;
        ml->index_count[0] = m->index_count;
        return false;
    }
    ml->authored = true;
    return true;
}

/* Read one mesh back and simplify it in its local space (32-byte Vertex).
 * Always leaves ml->level_count >= 1. Authored alternatives bypass both the
 * simplifier and its disk cache; their own vertices are appended at bake time. */
static void mesh_lod_generate(RHIDevice *dev, const Scene *scene, const Mesh *m,
                              u32 mesh_index, LodMeshLevels *ml) {
    if (mesh_lod_authored(dev, scene, m, ml)) {
        LOG_INFO("LOD authored: mesh %u levels=%u rel_err=%.6f/%.6f scale=%.3f",
                 mesh_index, ml->level_count, ml->rel_error[1], ml->rel_error[2], ml->scale);
        return;
    }
    if (m->authored_lod_count > 0u)
        LOG_WARN("LOD: authored mesh %u could not be used; generating LODs", mesh_index);
    ml->level_count = 1u;
    ml->index_count[0] = m->index_count;
    usize vb = (usize)m->vertex_count * 32u, ib = (usize)m->index_count * sizeof(u32);
    f32 *v = (f32 *)malloc(vb);
    u32 *ix = (u32 *)malloc(ib);
    if (v && ix && rhi_buffer_read(dev, m->vertex_buf, v, 0, vb) &&
        rhi_buffer_read(dev, m->index_buf, ix, 0, ib)) {
        lod_cache_generate(&g_lod_cache, v, m->vertex_count, 32u, ix, m->index_count,
                           MEGA_LOD_LEVELS, ml);
    } else {
        LOG_WARN("LOD: failed to read mesh %u; LOD0 only", mesh_index);
    }
    free(v);
    free(ix);
    if (ml->level_count == 0u) { ml->level_count = 1u; ml->index_count[0] = m->index_count; }
}

/* Simplify every unique mesh used by a mega node once, in its local space.
 * Returns scene->mesh_count entries (level_count 0 = mesh not used / not
 * read), or NULL. */
static LodMeshLevels *mega_lod_generate(RHIDevice *dev, const Scene *scene) {
    if (!dev || !scene || scene->mesh_count == 0u) return NULL;
    LodMeshLevels *out = (LodMeshLevels *)calloc(scene->mesh_count, sizeof(LodMeshLevels));
    if (!out) return NULL;
    u64 t0 = time_microseconds();
    u32 meshes = 0u, simplified = 0u;
    u64 tris[MEGA_LOD_LEVELS] = {0};
    for (u32 ni = 0; ni < scene->node_count; ni++) {
        const SceneNode *nd = &scene->nodes[ni];
        if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene->mesh_count) continue;
        const Mesh *m = &scene->meshes[nd->mesh_index];
        if (m->vertex_count == 0 || m->index_count == 0) continue;
        LodMeshLevels *ml = &out[nd->mesh_index];
        if (ml->level_count != 0u) continue;
        meshes++;
        if (m->authored_lod_count == 0u && m->index_count / 3u < LOD_GEN_MIN_TRIANGLES) {
            ml->level_count = 1u;
            ml->index_count[0] = m->index_count;
            tris[0] += m->index_count / 3u;
            continue;
        }
        mesh_lod_generate(dev, scene, m, nd->mesh_index, ml);
        if (ml->level_count > 1u) simplified++;
        for (u32 l = 0; l < ml->level_count; l++) tris[l] += ml->index_count[l] / 3u;
        LOG_DEBUG("LOD: mesh %u: %u levels, tris %u/%u/%u rel_err %.4f/%.4f scale %.3f",
                  nd->mesh_index, ml->level_count, ml->index_count[0] / 3u,
                  ml->index_count[1] / 3u, ml->index_count[2] / 3u,
                  ml->rel_error[1], ml->rel_error[2], ml->scale);
    }
    f64 ms = (f64)(time_microseconds() - t0) / 1000.0;
    LOG_INFO("LOD gen: %u unique meshes, %u simplified, unique-mesh tris L0=%llu L1=%llu L2=%llu, %.1f ms (serial)",
             meshes, simplified, (unsigned long long)tris[0], (unsigned long long)tris[1],
             (unsigned long long)tris[2], ms);
    return out;
}

/* Per-frame camera/shadow level selection. Distance is measured from the
 * camera to the node's bounding-sphere surface (center = mega node sphere,
 * not the node origin). */
static void mega_lod_select(MegaBuffer *mb, Vec3 cam_pos, f32 fov, f32 screen_h,
                            const Frustum *fr) {
    if (!mega_lod_on(mb)) return;
    MegaLod *L = mb->lod;
    u64 t0 = time_microseconds();
    f32 pf = lod_screen_proj_factor(fov, screen_h);
    memset(L->level_nodes, 0, sizeof(L->level_nodes));
    memset(L->level_tris, 0, sizeof(L->level_tris));
    L->vis_tris = 0u;
    L->vis_tris_lod0 = 0u;
    L->transitions = 0u;
    L->fading = 0u;
    L->shadow_tris = 0u;
    f64 now = (f64)t0 / 1e6;
    for (u32 b = 0; b < L->node_count; b++) {
        const NodeSphere *ns = &mb->node_spheres[L->node_scene[b]];
        u32 lc = L->node_level_count[b];
        u32 cur = L->node_level[b];
        u32 lvl = 0u;
        f32 dx = ns->cx - cam_pos.e[0], dy = ns->cy - cam_pos.e[1], dz = ns->cz - cam_pos.e[2];
        if (lc > 1u) {
            f32 dist = sqrtf(dx * dx + dy * dy + dz * dz) - (ns->r > 0.0f ? ns->r : 0.0f);
            lvl = lod_select_by_screen_error(&L->node_err[(usize)b * MEGA_LOD_LEVELS], lc,
                                             dist, pf, mega_lod_pixel_error, cur);
        }
        if (lvl != cur) L->transitions++;
        u32 sl = lvl + mega_lod_shadow_bias;
        if (sl > lc - 1u) sl = lc - 1u;
        L->node_level[b] = (u8)lvl;
        L->node_shadow_level[b] = (u8)sl;
        u32 base = L->node_cmd_base[b];
        u32 draws = 1u;
        if (L->fade) {
            lod_fade_update(&L->fade[b], lvl, now, L->fade_s);
            draws = lod_fade_write_commands(&L->fade[b], now, L->fade_s, lc,
                                            L->selected + base, L->cmd_dither + base);
            if (draws == 2u) L->fading++;
        } else {
            for (u32 l = 0; l < lc; l++) L->selected[base + l] = (l == lvl) ? 1u : 0u;
        }
        for (u32 l = 0; l < lc; l++) L->shadow_selected[base + l] = (l == sl) ? 1u : 0u;
        const u32 *tris = &L->node_tris[(usize)b * MEGA_LOD_LEVELS];
        L->level_nodes[lvl]++;
        L->level_tris[lvl] += tris[lvl];
        L->shadow_tris += tris[sl];
        if (fr && ns->r >= 0.0f) {
            Vec3 c = {{ ns->cx, ns->cy, ns->cz }};
            if (frustum_test_sphere(fr, c, ns->r)) {
                if (L->fade) {
                    for (u32 l = 0; l < lc; l++)
                        if (L->selected[base + l]) L->vis_tris += tris[l];
                } else {
                    L->vis_tris += tris[lvl];
                }
                L->vis_tris_lod0 += tris[0];
            }
        }
    }
    L->select_ms = (f64)(time_microseconds() - t0) / 1000.0;
    L->frames++;
    L->select_ms_sum += L->select_ms;
    L->vis_tris_sum += L->vis_tris;
    L->vis_tris_lod0_sum += L->vis_tris_lod0;
    L->transitions_sum += L->transitions;
    L->fading_sum += L->fading;
    L->shadow_tris_sum += L->shadow_tris;
}

static void mega_lod_update_cmds(RHICmdBuffer *cmd, RHIBuffer buf,
                                 const DrawIndexedIndirectCmd *cmds, u32 count) {
    usize bytes = (usize)count * sizeof(*cmds);
    for (usize off = 0; off < bytes; ) {
        usize n = bytes - off;
        if (n > 65536u) n = 65536u;
        rhi_cmd_update_buffer(cmd, buf, off, (const u8 *)cmds + off, n);
        off += n;
    }
}

static void mega_lod_upload_fade_commands(MegaBuffer *mb, RHICmdBuffer *cmd) {
    if (!mega_lod_on(mb) || !mb->lod->fade || !mb->direct_ready || !cmd) return;
    MegaLod *L = mb->lod;
    for (u32 ci = 0; ci < mb->draw_cmd_count; ci++) {
        L->cmd_upload[ci] = mb->direct_cmds[ci];
        L->cmd_upload[ci].first_instance =
            lod_fade_pack_first_instance(L->cmd_upload[ci].first_instance, L->cmd_dither[ci]);
    }
    if (mb->group_system_ready) {
        u32 total = mb->group_cmd_offsets[mb->mat_group_count];
        for (u32 gi = 0; gi < total; gi++)
            L->group_upload[gi] = L->cmd_upload[mb->group_cmd_list[gi]];
        mega_lod_update_cmds(cmd, mb->group_system.all_draws_buf, L->group_upload, total);
    }
    if (mb->array_system_ready)
        mega_lod_update_cmds(cmd, mb->array_system.all_draws_buf, L->cmd_upload, mb->draw_cmd_count);
}

/* ---- Runtime mesh LOD for ECS instanced meshes (phase 2.1) ----
 * Entities with CTransform + CMeshRef are drawn by the forward instanced
 * path, one instanced draw per mesh. With LOD on, every mesh referenced by
 * an entity at startup (plus mesh 0, the spawn default) gets the same
 * LOD1/LOD2 index lists as the mega path (shared LOD0 vertices; the levels
 * live in one extra index buffer per mesh, LOD0 keeps Mesh.index_buf). Each
 * frame every frustum-visible instance picks its level from its screen-space
 * error (bounding-sphere surface distance, hysteresis per entity slot), and
 * the draw groups instances by (mesh, level). ECS instances are not drawn
 * by any shadow pass or the deferred G-buffer, so there is no shadow level.
 * Skinned meshes never go through this path (they are drawn per primitive
 * with the joint palette); their LOD is the separate SkinLod below (R707c).
 * BREAK_LOD=0 skips the setup and leaves `active` false, which keeps the
 * gather loop and the per-mesh draw on their pre-LOD code. */
#define ECS_LOD_LEVELS LOD_GEN_MAX_LEVELS
/* vkCmdUpdateBuffer's 65536-byte cap / 128 bytes per instance row. */
#define ECS_LOD_DRAW_CHUNK 512u

typedef struct {
    bool       active;
    u32        mesh_count;         /* scene meshes the tables were built for */
    u32        inst_cap;
    u8        *mesh_level_count;   /* [mesh] 1..ECS_LOD_LEVELS */
    f32       *mesh_err;           /* [mesh * L] local-space error vs LOD0 */
    u32       *mesh_tris;          /* [mesh * L] triangles per level */
    u32       *mesh_first;         /* [mesh * L] first index in mesh_ibo (levels >= 1) */
    f32       *mesh_sphere;        /* [mesh * 4] local AABB center xyz + half diagonal */
    RHIBuffer *mesh_ibo;           /* [mesh] LOD1.. indices; invalid when 1 level */
    RHIBuffer *mesh_vbo;           /* [mesh * L] authored vertex buffers; invalid = share LOD0 */
    LodInstanceState st;           /* per entity slot (index, generation + 1) */
    u8        *inst_level;         /* [inst_cap] level of this frame's instance k */
    u32       *bucket_off;         /* [mesh * L + 1] */
    u32       *bucket_order;       /* [inst_cap] */
    LodFade   *fade;               /* [ECS_MAX_ENTITIES] cross-fade state (R703a); NULL = off */
    f32        fade_s;             /* BREAK_LOD_FADE_MS / 1000 */
    /* last frame */
    u32   level_inst[ECS_LOD_LEVELS];
    u32   vis_tris, vis_tris_lod0, transitions, draws, fading;
    f64   select_ms;
    /* session totals (ECS_LOD_STATS at shutdown) */
    u64   frames;
    f64   select_ms_sum;
    u64   vis_tris_sum, vis_tris_lod0_sum, transitions_sum, draws_sum, fading_sum;
} EcsLod;

static EcsLod g_ecs_lod;

static void ecs_lod_free(EcsLod *E, RHIDevice *dev) {
    if (!E) return;
    if (E->mesh_ibo && dev) {
        for (u32 i = 0; i < E->mesh_count; i++)
            if (rhi_handle_valid(E->mesh_ibo[i])) rhi_buffer_destroy(dev, E->mesh_ibo[i]);
    }
    free(E->mesh_level_count); free(E->mesh_err); free(E->mesh_tris); free(E->mesh_first);
    free(E->mesh_sphere); free(E->mesh_ibo); free(E->mesh_vbo); free(E->st.level); free(E->st.tag);
    free(E->inst_level); free(E->bucket_off); free(E->bucket_order); free(E->fade);
    u64 frames = E->frames, vt = E->vis_tris_sum, vt0 = E->vis_tris_lod0_sum;
    u64 tr = E->transitions_sum, dr = E->draws_sum, fa = E->fading_sum;
    f64 sm = E->select_ms_sum;
    memset(E, 0, sizeof(*E));
    /* Session totals survive a rebuild (BSCN restore) for the shutdown log. */
    E->frames = frames; E->vis_tris_sum = vt; E->vis_tris_lod0_sum = vt0;
    E->transitions_sum = tr; E->draws_sum = dr; E->select_ms_sum = sm; E->fading_sum = fa;
}

/* Build the tables for every mesh an entity references (plus mesh 0).
 * pre: the mega path's per-mesh levels (may be NULL or partial); meshes it
 * already simplified are reused instead of simplified again. */
static void ecs_lod_setup(EcsLod *E, RHIDevice *dev, const Scene *scene, World *world,
                          const LodMeshLevels *pre, u32 inst_cap) {
    ecs_lod_free(E, dev);
    if (!dev || !scene || !world || scene->mesh_count == 0u || inst_cap == 0u) return;
    const u32 L = ECS_LOD_LEVELS, mc = scene->mesh_count;
    bool *used = (bool *)calloc(mc, sizeof(bool));
    if (!used) return;
    used[0] = true;
    ComponentType qt[] = { COMP_TRANSFORM, COMP_MESH_REF };
    Query *q = world_query(world, qt, 2);
    u32 entities = 0u;
    if (q) {
        for (u32 mi = 0; mi < q->match_count; mi++) {
            Archetype *a = q->matching[mi];
            u32 mcol = UINT32_MAX;
            for (u32 ki = 0; ki < a->key.count; ki++)
                if (a->key.ids[ki] == COMP_MESH_REF) mcol = ki;
            if (mcol == UINT32_MAX) continue;
            for (Chunk *c = a->chunks; c; c = c->next) {
                for (u32 ci = 0; ci < c->count; ci++) {
                    const CMeshRef *em = (const CMeshRef *)((u8 *)c + a->offsets[mcol] + ci * sizeof(CMeshRef));
                    used[em->mesh_index < mc ? em->mesh_index : 0u] = true;
                    entities++;
                }
            }
        }
        query_done(q);
    }
    E->mesh_count = mc;
    E->inst_cap = inst_cap;
    E->mesh_level_count = (u8 *)calloc(mc, 1);
    E->mesh_err    = (f32 *)calloc((usize)mc * L, sizeof(f32));
    E->mesh_tris   = (u32 *)calloc((usize)mc * L, sizeof(u32));
    E->mesh_first  = (u32 *)calloc((usize)mc * L, sizeof(u32));
    E->mesh_sphere = (f32 *)calloc((usize)mc * 4u, sizeof(f32));
    E->mesh_ibo    = (RHIBuffer *)calloc(mc, sizeof(RHIBuffer));
    E->mesh_vbo    = (RHIBuffer *)calloc((usize)mc * L, sizeof(RHIBuffer));
    E->st.level    = (u8 *)calloc(ECS_MAX_ENTITIES, 1);
    E->st.tag      = (u32 *)calloc(ECS_MAX_ENTITIES, sizeof(u32));
    E->st.capacity = ECS_MAX_ENTITIES;
    E->inst_level  = (u8 *)calloc(inst_cap, 1);
    E->bucket_off  = (u32 *)calloc((usize)mc * L + 1u, sizeof(u32));
    E->bucket_order = (u32 *)calloc(inst_cap, sizeof(u32));
    E->fade_s = lod_fade_seconds();
    if (E->fade_s > 0.0f) {
        E->fade = (LodFade *)calloc(ECS_MAX_ENTITIES, sizeof(LodFade));
        if (!E->fade) {
            LOG_WARN("ECS LOD: fade state alloc failed; level switches pop");
            E->fade_s = 0.0f;
        }
    }
    if (!E->mesh_level_count || !E->mesh_err || !E->mesh_tris || !E->mesh_first ||
        !E->mesh_sphere || !E->mesh_ibo || !E->mesh_vbo || !E->st.level || !E->st.tag || !E->inst_level ||
        !E->bucket_off || !E->bucket_order) {
        LOG_WARN("ECS LOD: table alloc failed; ECS instances stay at LOD0");
        free(used);
        ecs_lod_free(E, dev);
        return;
    }
    u64 t0 = time_microseconds();
    u32 with_levels = 0u, generated = 0u, reused = 0u, used_count = 0u;
    for (u32 i = 0; i < mc; i++) {
        const Mesh *m = &scene->meshes[i];
        E->mesh_level_count[i] = 1u;
        E->mesh_tris[(usize)i * L] = m->index_count / 3u;
        Vec3 ext = vec3_sub(m->aabb_max, m->aabb_min);
        E->mesh_sphere[i * 4u + 0u] = 0.5f * (m->aabb_min.e[0] + m->aabb_max.e[0]);
        E->mesh_sphere[i * 4u + 1u] = 0.5f * (m->aabb_min.e[1] + m->aabb_max.e[1]);
        E->mesh_sphere[i * 4u + 2u] = 0.5f * (m->aabb_min.e[2] + m->aabb_max.e[2]);
        E->mesh_sphere[i * 4u + 3u] = vec3_len(ext) * 0.5f;
        if (!used[i]) continue;
        used_count++;
        if (m->vertex_count == 0u || (m->authored_lod_count == 0u && m->index_count / 3u < LOD_GEN_MIN_TRIANGLES) ||
            !rhi_handle_valid(m->vertex_buf) || !rhi_handle_valid(m->index_buf) ||
            !(m->aabb_max.e[0] >= m->aabb_min.e[0]))
            continue;
        LodMeshLevels own;
        memset(&own, 0, sizeof(own));
        const LodMeshLevels *ml = NULL;
        if (pre && pre[i].level_count > 1u) {
            ml = &pre[i];
            reused++;
        } else if (pre && pre[i].level_count == 1u) {
            continue; /* the mega path already tried this mesh: nothing to gain */
        } else {
            mesh_lod_generate(dev, scene, m, i, &own);
            ml = &own;
            generated++;
        }
        if (ml->level_count > 1u) {
            u32 extra = 0u;
            for (u32 l = 1; l < ml->level_count; l++) extra += ml->index_count[l];
            u32 *ix = (u32 *)malloc((usize)extra * sizeof(u32));
            if (ix) {
                u32 off = 0u;
                for (u32 l = 1; l < ml->level_count; l++) {
                    memcpy(ix + off, ml->indices[l], (usize)ml->index_count[l] * sizeof(u32));
                    E->mesh_first[(usize)i * L + l] = off;
                    E->mesh_tris[(usize)i * L + l] = ml->index_count[l] / 3u;
                    E->mesh_err[(usize)i * L + l] = ml->rel_error[l] * ml->scale;
                    if (ml->authored && m->authored_lod[l - 1u] < scene->mesh_count)
                        E->mesh_vbo[(usize)i * L + l] = scene->meshes[m->authored_lod[l - 1u]].vertex_buf;
                    off += ml->index_count[l];
                }
                RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                                     .size = (usize)extra * sizeof(u32),
                                     .initial_data = ix };
                E->mesh_ibo[i] = rhi_buffer_create(dev, &id);
                free(ix);
                if (rhi_handle_valid(E->mesh_ibo[i])) {
                    E->mesh_level_count[i] = (u8)ml->level_count;
                    with_levels++;
                }
            }
            if (!rhi_handle_valid(E->mesh_ibo[i]))
                LOG_WARN("ECS LOD: mesh %u level upload failed; LOD0 only", i);
        }
        lod_mesh_levels_free(&own);
    }
    free(used);
    E->active = with_levels > 0u;
    LOG_INFO("ECS LOD: %s -- %u entities, %u meshes referenced, %u with levels (%u reused from mega, %u simplified here), %.1f ms",
             E->active ? "on" : "on (no referenced mesh simplified; inactive)",
             entities, used_count, with_levels, reused, generated,
             (f64)(time_microseconds() - t0) / 1000.0);
    if (E->active && E->fade_s > 0.0f)
        LOG_INFO("ECS LOD: dithered cross-fade %.0f ms (BREAK_LOD_FADE_MS)", (f64)E->fade_s * 1000.0);
}

/* Camera level of one instance: translation-only CTransform, so the world
 * bounding sphere is the mesh's local sphere moved to pos. The returned level
 * is the one to draw. With the cross-fade on, the committed (hysteresis)
 * level can differ from it while a fade runs: *fade_k < LOD_FADE_STEPS then
 * means "draw the returned (finer) level with dither +k and *fade_coarser
 * with dither -k". */
static inline u8 ecs_lod_pick(EcsLod *E, u32 mesh, Entity e, const f32 pos[3],
                              Vec3 cam, f32 pf, f64 now, u32 *fade_k, u8 *fade_coarser) {
    u32 lc = E->mesh_level_count[mesh];
    u32 lvl = 0u;
    *fade_k = LOD_FADE_STEPS;
    *fade_coarser = 0u;
    if (lc > 1u) {
        const f32 *s = &E->mesh_sphere[mesh * 4u];
        f32 dx = pos[0] + s[0] - cam.e[0], dy = pos[1] + s[1] - cam.e[1], dz = pos[2] + s[2] - cam.e[2];
        f32 dist = sqrtf(dx * dx + dy * dy + dz * dz) - s[3];
        bool changed = false;
        bool faded = E->fade && e.index < E->st.capacity;
        bool fresh = faded && E->st.tag[e.index] != e.generation + 1u;
        lvl = lod_instance_select(&E->st, e.index, e.generation + 1u,
                                  &E->mesh_err[(usize)mesh * ECS_LOD_LEVELS], lc, dist, pf,
                                  mega_lod_pixel_error, &changed);
        if (changed) E->transitions++;
        if (faded) {
            LodFade *f = &E->fade[e.index];
            /* First sighting of this entity (or a reused slot): no fade in. */
            if (fresh) lod_fade_reset(f, lvl);
            else       lod_fade_update(f, lvl, now, E->fade_s);
            u32 fi = lvl, co = lvl;
            u32 k = lod_fade_split(f, now, E->fade_s, &fi, &co);
            if (fi >= lc) fi = lc - 1u;
            if (co >= lc) co = lc - 1u;
            if (fi == co || k >= LOD_FADE_STEPS) {
                lvl = fi;
            } else if (k == 0u) {
                lvl = co;
            } else {
                lvl = fi;
                *fade_k = k;
                *fade_coarser = (u8)co;
                E->fading++;
            }
        }
    }
    const u32 *tris = &E->mesh_tris[(usize)mesh * ECS_LOD_LEVELS];
    E->level_inst[lvl]++;
    E->vis_tris += tris[lvl];
    if (*fade_k < LOD_FADE_STEPS) E->vis_tris += tris[*fade_coarser];
    E->vis_tris_lod0 += tris[0];
    return (u8)lvl;
}

/* ---- Runtime LOD for skinned meshes (R707c) ----
 * Every SkinnedMesh with >= LOD_GEN_MIN_TRIANGLES gets LOD1/LOD2 index lists
 * from lod_skin_cache_generate (multi-pose simplification, measured skinned
 * error; poses sampled from scene.anim_clips on a CPU-only Skeleton). The
 * levels share LOD0's vertices and live in one extra index buffer per mesh;
 * LOD0 keeps SkinnedMesh.index_buf and the original draw call. Each frame,
 * after the skeleton update, the current pose gives a conservative bounding
 * sphere (lod_skin_bounds over per-joint bind spheres) and the shared screen
 * error selection + hysteresis picks the level. The cross-fade uses the R703
 * LodFade with the signed dither in first_instance's high half (direct draws
 * via rhi_cmd_draw_indexed_instanced_base); it is off when the backend drops
 * first_instance or BREAK_LOD_FADE_MS=0. BREAK_LOD=0 never builds this. */
#define SKIN_LOD_LEVELS LOD_GEN_MAX_LEVELS

typedef struct {
    bool       active;              /* at least one mesh has levels */
    u32        mesh_count;          /* scene skinned meshes the tables were built for */
    u32        joint_count;         /* skeleton joints the spheres were built for */
    u8        *level_count;         /* [mesh] 1..SKIN_LOD_LEVELS */
    u8        *level;               /* [mesh] committed level (hysteresis state) */
    f32       *err;                 /* [mesh * L] bind-space error vs LOD0 */
    u32       *tris;                /* [mesh * L] triangles per level */
    u32       *first;               /* [mesh * L] first index in ibo (levels >= 1) */
    u32       *count;               /* [mesh * L] index count per level */
    RHIBuffer *ibo;                 /* [mesh] LOD1.. indices; invalid when 1 level */
    LodSphere *spheres;             /* [mesh * joint_count] bind-pose joint spheres */
    LodFade   *fade;                /* [mesh]; NULL = fade off */
    u8        *draw_fine;           /* [mesh] this frame's level to draw */
    u8        *draw_coarse;         /* [mesh] second level while fading */
    u8        *draw_k;              /* [mesh] finer share 1..15 while fading, else 0 */
    f32        fade_s;
    /* last frame */
    u32   level_meshes[SKIN_LOD_LEVELS];
    u32   vis_tris, vis_tris_lod0, transitions, fading;
    f64   select_ms;
    /* session totals (SKIN_LOD_STATS at shutdown) */
    u64   frames;
    f64   select_ms_sum;
    u64   vis_tris_sum, vis_tris_lod0_sum, transitions_sum, fading_sum;
} SkinLod;

static SkinLod g_skin_lod;

/* Fade only when the backend delivers a direct draw's first_instance to the
 * shader; the skinned pipelines are built with LOD_FADE under the same rule. */
static f32 skin_lod_fade_seconds(const RHICapabilities *caps) {
    return (caps && caps->indirect_first_instance_supported) ? lod_fade_seconds() : 0.0f;
}

static void skin_lod_free(SkinLod *S, RHIDevice *dev) {
    if (!S) return;
    if (S->ibo && dev) {
        for (u32 i = 0; i < S->mesh_count; i++)
            if (rhi_handle_valid(S->ibo[i])) rhi_buffer_destroy(dev, S->ibo[i]);
    }
    free(S->level_count); free(S->level); free(S->err); free(S->tris); free(S->first);
    free(S->count); free(S->ibo); free(S->spheres); free(S->fade);
    free(S->draw_fine); free(S->draw_coarse); free(S->draw_k);
    u64 frames = S->frames, vt = S->vis_tris_sum, vt0 = S->vis_tris_lod0_sum;
    u64 tr = S->transitions_sum, fa = S->fading_sum;
    f64 sm = S->select_ms_sum;
    memset(S, 0, sizeof(*S));
    /* Session totals survive a rebuild (BSCN restore) for the shutdown log. */
    S->frames = frames; S->vis_tris_sum = vt; S->vis_tris_lod0_sum = vt0;
    S->transitions_sum = tr; S->fading_sum = fa; S->select_ms_sum = sm;
}

/* Up to LOD_SKIN_MAX_POSES skin-matrix sets sampled evenly over the clips'
 * time axes on a CPU-only Skeleton (no joint buffers, never uploaded).
 * Returns the pose count; *out is malloc'd (NULL when 0). */
static u32 skin_lod_sample_poses(const Scene *scene, Mat4 **out) {
    *out = NULL;
    u32 jc = scene->joint_count;
    if (jc == 0u || jc > SKELETON_MAX_JOINTS || !scene->joint_parents || !scene->inverse_bind)
        return 0u;
    u32 usable = 0u;
    for (u32 c = 0; c < scene->anim_clip_count; c++)
        if (scene->anim_clips[c].channel_count > 0u) usable++;
    if (usable == 0u) return 0u;
    Skeleton *sk = (Skeleton *)calloc(1, sizeof(Skeleton));
    AnimClip *clip = (AnimClip *)malloc(sizeof(AnimClip));
    Mat4 *poses = (Mat4 *)malloc((usize)LOD_SKIN_MAX_POSES * jc * sizeof(Mat4));
    if (!sk || !clip || !poses) { free(sk); free(clip); free(poses); return 0u; }
    sk->joint_count = jc;
    for (u32 j = 0; j < jc; j++) {
        sk->joint_parents[j] = scene->joint_parents[j];
        sk->inverse_bind[j] = scene->inverse_bind[j];
    }
    u32 per_clip = LOD_SKIN_MAX_POSES / usable;
    if (per_clip == 0u) per_clip = 1u;
    u32 n = 0u;
    for (u32 c = 0; c < scene->anim_clip_count && n < LOD_SKIN_MAX_POSES; c++) {
        const AnimClip *src = &scene->anim_clips[c];
        if (src->channel_count == 0u) continue;
        *clip = *src;
        for (u32 s = 0; s < per_clip && n < LOD_SKIN_MAX_POSES; s++) {
            f32 dur = clip->duration > 0.0f ? clip->duration : 0.0f;
            clip->time = dur * (f32)s / (f32)per_clip;
            skeleton_evaluate(sk, clip, 0.0f);
            memcpy(&poses[(usize)n * jc], sk->current_pose, (usize)jc * sizeof(Mat4));
            n++;
        }
    }
    free(sk);
    free(clip);
    if (n == 0u) { free(poses); return 0u; }
    *out = poses;
    return n;
}

static void skin_lod_setup(SkinLod *S, RHIDevice *dev, const Scene *scene, f32 fade_s) {
    skin_lod_free(S, dev);
    if (!dev || !scene || scene->skinned_mesh_count == 0u) return;
    u32 jc = scene->joint_count;
    if (jc == 0u || jc > LOD_SKIN_MAX_JOINTS) return;
    const u32 L = SKIN_LOD_LEVELS, mc = scene->skinned_mesh_count;
    S->mesh_count = mc;
    S->joint_count = jc;
    S->level_count = (u8 *)calloc(mc, 1);
    S->level   = (u8 *)calloc(mc, 1);
    S->err     = (f32 *)calloc((usize)mc * L, sizeof(f32));
    S->tris    = (u32 *)calloc((usize)mc * L, sizeof(u32));
    S->first   = (u32 *)calloc((usize)mc * L, sizeof(u32));
    S->count   = (u32 *)calloc((usize)mc * L, sizeof(u32));
    S->ibo     = (RHIBuffer *)calloc(mc, sizeof(RHIBuffer));
    S->spheres = (LodSphere *)calloc((usize)mc * jc, sizeof(LodSphere));
    S->draw_fine   = (u8 *)calloc(mc, 1);
    S->draw_coarse = (u8 *)calloc(mc, 1);
    S->draw_k      = (u8 *)calloc(mc, 1);
    S->fade_s = fade_s;
    if (fade_s > 0.0f) {
        S->fade = (LodFade *)calloc(mc, sizeof(LodFade));
        if (!S->fade) {
            LOG_WARN("Skin LOD: fade state alloc failed; level switches pop");
            S->fade_s = 0.0f;
        }
    }
    if (!S->level_count || !S->level || !S->err || !S->tris || !S->first || !S->count ||
        !S->ibo || !S->spheres || !S->draw_fine || !S->draw_coarse || !S->draw_k) {
        LOG_WARN("Skin LOD: table alloc failed; skinned meshes stay at LOD0");
        skin_lod_free(S, dev);
        return;
    }
    u64 t0 = time_microseconds();
    Mat4 *poses = NULL;
    u32 pose_count = skin_lod_sample_poses(scene, &poses);
    u32 with_levels = 0u, eligible = 0u;
    u64 tris_sum[SKIN_LOD_LEVELS] = {0};
    for (u32 i = 0; i < mc; i++) {
        const SkinnedMesh *sm = &scene->skinned_meshes[i];
        S->level_count[i] = 1u;
        S->tris[(usize)i * L] = sm->index_count / 3u;
        S->count[(usize)i * L] = sm->index_count;
        tris_sum[0] += sm->index_count / 3u;
        for (u32 j = 0; j < jc; j++) S->spheres[(usize)i * jc + j].r = -1.0f;
        if (sm->index_count / 3u < LOD_GEN_MIN_TRIANGLES || sm->vertex_count == 0u ||
            !rhi_handle_valid(sm->vertex_buf) || !rhi_handle_valid(sm->index_buf))
            continue;
        eligible++;
        u64 m0 = time_microseconds();
        usize vb = (usize)sm->vertex_count * LOD_SKIN_VERTEX_STRIDE;
        usize ib = (usize)sm->index_count * sizeof(u32);
        f32 *v = (f32 *)malloc(vb);
        u32 *ix = (u32 *)malloc(ib);
        if (!v || !ix || !rhi_buffer_read(dev, sm->vertex_buf, v, 0, vb) ||
            !rhi_buffer_read(dev, sm->index_buf, ix, 0, ib)) {
            LOG_WARN("Skin LOD: failed to read skinned mesh %u; LOD0 only", i);
            free(v); free(ix);
            continue;
        }
        lod_skin_joint_spheres(v, sm->vertex_count, jc, &S->spheres[(usize)i * jc]);
        LodMeshLevels ml;
        memset(&ml, 0, sizeof(ml));
        lod_skin_cache_generate(&g_lod_cache, v, sm->vertex_count, ix, sm->index_count,
                                poses, pose_count, jc, L, &ml);
        free(v); free(ix);
        if (ml.level_count > 1u) {
            u32 extra = 0u;
            for (u32 l = 1; l < ml.level_count; l++) extra += ml.index_count[l];
            u32 *lx = (u32 *)malloc((usize)extra * sizeof(u32));
            if (lx) {
                u32 off = 0u;
                for (u32 l = 1; l < ml.level_count; l++) {
                    memcpy(lx + off, ml.indices[l], (usize)ml.index_count[l] * sizeof(u32));
                    S->first[(usize)i * L + l] = off;
                    S->count[(usize)i * L + l] = ml.index_count[l];
                    S->tris[(usize)i * L + l] = ml.index_count[l] / 3u;
                    S->err[(usize)i * L + l] = ml.rel_error[l] * ml.scale;
                    off += ml.index_count[l];
                }
                RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                                     .size = (usize)extra * sizeof(u32),
                                     .initial_data = lx };
                S->ibo[i] = rhi_buffer_create(dev, &id);
                free(lx);
                if (rhi_handle_valid(S->ibo[i])) {
                    S->level_count[i] = (u8)ml.level_count;
                    with_levels++;
                    for (u32 l = 1; l < ml.level_count; l++) tris_sum[l] += ml.index_count[l] / 3u;
                }
            }
            if (!rhi_handle_valid(S->ibo[i]))
                LOG_WARN("Skin LOD: skinned mesh %u level upload failed; LOD0 only", i);
        }
        LOG_INFO("Skin LOD: mesh %u levels=%u tris %u/%u/%u rel_err %.6f/%.6f scale %.3f poses=%u %.1f ms",
                 i, S->level_count[i], ml.index_count[0] / 3u, ml.index_count[1] / 3u,
                 ml.index_count[2] / 3u, ml.rel_error[1], ml.rel_error[2], ml.scale, pose_count,
                 (f64)(time_microseconds() - m0) / 1000.0);
        lod_mesh_levels_free(&ml);
    }
    free(poses);
    S->active = with_levels > 0u;
    LOG_INFO("Skin LOD: %s -- %u skinned meshes, %u eligible, %u with levels, %u joints, %u sampled poses, "
             "tris L0=%llu L1=%llu L2=%llu, %.1f ms",
             S->active ? "on" : "on (no skinned mesh simplified; inactive)", mc, eligible,
             with_levels, jc, pose_count, (unsigned long long)tris_sum[0],
             (unsigned long long)tris_sum[1], (unsigned long long)tris_sum[2],
             (f64)(time_microseconds() - t0) / 1000.0);
    if (S->active && S->fade_s > 0.0f)
        LOG_INFO("Skin LOD: dithered cross-fade %.0f ms (BREAK_LOD_FADE_MS)", (f64)S->fade_s * 1000.0);
    if (!S->active) skin_lod_free(S, dev);
}

/* Per-frame level selection under the current pose (the matrices uploaded to
 * the joint buffer this frame). skin_mats has joint_count entries. */
static void skin_lod_select(SkinLod *S, const Scene *scene, const Mat4 *skin_mats,
                            u32 joint_count, Vec3 cam, f32 fov, f32 screen_h) {
    if (!S->active || S->mesh_count != scene->skinned_mesh_count) return;
    u64 t0 = time_microseconds();
    f64 now = (f64)t0 / 1e6;
    f32 pf = lod_screen_proj_factor(fov, screen_h);
    const u32 L = SKIN_LOD_LEVELS;
    bool pose_ok = joint_count == S->joint_count && skin_mats;
    memset(S->level_meshes, 0, sizeof(S->level_meshes));
    S->vis_tris = 0u;
    S->vis_tris_lod0 = 0u;
    S->transitions = 0u;
    S->fading = 0u;
    for (u32 i = 0; i < S->mesh_count; i++) {
        u32 lc = S->level_count[i];
        u32 cur = S->level[i];
        u32 lvl = 0u;
        const u32 *tris = &S->tris[(usize)i * L];
        if (lc > 1u && pose_ok) {
            const LodSphere *js = &S->spheres[(usize)i * S->joint_count];
            LodSphere b = lod_skin_bounds(js, S->joint_count, skin_mats);
            if (b.r >= 0.0f) {
                f32 dx = b.c[0] - cam.e[0], dy = b.c[1] - cam.e[1], dz = b.c[2] - cam.e[2];
                f32 dist = sqrtf(dx * dx + dy * dy + dz * dz) - b.r;
                lvl = lod_select_by_screen_error(&S->err[(usize)i * L], lc, dist, pf,
                                                 mega_lod_pixel_error, cur);
            } else {
                lvl = cur;
            }
        }
        if (lvl != cur) S->transitions++;
        S->level[i] = (u8)lvl;
        S->level_meshes[lvl]++;
        S->vis_tris_lod0 += tris[0];
        u32 dfi = lvl, dco = lvl, dk = 0u;
        if (S->fade) {
            lod_fade_update(&S->fade[i], lvl, now, S->fade_s);
            u32 fi = lvl, co = lvl;
            u32 k = lod_fade_split(&S->fade[i], now, S->fade_s, &fi, &co);
            if (fi >= lc) fi = lc - 1u;
            if (co >= lc) co = lc - 1u;
            if (fi != co && k > 0u && k < LOD_FADE_STEPS) {
                dfi = fi; dco = co; dk = k;
            } else {
                dfi = dco = (fi == co || k >= LOD_FADE_STEPS) ? fi : co;
            }
        }
        S->draw_fine[i] = (u8)dfi;
        S->draw_coarse[i] = (u8)dco;
        S->draw_k[i] = (u8)dk;
        if (dk) {
            S->fading++;
            S->vis_tris += tris[dfi] + tris[dco];
        } else {
            S->vis_tris += tris[dfi];
        }
    }
    S->select_ms = (f64)(time_microseconds() - t0) / 1000.0;
    S->frames++;
    S->select_ms_sum += S->select_ms;
    S->vis_tris_sum += S->vis_tris;
    S->vis_tris_lod0_sum += S->vis_tris_lod0;
    S->transitions_sum += S->transitions;
    S->fading_sum += S->fading;
}

/* One level of skinned mesh si with first_instance fi (0 = no dither). */
static u32 skin_lod_draw_level(RHICmdBuffer *cmd, const SkinLod *S, u32 si,
                               const SkinnedMesh *sm, u32 level, u32 fi) {
    const u32 L = SKIN_LOD_LEVELS;
    if (level == 0u) {
        rhi_cmd_bind_index_buffer(cmd, sm->index_buf, 0, true);
        if (fi) rhi_cmd_draw_indexed_instanced_base(cmd, sm->index_count, 1u, 0u, 0, fi);
        else    rhi_cmd_draw_indexed(cmd, sm->index_count, 1);
        return sm->index_count / 3u;
    }
    u32 n = S->count[(usize)si * L + level];
    rhi_cmd_bind_index_buffer(cmd, S->ibo[si], 0, true);
    if (fi) rhi_cmd_draw_indexed_instanced_base(cmd, n, 1u, S->first[(usize)si * L + level], 0, fi);
    else    rhi_cmd_draw_indexed_base(cmd, n, 1u, S->first[(usize)si * L + level], 0);
    return n / 3u;
}

/* Draw skinned mesh si (vertex buffer already bound, index_count > 0) at its
 * selected level(s). Without skin LOD (or at LOD0, not fading) this is the
 * original bind + rhi_cmd_draw_indexed. Returns the triangles drawn. */
static u32 skin_lod_draw(RHICmdBuffer *cmd, const SkinLod *S, u32 scene_mesh_count,
                         u32 si, const SkinnedMesh *sm) {
    if (!S->active || S->mesh_count != scene_mesh_count || si >= S->mesh_count ||
        S->level_count[si] <= 1u) {
        rhi_cmd_bind_index_buffer(cmd, sm->index_buf, 0, true);
        rhi_cmd_draw_indexed(cmd, sm->index_count, 1);
        return sm->index_count / 3u;
    }
    u32 k = S->draw_k[si];
    if (k) {
        u32 t = skin_lod_draw_level(cmd, S, si, sm, S->draw_fine[si],
                    lod_fade_pack_first_instance(0u, (i32)lod_fade_dither_value(k, true)));
        t += skin_lod_draw_level(cmd, S, si, sm, S->draw_coarse[si],
                    lod_fade_pack_first_instance(0u, (i32)lod_fade_dither_value(k, false)));
        return t;
    }
    return skin_lod_draw_level(cmd, S, si, sm, S->draw_fine[si], 0u);
}

static u32 draw_bench_mega = 0u;
static u32 draw_bench_legacy_est = 0u;
/* R433: per-frame counters above are reset every frame (draw_bench_reset);
 * the CSV summary / trace meta need true session totals accumulated separately. */
static u64 draw_bench_mega_total = 0u;
static u64 draw_bench_legacy_total = 0u;
static bool draw_bench_enabled = false;
static bool bench_frame_unified = false;
static bool bench_frame_legacy = false;
static f64 draw_bench_gpu_uni_sum = 0.0;
static f64 draw_bench_gpu_leg_sum = 0.0;
static u32 draw_bench_gpu_uni_frames = 0u;
static u32 draw_bench_gpu_leg_frames = 0u;

#define DRAW_BENCH_HIST 120u
typedef struct {
    u32 frame_id;
    u32 mega;
    u32 legacy_est;
    f64 gpu_ms;
    u8  unified;
    u8  legacy;
} DrawBenchSample;

static DrawBenchSample draw_bench_hist[DRAW_BENCH_HIST];
static u32 draw_bench_hist_count = 0u;
static u32 draw_bench_hist_wr = 0u;
static char draw_bench_csv_path[256] = "draw_bench.csv";

static void draw_bench_reset(void) {
    draw_bench_mega = 0u;
    draw_bench_legacy_est = 0u;
    bench_frame_unified = false;
    bench_frame_legacy = false;
}

static void draw_bench_mark_unified(void) {
    if (draw_bench_enabled) bench_frame_unified = true;
}

static void draw_bench_mark_legacy(void) {
    if (draw_bench_enabled) bench_frame_legacy = true;
}

static void draw_bench_add(u32 mega_calls, u32 legacy_est) {
    if (!draw_bench_enabled || mega_calls == 0u) return;
    draw_bench_mega += mega_calls;
    draw_bench_legacy_est += legacy_est;
    draw_bench_mega_total += mega_calls;   /* R433 */
    draw_bench_legacy_total += legacy_est; /* R433 */
}

static void draw_bench_sample_gpu(f64 mega_gpu_ms) {
    if (!draw_bench_enabled) return;
    if (bench_frame_unified) {
        draw_bench_gpu_uni_sum += mega_gpu_ms;
        draw_bench_gpu_uni_frames++;
    }
    if (bench_frame_legacy) {
        draw_bench_gpu_leg_sum += mega_gpu_ms;
        draw_bench_gpu_leg_frames++;
    }
}

static void draw_bench_record_frame(u32 frame_id, f64 gpu_ms) {
    if (!draw_bench_enabled) return;
    if (!bench_frame_unified && !bench_frame_legacy) return;
    DrawBenchSample *s = &draw_bench_hist[draw_bench_hist_wr % DRAW_BENCH_HIST];
    s->frame_id = frame_id;
    s->mega = draw_bench_mega;
    s->legacy_est = draw_bench_legacy_est;
    s->gpu_ms = gpu_ms;
    s->unified = bench_frame_unified ? 1u : 0u;
    s->legacy = bench_frame_legacy ? 1u : 0u;
    draw_bench_hist_wr++;
    if (draw_bench_hist_count < DRAW_BENCH_HIST) draw_bench_hist_count++;
}

static bool draw_bench_export_csv(const char *path) {
    if (!path || !draw_bench_enabled) return false;
    FILE *f = fopen(path, "w");
    if (!f) return false;

    fprintf(f, "frame,mega_draws,legacy_est,gpu_ms,unified,legacy\n");
    u32 n = draw_bench_hist_count;
    u32 start = (draw_bench_hist_wr >= n) ? (draw_bench_hist_wr - n) : 0u;
    for (u32 i = 0u; i < n; i++) {
        DrawBenchSample *s = &draw_bench_hist[(start + i) % DRAW_BENCH_HIST];
        fprintf(f, "%u,%u,%u,%.3f,%u,%u\n",
                s->frame_id, s->mega, s->legacy_est, s->gpu_ms, s->unified, s->legacy);
    }

    f64 avg_u = draw_bench_gpu_uni_frames > 0u ?
        draw_bench_gpu_uni_sum / (f64)draw_bench_gpu_uni_frames : 0.0;
    f64 avg_l = draw_bench_gpu_leg_frames > 0u ?
        draw_bench_gpu_leg_sum / (f64)draw_bench_gpu_leg_frames : 0.0;
    /* R433: summary uses session totals, not the last frame's per-frame values. */
    f32 ratio = draw_bench_mega_total > 0u ?
        (f32)draw_bench_legacy_total / (f32)draw_bench_mega_total : 0.0f;
    fprintf(f, "# summary mega=%llu legacy=%llu ratio=%.1f gpu_u=%.3f(%u) gpu_l=%.3f(%u)\n",
            (unsigned long long)draw_bench_mega_total,
            (unsigned long long)draw_bench_legacy_total, ratio,
            avg_u, draw_bench_gpu_uni_frames, avg_l, draw_bench_gpu_leg_frames);
    fclose(f);
    return true;
}

static void draw_bench_export_all(void) {
    if (!draw_bench_enabled) return;
    { const char *e = getenv("BREAK_DRAW_BENCH_EXPORT");
      if (e && e[0]) {
          strncpy(draw_bench_csv_path, e, sizeof(draw_bench_csv_path) - 1u);
          draw_bench_csv_path[sizeof(draw_bench_csv_path) - 1u] = '\0';
      } }
    if (draw_bench_export_csv(draw_bench_csv_path))
        LOG_INFO("DrawBench CSV: %s", draw_bench_csv_path);
}

static void mega_upload_unified_cull(GPUCullSystem *gc,
                                     const DrawIndexedIndirectCmd *cmds,
                                     const u32 *cmd_node_index,
                                     const NodeSphere *node_spheres,
                                     u32 mesh_cmd_count,
                                     GPUCullDrawCmd *udc_buf,
                                     GPUCullObject *uobj_buf) {
    if (!gc->unified_ready || !cmds || !cmd_node_index || !node_spheres || mesh_cmd_count == 0) return;
    if (!udc_buf || !uobj_buf) return;
    if (mesh_cmd_count > MEGA_MAX_CMDS) mesh_cmd_count = MEGA_MAX_CMDS;

    GPUCullDrawCmd *udc = udc_buf;
    GPUCullObject  *uobj = uobj_buf;

    for (u32 ci = 0; ci < mesh_cmd_count; ci++) {
        u32 ni = cmd_node_index[ci];
        udc[ci].index_count    = cmds[ci].index_count;
        udc[ci].instance_count = cmds[ci].instance_count;
        udc[ci].first_index    = cmds[ci].first_index;
        udc[ci].vertex_offset  = cmds[ci].vertex_offset;
        udc[ci].first_instance = cmds[ci].first_instance;
        /* R155: Guard against ni >= 16384 — node_spheres is [16384]. */
        if (ni < 16384) {
            uobj[ci].position[0] = node_spheres[ni].cx;
            uobj[ci].position[1] = node_spheres[ni].cy;
            uobj[ci].position[2] = node_spheres[ni].cz;
            uobj[ci].position[3] = node_spheres[ni].r;
        } else {
            uobj[ci].position[0] = 0;
            uobj[ci].position[1] = 0;
            uobj[ci].position[2] = 0;
            uobj[ci].position[3] = -1.0f; /* invalid radius → culled */
        }
    }

    gpucull_upload_draw_cmds(gc, udc, mesh_cmd_count);
    gpucull_upload_objects_unified(gc, uobj, mesh_cmd_count);
    unified_cull_enabled = true;
    LOG_INFO("UnifiedCull: uploaded %u draw cmds for mega-buffer", mesh_cmd_count);
}

static void export_profiler_chrome_trace(RHIGPUTimer *gpu_shadow, RHIGPUTimer *gpu_forward,
                                         RHIGPUTimer *gpu_scene, RHIGPUTimer *gpu_postfx,
                                         const char *path) {
    const ProfilerFrame *pf = profiler_last_frame();
    if (!pf || !path) return;
    ProfilerGpuRegion gpu[4];
    gpu[0] = (ProfilerGpuRegion){ "gpu_shadow", rhi_gpu_timer_elapsed_ms(gpu_shadow) };
    gpu[1] = (ProfilerGpuRegion){ "gpu_forward", rhi_gpu_timer_elapsed_ms(gpu_forward) };
    gpu[2] = (ProfilerGpuRegion){ "gpu_scene", rhi_gpu_timer_elapsed_ms(gpu_scene) };
    gpu[3] = (ProfilerGpuRegion){ "gpu_postfx", rhi_gpu_timer_elapsed_ms(gpu_postfx) };

    ProfilerMetaInstant meta[4];
    u32 meta_count = 0u;
    char meta_mega[32], meta_legacy[32], meta_gpu_u[32], meta_gpu_l[32];
    if (draw_bench_enabled) {
        f64 avg_u = draw_bench_gpu_uni_frames > 0u ?
            draw_bench_gpu_uni_sum / (f64)draw_bench_gpu_uni_frames : 0.0;
        f64 avg_l = draw_bench_gpu_leg_frames > 0u ?
            draw_bench_gpu_leg_sum / (f64)draw_bench_gpu_leg_frames : 0.0;
        /* R433: trace meta uses session totals, not per-frame values. */
        snprintf(meta_mega, sizeof(meta_mega), "%llu", (unsigned long long)draw_bench_mega_total);
        snprintf(meta_legacy, sizeof(meta_legacy), "%llu", (unsigned long long)draw_bench_legacy_total);
        snprintf(meta_gpu_u, sizeof(meta_gpu_u), "%.2f", avg_u);
        snprintf(meta_gpu_l, sizeof(meta_gpu_l), "%.2f", avg_l);
        meta[meta_count++] = (ProfilerMetaInstant){ "draw_bench_mega", meta_mega };
        meta[meta_count++] = (ProfilerMetaInstant){ "draw_bench_legacy", meta_legacy };
        meta[meta_count++] = (ProfilerMetaInstant){ "draw_bench_gpu_u_ms", meta_gpu_u };
        meta[meta_count++] = (ProfilerMetaInstant){ "draw_bench_gpu_l_ms", meta_gpu_l };
    }

    /* PROFILER_TRACE_FRAMES=1: dump the full 120-frame ring (per-frame
     * "frame" events) for frame-time distribution analysis instead of the
     * default last-frame-only export. */
    if (getenv("PROFILER_TRACE_FRAMES")) {
        if (profiler_export_chrome_trace_ring(path, gpu, 4, meta, meta_count))
            LOG_INFO("Profiler Chrome trace (frame ring): %s", path);
    } else if (profiler_export_chrome_trace(path, pf, gpu, 4, meta, meta_count))
        LOG_INFO("Profiler Chrome trace: %s", path);
    draw_bench_export_all();
}

/* ================= R445: showcase scene =================
 * Multi-material display array (baked into the mega buffer, exercising the
 * R441 material texture-array path) + physics playground (ball-joint chain,
 * CCD wall, velocity-driven elevator platform). Appended to the glTF scene
 * after asset_load_gltf and BEFORE the one-shot mega bake. */

/* R445: 32B vertex layout — identical to asset Vertex / bake MegaVert
 * (pos3 + nrm3 + uv2), so meshes can feed both the mega bake and the
 * instanced ECS draw unchanged. */
typedef struct { f32 pos[3]; f32 nrm[3]; f32 uv[2]; } DemoVert;

/* R445: upload a DemoVert mesh; fills GPU buffers + counts + local AABB. */
static Mesh demo_mesh_upload(RHIDevice *dev, const DemoVert *verts, u32 vcount,
                             const u32 *indices, u32 icount) {
    Mesh m;
    memset(&m, 0, sizeof(m));
    RHIBufferDesc vd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                         .size = (usize)vcount * sizeof(DemoVert),
                         .initial_data = verts };
    m.vertex_buf = rhi_buffer_create(dev, &vd);
    RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                         .size = (usize)icount * sizeof(u32),
                         .initial_data = indices };
    m.index_buf = rhi_buffer_create(dev, &id);
    m.index_count = icount;
    m.vertex_count = vcount;
    m.aabb_min = vec3(1e30f, 1e30f, 1e30f);
    m.aabb_max = vec3(-1e30f, -1e30f, -1e30f);
    for (u32 i = 0; i < vcount; i++) {
        for (u32 c = 0; c < 3; c++) {
            if (verts[i].pos[c] < m.aabb_min.e[c]) m.aabb_min.e[c] = verts[i].pos[c];
            if (verts[i].pos[c] > m.aabb_max.e[c]) m.aabb_max.e[c] = verts[i].pos[c];
        }
    }
    return m;
}

/* R445: axis-aligned box from half extents — 24 verts / 36 indices, same
 * corner/winding scheme as the skinned demo box above. */
static void demo_box_geometry(f32 hx, f32 hy, f32 hz, DemoVert out_v[24], u32 out_i[36]) {
    static const f32 norm[6][3] = {{0,0,-1},{0,0,1},{-1,0,0},{1,0,0},{0,1,0},{0,-1,0}};
    static const u8 corner[6][4] = {
        {0,1,2,3}, {5,4,7,6}, {4,0,3,7}, {1,5,6,2}, {3,2,6,7}, {4,5,1,0},
    };
    static const f32 uv[4][2] = {{0,0},{1,0},{1,1},{0,1}};
    const f32 pos[8][3] = {
        {-hx,-hy,-hz}, {hx,-hy,-hz}, {hx,hy,-hz}, {-hx,hy,-hz},
        {-hx,-hy, hz}, {hx,-hy, hz}, {hx,hy, hz}, {-hx,hy, hz},
    };
    for (u32 f = 0; f < 6; f++) {
        for (u32 j = 0; j < 4; j++) {
            DemoVert *dv = &out_v[f * 4 + j];
            memcpy(dv->pos, pos[corner[f][j]], 12);
            memcpy(dv->nrm, norm[f], 12);
            memcpy(dv->uv, uv[j], 8);
        }
        u32 b = f * 4;
        out_i[f * 6 + 0] = b + 0; out_i[f * 6 + 1] = b + 1; out_i[f * 6 + 2] = b + 2;
        out_i[f * 6 + 3] = b + 0; out_i[f * 6 + 4] = b + 2; out_i[f * 6 + 5] = b + 3;
    }
}

/* R445: UV sphere, 16x12 segments -> 221 verts / 1152 indices. out_v must hold
 * (rings+1)*(sectors+1) verts, out_i rings*sectors*6 indices; returns index count. */
static u32 demo_sphere_geometry(f32 r, u32 sectors, u32 rings,
                                DemoVert *out_v, u32 *out_i) {
    u32 vi = 0;
    for (u32 ri = 0; ri <= rings; ri++) {
        f32 v = (f32)ri / (f32)rings;
        f32 phi = v * 3.14159265f; /* 0..pi, pole to pole */
        f32 sp = sinf(phi), cp = cosf(phi);
        for (u32 si = 0; si <= sectors; si++) {
            f32 u = (f32)si / (f32)sectors;
            f32 theta = u * 6.2831853f;
            f32 nx = sp * cosf(theta), ny = cp, nz = sp * sinf(theta);
            DemoVert *dv = &out_v[vi++];
            dv->pos[0] = nx * r; dv->pos[1] = ny * r; dv->pos[2] = nz * r;
            dv->nrm[0] = nx;     dv->nrm[1] = ny;     dv->nrm[2] = nz;
            dv->uv[0] = u; dv->uv[1] = v;
        }
    }
    u32 ii = 0;
    for (u32 ri = 0; ri < rings; ri++) {
        for (u32 si = 0; si < sectors; si++) {
            u32 a = ri * (sectors + 1u) + si;
            u32 b = a + sectors + 1u;
            out_i[ii++] = a;     out_i[ii++] = b;     out_i[ii++] = a + 1u;
            out_i[ii++] = a + 1u; out_i[ii++] = b;    out_i[ii++] = b + 1u;
        }
    }
    return ii;
}

/* R445: procedural 64^2 RGBA8 albedo patterns (MatArray resamples them to the
 * array extent). kind: 0 = 8px checker, 1 = 8px vertical stripes,
 * 2 = vertical gradient ca->cb, 3 = solid ca. */
#define DEMO_TEX_SIZE 64u
static RHITexture demo_tex_pattern(RHIDevice *dev, u32 kind, const u8 ca[4], const u8 cb[4]) {
    u8 *px = (u8 *)malloc((usize)DEMO_TEX_SIZE * DEMO_TEX_SIZE * 4u);
    if (!px) return RHI_HANDLE_NULL;
    for (u32 y = 0; y < DEMO_TEX_SIZE; y++) {
        for (u32 x = 0; x < DEMO_TEX_SIZE; x++) {
            u8 *p = &px[((usize)y * DEMO_TEX_SIZE + x) * 4u];
            switch (kind) {
            case 0: memcpy(p, (((x / 8u) ^ (y / 8u)) & 1u) ? ca : cb, 4); break;
            case 1: memcpy(p, ((x / 8u) & 1u) ? ca : cb, 4); break;
            case 2: {
                f32 t = (f32)y / (f32)(DEMO_TEX_SIZE - 1u);
                for (u32 c = 0; c < 4; c++)
                    p[c] = (u8)((f32)ca[c] + ((f32)cb[c] - (f32)ca[c]) * t + 0.5f);
                break;
            }
            default: memcpy(p, ca, 4); break;
            }
        }
    }
    RHITextureDesc td = { .width = DEMO_TEX_SIZE, .height = DEMO_TEX_SIZE,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = px };
    RHITexture tex = rhi_texture_create(dev, &td);
    free(px);
    return tex;
}

/* R445: 1x1 metallic-roughness texture in glTF packing (G=roughness, B=metallic;
 * matches the {255,128,0,255} fallback_mr convention). */
static RHITexture demo_tex_mr(RHIDevice *dev, f32 metallic, f32 roughness) {
    u8 px[4] = { 0,
                 (u8)(roughness * 255.0f + 0.5f),
                 (u8)(metallic * 255.0f + 0.5f),
                 255 };
    RHITextureDesc td = { .width = 1, .height = 1,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = px };
    return rhi_texture_create(dev, &td);
}

/* R445: scene append helpers (arrays are calloc'd by the glTF loader;
 * asset_scene_free releases whatever is attached at shutdown). Returns the new
 * index, UINT32_MAX on OOM. Every material gets its OWN texture handles —
 * asset_scene_free frees per-material textures unconditionally, so two
 * materials sharing one handle would double-free. */
static u32 demo_scene_push_material(Scene *s, RHITexture albedo, RHITexture mr) {
    Material *nm = (Material *)realloc(s->materials,
                                       (usize)(s->material_count + 1u) * sizeof(Material));
    if (!nm) { LOG_WARN("R445: material append OOM"); return UINT32_MAX; }
    s->materials = nm;
    Material *m = &nm[s->material_count];
    memset(m, 0, sizeof(*m));
    m->albedo = albedo;
    m->metallic_roughness = mr;
    m->base_color[0] = m->base_color[1] = m->base_color[2] = m->base_color[3] = 1.0f;
    m->metallic_factor = 1.0f;
    m->roughness_factor = 1.0f;
    m->occlusion_strength = 1.0f; /* R581 */
    return s->material_count++;
}

static u32 demo_scene_push_mesh(Scene *s, Mesh m) {
    Mesh *nm = (Mesh *)realloc(s->meshes, (usize)(s->mesh_count + 1u) * sizeof(Mesh));
    if (!nm) { LOG_WARN("R445: mesh append OOM"); return UINT32_MAX; }
    s->meshes = nm;
    nm[s->mesh_count] = m;
    return s->mesh_count++;
}

static bool demo_scene_push_node(Scene *s, u32 mesh_idx, u32 mat_idx,
                                 f32 x, f32 y, f32 z) {
    SceneNode *nn = (SceneNode *)realloc(s->nodes,
                                         (usize)(s->node_count + 1u) * sizeof(SceneNode));
    if (!nn) { LOG_WARN("R445: node append OOM"); return false; }
    s->nodes = nn;
    SceneNode *nd = &nn[s->node_count];
    memset(nd, 0, sizeof(*nd));
    nd->local_transform = mat4_translation(x, y, z);
    nd->world_transform = nd->local_transform; /* root node; bake pre-transforms */
    nd->parent_index = UINT32_MAX;
    nd->mesh_index = mesh_idx;
    nd->material_idx = mat_idx;
    nd->has_mesh = true;
    s->node_count++;
    return true;
}

/* R445: one ECS-rendered dynamic body (CTransform + CRigidBody + CMeshRef);
 * the physics->transform sync system animates it every frame. */
static void demo_showcase_entity(World *world, u32 mesh_index, PhysicsBodyHandle physics_id,
                                 f32 x, f32 y, f32 z) {
    Entity e = world_create_entity(world);
    CTransform *t = world_add_component(world, e, COMP_TRANSFORM);
    if (t) { t->pos[0] = x; t->pos[1] = y; t->pos[2] = z; }
    CRigidBody *rb = world_add_component(world, e, COMP_RIGID_BODY);
    if (rb) rb->physics_id = physics_id;
    CMeshRef *mr = world_add_component(world, e, COMP_MESH_REF);
    if (mr) mr->mesh_index = mesh_index;
}

/* Runtime LOD stress scene (BREAK_STRESS_LOD=N): N static nodes sharing one
 * procedural ~25k-triangle "rock" (a UV sphere displaced by deterministic
 * multi-octave sinusoids of the surface direction, so it has real surface
 * detail and simplification carries real geometric error), laid out on a
 * grid in front of the default camera. Appended before the mega bake, so
 * every node goes through the mega path; the one shared mesh_index means
 * LOD generation runs once. */
static f32 demo_rock_disp(f32 x, f32 y, f32 z) {
    f32 d = 0.050f * sinf(3.1f * x + 1.3f) * sinf(2.7f * y + 0.7f) * sinf(3.3f * z + 2.1f)
          + 0.030f * sinf(7.0f * x + 5.0f * y + 0.4f) * sinf(6.0f * z - 4.0f * y + 1.1f)
          + 0.018f * sinf(13.0f * x - 11.0f * z + 0.9f) * sinf(12.0f * y + 7.0f * x + 2.3f)
          + 0.010f * sinf(29.0f * x + 23.0f * y - 19.0f * z + 0.2f)
          + 0.006f * sinf(41.0f * z - 37.0f * x + 31.0f * y + 1.7f);
    return 1.0f + d;
}

/* BREAK_MODEL_VIEW: world-space bounds of the loaded model -- static nodes
 * through their mesh AABB and world transform, skinned meshes from their
 * vertices skinned by the first sampled animation pose (bind positions when
 * the rig has no animation), read back once. Returns false when empty. */
static bool demo_model_bounds(RHIDevice *dev, Scene *scene, Vec3 *out_min, Vec3 *out_max) {
    Vec3 mn = vec3(1e30f, 1e30f, 1e30f), mx = vec3(-1e30f, -1e30f, -1e30f);
    bool any = false;
    scene_compute_world_transforms(scene);
    for (u32 ni = 0; ni < scene->node_count; ni++) {
        const SceneNode *nd = &scene->nodes[ni];
        if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene->mesh_count) continue;
        const Mesh *m = &scene->meshes[nd->mesh_index];
        if (!(m->aabb_max.e[0] >= m->aabb_min.e[0])) continue;
        const Mat4 *wt = &nd->world_transform;
        for (int ci = 0; ci < 8; ci++) {
            f32 l[3] = { (ci & 1) ? m->aabb_max.e[0] : m->aabb_min.e[0],
                         (ci & 2) ? m->aabb_max.e[1] : m->aabb_min.e[1],
                         (ci & 4) ? m->aabb_max.e[2] : m->aabb_min.e[2] };
            for (int c = 0; c < 3; c++) {
                f32 w = wt->e[0][c] * l[0] + wt->e[1][c] * l[1] + wt->e[2][c] * l[2] + wt->e[3][c];
                if (w < mn.e[c]) mn.e[c] = w;
                if (w > mx.e[c]) mx.e[c] = w;
            }
        }
        any = true;
    }
    Mat4 *poses = NULL;
    u32 pose_count = skin_lod_sample_poses(scene, &poses);
    const u32 jc = scene->joint_count;
    for (u32 si = 0; si < scene->skinned_mesh_count; si++) {
        const SkinnedMesh *sm = &scene->skinned_meshes[si];
        if (sm->vertex_count == 0u || !rhi_handle_valid(sm->vertex_buf)) continue;
        usize vb = (usize)sm->vertex_count * LOD_SKIN_VERTEX_STRIDE;
        f32 *v = (f32 *)malloc(vb);
        if (v && rhi_buffer_read(dev, sm->vertex_buf, v, 0, vb)) {
            for (u32 vi = 0; vi < sm->vertex_count; vi++) {
                const f32 *src = &v[(usize)vi * (LOD_SKIN_VERTEX_STRIDE / sizeof(f32))];
                f32 pos[3] = { src[0], src[1], src[2] };
                if (pose_count > 0u) {
                    const u32 *ji = (const u32 *)&src[8];
                    const f32 *jw = &src[12];
                    f32 acc[3] = { 0, 0, 0 }, wsum = 0.0f;
                    for (int k = 0; k < 4; k++) {
                        if (!(jw[k] > 0.0f) || ji[k] >= jc) continue;
                        const Mat4 *M = &poses[ji[k]];
                        for (int c = 0; c < 3; c++)
                            acc[c] += jw[k] * (M->e[0][c] * src[0] + M->e[1][c] * src[1] +
                                               M->e[2][c] * src[2] + M->e[3][c]);
                        wsum += jw[k];
                    }
                    if (wsum > 0.0f)
                        for (int c = 0; c < 3; c++) pos[c] = acc[c] / wsum;
                }
                for (int c = 0; c < 3; c++) {
                    if (pos[c] < mn.e[c]) mn.e[c] = pos[c];
                    if (pos[c] > mx.e[c]) mx.e[c] = pos[c];
                }
            }
            any = true;
        }
        free(v);
    }
    free(poses);
    if (!any) return false;
    *out_min = mn;
    *out_max = mx;
    return true;
}

static void demo_build_lod_stress(RHIDevice *dev, Scene *scene, const Terrain *terrain, u32 n) {
    if (!dev || !scene || n == 0u) return;
    const u32 sectors = 160u, rings = 80u;
    const f32 radius = 1.2f;
    u32 vc = (rings + 1u) * (sectors + 1u);
    u32 imax = rings * sectors * 6u;
    DemoVert *v = (DemoVert *)calloc(vc, sizeof(DemoVert));
    u32 *idx = (u32 *)malloc((usize)imax * sizeof(u32));
    if (!v || !idx) { free(v); free(idx); LOG_WARN("LOD stress: OOM"); return; }
    u32 k = 0;
    for (u32 ri = 0; ri <= rings; ri++) {
        f32 phi = (f32)ri / (f32)rings * 3.14159265f;
        for (u32 si = 0; si <= sectors; si++) {
            f32 th = (f32)si / (f32)sectors * 6.2831853f;
            f32 dx = sinf(phi) * cosf(th), dy = cosf(phi), dz = sinf(phi) * sinf(th);
            f32 r = radius * demo_rock_disp(dx, dy, dz);
            DemoVert *dv = &v[k++];
            dv->pos[0] = dx * r; dv->pos[1] = dy * r; dv->pos[2] = dz * r;
            dv->uv[0] = (f32)si / (f32)sectors * 4.0f;
            dv->uv[1] = (f32)ri / (f32)rings * 2.0f;
        }
    }
    u32 ic = 0;
    for (u32 ri = 0; ri < rings; ri++) {
        for (u32 si = 0; si < sectors; si++) {
            u32 a = ri * (sectors + 1u) + si, b = a + sectors + 1u;
            /* Skip the zero-area triangles that touch a pole twice. */
            if (ri != 0u) { idx[ic++] = a; idx[ic++] = b; idx[ic++] = a + 1u; }
            if (ri != rings - 1u) { idx[ic++] = a + 1u; idx[ic++] = b; idx[ic++] = b + 1u; }
        }
    }
    /* Smooth normals from the displaced geometry (area-weighted face normals). */
    for (u32 t = 0; t < ic; t += 3) {
        f32 *p0 = v[idx[t]].pos, *p1 = v[idx[t + 1]].pos, *p2 = v[idx[t + 2]].pos;
        f32 e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
        f32 e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
        f32 fn[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                      e1[0] * e2[1] - e1[1] * e2[0] };
        for (u32 j = 0; j < 3; j++)
            for (u32 c = 0; c < 3; c++) v[idx[t + j]].nrm[c] += fn[c];
    }
    for (u32 i = 0; i < vc; i++) {
        f32 *nn = v[i].nrm;
        f32 l = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
        if (l > 1e-12f) { nn[0] /= l; nn[1] /= l; nn[2] /= l; }
        else { nn[0] = 0.0f; nn[1] = 1.0f; nn[2] = 0.0f; }
    }
    /* Seam / pole duplicates: average so the duplicated vertices shade alike. */
    for (u32 ri = 0; ri <= rings; ri++) {
        DemoVert *s0 = &v[ri * (sectors + 1u)], *s1 = &v[ri * (sectors + 1u) + sectors];
        for (u32 c = 0; c < 3; c++) {
            f32 m = 0.5f * (s0->nrm[c] + s1->nrm[c]);
            s0->nrm[c] = m; s1->nrm[c] = m;
        }
    }
    for (u32 pole = 0; pole < 2u; pole++) {
        u32 row = pole ? rings : 0u;
        f32 sy = pole ? -1.0f : 1.0f;
        for (u32 si = 0; si <= sectors; si++) {
            f32 *nn = v[row * (sectors + 1u) + si].nrm;
            nn[0] = 0.0f; nn[1] = sy; nn[2] = 0.0f;
        }
    }
    u32 mesh = demo_scene_push_mesh(scene, demo_mesh_upload(dev, v, vc, idx, ic));
    free(v);
    free(idx);
    if (mesh == UINT32_MAX) return;
    static const u8 rock_a[4] = { 150, 130, 110, 255 }, rock_b[4] = { 110, 100, 90, 255 };
    u32 mat = demo_scene_push_material(scene, demo_tex_pattern(dev, 0, rock_a, rock_b),
                                       demo_tex_mr(dev, 0.0f, 0.85f));
    if (mat == UINT32_MAX) return;
    scene->meshes[mesh].material_idx = mat;

    /* Grid in front of the default camera (looking down -Z), 6 m pitch,
     * starting 6 m ahead of the origin and extending away from the camera. */
    u32 cols = 1u;
    while (cols * cols < n) cols++;
    const f32 pitch = 6.0f;
    u32 placed = 0;
    for (u32 i = 0; i < n; i++) {
        u32 cx = i % cols, cz = i / cols;
        f32 x = ((f32)cx - 0.5f * (f32)(cols - 1u)) * pitch;
        f32 z = -6.0f - (f32)cz * pitch;
        f32 y = (terrain ? terrain_get_height(terrain, x, z) : 0.0f) + radius;
        if (demo_scene_push_node(scene, mesh, mat, x, y, z)) placed++;
    }
    LOG_INFO("LOD stress: %u nodes of one %u-vertex / %u-triangle procedural mesh (BREAK_STRESS_LOD=%u)",
             placed, vc, ic / 3u, n);
}

/* ECS variant (BREAK_STRESS_LOD_ECS=N): the same rock, but as N static ECS
 * entities (CTransform + CMeshRef, no rigid body) on the same grid, so they
 * render through the forward instanced path instead of the mega bake. */
static void demo_build_lod_stress_ecs(RHIDevice *dev, Scene *scene, World *world,
                                      const Terrain *terrain, u32 n) {
    if (!world || n == 0u) return;
    u32 nodes_before = scene->node_count;
    demo_build_lod_stress(dev, scene, terrain, n);
    if (scene->node_count == nodes_before) return;
    u32 placed = 0;
    for (u32 ni = nodes_before; ni < scene->node_count; ni++) {
        SceneNode *nd = &scene->nodes[ni];
        Entity e = world_create_entity(world);
        CTransform *t = world_add_component(world, e, COMP_TRANSFORM);
        CMeshRef *mr = world_add_component(world, e, COMP_MESH_REF);
        if (!t || !mr) continue;
        t->pos[0] = nd->local_transform.e[3][0];
        t->pos[1] = nd->local_transform.e[3][1];
        t->pos[2] = nd->local_transform.e[3][2];
        mr->mesh_index = nd->mesh_index;
        placed++;
    }
    /* The nodes only carried the layout; the entities replace them. */
    scene->node_count = nodes_before;
    LOG_INFO("LOD stress (ECS): %u instanced entities (BREAK_STRESS_LOD_ECS=%u)", placed, n);
}

/* Skinned LOD stress scene (BREAK_STRESS_LOD_SKIN=N, N <= 16): N procedural
 * bumpy tubes (~20k triangles each, 3 m tall) as scene skinned meshes, each
 * with its own 4-joint chain, on a grid in front of the default camera. The
 * scene rig replaces the R445 demo arm (the draw loops prefer scene skinned
 * meshes, and the arm's blend/IK set-up only runs without a scene rig).
 * One AnimClip drives every chain with 4 channels per chain (16 x 4 = 64 =
 * SKELETON_MAX_CHANNELS): j0 translation (tube base, static), j1 rotation
 * (bend about the base pivot at 1 m), j2 translation (+1 m, second pivot),
 * j3 rotation (bend about the second pivot). j1 and j2 therefore share a skin
 * matrix; the weights blend j0->j1 around 1 m and j2->j3 around 2 m. Each
 * chain has its own phase and bend axis. Needs a scene without a rig. */
#define SKIN_STRESS_MAX      16u
#define SKIN_STRESS_SEGS     96u    /* around */
#define SKIN_STRESS_RINGS    104u   /* along: 96 x 104 x 2 = 19968 triangles */
#define SKIN_STRESS_HEIGHT   3.0f
#define SKIN_STRESS_RADIUS   0.28f
#define SKIN_STRESS_KEYS     9u

static f32 skin_stress_smooth(f32 e0, f32 e1, f32 x) {
    f32 t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

static void demo_build_lod_stress_skin(RHIDevice *dev, Scene *scene, const Terrain *terrain, u32 n) {
    if (!dev || !scene || n == 0u) return;
    if (n > SKIN_STRESS_MAX) {
        LOG_WARN("Skin LOD stress: N=%u clamped to %u (4 joints / 4 channels per chain)", n, SKIN_STRESS_MAX);
        n = SKIN_STRESS_MAX;
    }
    if (scene->joint_count > 0u || scene->anim_clip_count > 0u || scene->skinned_mesh_count > 0u) {
        LOG_WARN("Skin LOD stress: the loaded scene already has a rig; BREAK_STRESS_LOD_SKIN ignored");
        return;
    }
    const u32 segs = SKIN_STRESS_SEGS, rings = SKIN_STRESS_RINGS;
    const u32 vc = (rings + 1u) * (segs + 1u), ic = rings * segs * 6u;
    const u32 jc = n * 4u;
    f32 *vtx = (f32 *)calloc((usize)vc, LOD_SKIN_VERTEX_STRIDE);
    u32 *idx = (u32 *)malloc((usize)ic * sizeof(u32));
    usize jp_bytes = (usize)jc * sizeof(u32);
    usize ib_off = (jp_bytes + 15u) & ~(usize)15u;
    u8 *rig = (u8 *)calloc(1, ib_off + (usize)jc * sizeof(Mat4));
    AnimClip *clip = (AnimClip *)calloc(1, sizeof(AnimClip));
    SkinnedMesh *sms = (SkinnedMesh *)calloc(n, sizeof(SkinnedMesh));
    if (!vtx || !idx || !rig || !clip || !sms) {
        free(vtx); free(idx); free(rig); free(clip); free(sms);
        LOG_WARN("Skin LOD stress: OOM");
        return;
    }
    u32 *parents = (u32 *)rig;
    Mat4 *inv_bind = (Mat4 *)(rig + ib_off);
    for (u32 r = 0; r < rings; r++) {
        for (u32 s = 0; s < segs; s++) {
            u32 a = r * (segs + 1u) + s, b = a + segs + 1u;
            u32 *t = &idx[(r * segs + s) * 6u];
            t[0] = a; t[1] = b; t[2] = a + 1u;
            t[3] = a + 1u; t[4] = b; t[5] = b + 1u;
        }
    }
    static const u8 tube_a[4] = { 70, 150, 190, 255 }, tube_b[4] = { 40, 90, 130, 255 };
    u32 mat = demo_scene_push_material(scene, demo_tex_pattern(dev, 0, tube_a, tube_b),
                                       demo_tex_mr(dev, 0.0f, 0.6f));
    anim_clip_init(clip, 2.4f, true);
    u32 cols = 1u;
    while (cols * cols < n) cols++;
    const f32 pitch = 2.5f, h1 = SKIN_STRESS_HEIGHT / 3.0f, bw = 0.25f;
    u32 placed = 0u;
    for (u32 c = 0; c < n; c++) {
        u32 cx = c % cols, cz = c / cols;
        f32 bx = ((f32)cx - 0.5f * (f32)(cols - 1u)) * pitch;
        f32 bz = -4.0f - (f32)cz * pitch * 1.6f;
        /* Stand on the terrain, but never below the demo water plane (y = -1). */
        f32 by = (terrain ? terrain_get_height(terrain, bx, bz) : 0.0f) - 0.05f;
        if (by < -1.0f) by = -1.0f;
        u32 j0 = c * 4u;
        /* Joint bind frames: j0 at the base, j1 at the base (pivot via j0),
         * j2/j3 at 2 m up. inverse_bind = inverse of the bind world. */
        parents[j0 + 0u] = UINT32_MAX;
        parents[j0 + 1u] = j0 + 0u;
        parents[j0 + 2u] = j0 + 1u;
        parents[j0 + 3u] = j0 + 2u;
        f32 py1 = by + h1, py2 = by + 2.0f * h1;
        inv_bind[j0 + 0u] = mat4_translation(-bx, -py1, -bz);
        inv_bind[j0 + 1u] = mat4_translation(-bx, -py1, -bz);
        inv_bind[j0 + 2u] = mat4_translation(-bx, -py2, -bz);
        inv_bind[j0 + 3u] = mat4_translation(-bx, -py2, -bz);
        f32 t0[1] = { 0.0f };
        f32 root_t[4] = { bx, py1, bz, 0.0f };
        f32 mid_t[4] = { 0.0f, h1, 0.0f, 0.0f };
        anim_clip_add_channel(clip, j0 + 0u, ANIM_PATH_TRANSLATION, 1u, t0, root_t);
        anim_clip_add_channel(clip, j0 + 2u, ANIM_PATH_TRANSLATION, 1u, t0, mid_t);
        f32 times[SKIN_STRESS_KEYS], q1[SKIN_STRESS_KEYS][4], q3[SKIN_STRESS_KEYS][4];
        f32 phase = (f32)c * 0.9f;
        f32 ax = cosf((f32)c * 1.3f), az = sinf((f32)c * 1.3f);
        for (u32 k = 0; k < SKIN_STRESS_KEYS; k++) {
            f32 u = (f32)k / (f32)(SKIN_STRESS_KEYS - 1u);
            times[k] = u * clip->duration;
            f32 w = 6.2831853f * u + phase;
            f32 a1 = 0.45f * sinf(w), a3 = 0.70f * sinf(w + 1.2f);
            q1[k][0] = ax * sinf(0.5f * a1); q1[k][1] = 0.0f;
            q1[k][2] = az * sinf(0.5f * a1); q1[k][3] = cosf(0.5f * a1);
            q3[k][0] = -az * sinf(0.5f * a3); q3[k][1] = 0.0f;
            q3[k][2] = ax * sinf(0.5f * a3); q3[k][3] = cosf(0.5f * a3);
        }
        anim_clip_add_channel(clip, j0 + 1u, ANIM_PATH_ROTATION, SKIN_STRESS_KEYS, times, &q1[0][0]);
        anim_clip_add_channel(clip, j0 + 3u, ANIM_PATH_ROTATION, SKIN_STRESS_KEYS, times, &q3[0][0]);

        /* Geometry in world (bind) space: a bumpy closed-side tube. */
        memset(vtx, 0, (usize)vc * LOD_SKIN_VERTEX_STRIDE);
        for (u32 r = 0; r <= rings; r++) {
            f32 v = (f32)r / (f32)rings;
            f32 y = v * SKIN_STRESS_HEIGHT;
            for (u32 s = 0; s <= segs; s++) {
                f32 th = (f32)s / (f32)segs * 6.2831853f;
                f32 bump = 0.035f * sinf(7.0f * th + 9.0f * y + phase)
                         + 0.020f * sinf(13.0f * th - 17.0f * y + 1.7f)
                         + 0.012f * sinf(29.0f * y + 3.0f * th);
                f32 taper = 1.0f - 0.25f * v;
                f32 rr = SKIN_STRESS_RADIUS * taper + bump * taper;
                f32 *vp = &vtx[(usize)(r * (segs + 1u) + s) * 16u];
                vp[0] = bx + rr * cosf(th);
                vp[1] = by + y;
                vp[2] = bz + rr * sinf(th);
                vp[6] = (f32)s / (f32)segs * 4.0f;
                vp[7] = v * 6.0f;
                u32 *jj = (u32 *)&vp[8];
                f32 *ww = &vp[12];
                f32 w01 = skin_stress_smooth(h1 - bw, h1 + bw, y);
                f32 w23 = skin_stress_smooth(2.0f * h1 - bw, 2.0f * h1 + bw, y);
                if (y < 1.5f * h1) {
                    jj[0] = j0 + 0u; ww[0] = 1.0f - w01;
                    jj[1] = j0 + 1u; ww[1] = w01;
                } else {
                    jj[0] = j0 + 2u; ww[0] = 1.0f - w23;
                    jj[1] = j0 + 3u; ww[1] = w23;
                }
                jj[2] = jj[3] = j0;
                ww[2] = ww[3] = 0.0f;
            }
        }
        for (u32 t = 0; t < ic; t += 3u) {
            f32 *p0 = &vtx[(usize)idx[t] * 16u], *p1 = &vtx[(usize)idx[t + 1u] * 16u];
            f32 *p2 = &vtx[(usize)idx[t + 2u] * 16u];
            f32 e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
            f32 e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
            f32 fn[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
                          e1[0] * e2[1] - e1[1] * e2[0] };
            for (u32 q = 0; q < 3u; q++)
                for (u32 a = 0; a < 3u; a++) vtx[(usize)idx[t + q] * 16u + 3u + a] += fn[a];
        }
        for (u32 r = 0; r <= rings; r++) {
            f32 *s0 = &vtx[(usize)(r * (segs + 1u)) * 16u];
            f32 *s1 = &vtx[(usize)(r * (segs + 1u) + segs) * 16u];
            for (u32 a = 3u; a < 6u; a++) { f32 m = s0[a] + s1[a]; s0[a] = m; s1[a] = m; }
        }
        for (u32 i = 0; i < vc; i++) {
            f32 *nn = &vtx[(usize)i * 16u + 3u];
            f32 l = sqrtf(nn[0] * nn[0] + nn[1] * nn[1] + nn[2] * nn[2]);
            if (l > 1e-12f) { nn[0] /= l; nn[1] /= l; nn[2] /= l; }
            else { nn[0] = 0.0f; nn[1] = 1.0f; nn[2] = 0.0f; }
        }
        RHIBufferDesc vd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                             .size = (usize)vc * LOD_SKIN_VERTEX_STRIDE, .initial_data = vtx };
        RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                             .size = (usize)ic * sizeof(u32), .initial_data = idx };
        SkinnedMesh *sm = &sms[placed];
        sm->vertex_buf = rhi_buffer_create(dev, &vd);
        sm->index_buf = rhi_buffer_create(dev, &id);
        if (!rhi_handle_valid(sm->vertex_buf) || !rhi_handle_valid(sm->index_buf)) {
            if (rhi_handle_valid(sm->vertex_buf)) rhi_buffer_destroy(dev, sm->vertex_buf);
            if (rhi_handle_valid(sm->index_buf)) rhi_buffer_destroy(dev, sm->index_buf);
            memset(sm, 0, sizeof(*sm));
            continue;
        }
        sm->index_count = ic;
        sm->vertex_count = vc;
        sm->material_idx = mat == UINT32_MAX ? 0u : mat;
        sm->skinned = true;
        placed++;
    }
    free(vtx);
    free(idx);
    if (placed == 0u) {
        free(rig); free(clip); free(sms);
        LOG_WARN("Skin LOD stress: no tube uploaded");
        return;
    }
    free(scene->skinned_meshes);
    scene->skinned_meshes = sms;
    scene->skinned_mesh_count = placed;
    free(scene->joint_parents);
    scene->joint_parents = parents;
    scene->inverse_bind = inv_bind;
    scene->joint_count = jc;
    free(scene->anim_clips);
    scene->anim_clips = clip;
    scene->anim_clip_count = 1u;
    LOG_INFO("Skin LOD stress: %u skinned tubes of %u vertices / %u triangles, %u joints, %u channels "
             "(BREAK_STRESS_LOD_SKIN=%u)", placed, vc, ic / 3u, jc, clip->channel_count, n);
}

static void demo_build_showcase(RHIDevice *dev, Scene *scene, PhysicsWorld *physics,
                                World *world, const Terrain *terrain,
                                PhysicsBodyHandle *out_elevator_body) {
    *out_elevator_body = PHYSICS_BODY_HANDLE_INVALID;
    if (!dev || !scene || !physics || !world) return;

    /* ---- meshes (shared geometry; the bake duplicates per node) ---- */
    DemoVert sv[(12u + 1u) * (16u + 1u)];
    u32 si[12u * 16u * 6u];
    u32 sic = demo_sphere_geometry(0.5f, 16, 12, sv, si);
    u32 mesh_sphere = demo_scene_push_mesh(scene,
        demo_mesh_upload(dev, sv, (16u + 1u) * (12u + 1u), si, sic));

    DemoVert bv[24];
    u32 bi[36];
    demo_box_geometry(0.5f, 0.5f, 0.5f, bv, bi);
    u32 mesh_box = demo_scene_push_mesh(scene, demo_mesh_upload(dev, bv, 24, bi, 36));
    demo_box_geometry(0.25f, 0.25f, 0.25f, bv, bi);
    u32 mesh_chain = demo_scene_push_mesh(scene, demo_mesh_upload(dev, bv, 24, bi, 36));
    demo_box_geometry(1.2f, 0.15f, 1.2f, bv, bi);
    u32 mesh_platform = demo_scene_push_mesh(scene, demo_mesh_upload(dev, bv, 24, bi, 36));
    demo_box_geometry(0.4f, 0.1f, 0.4f, bv, bi);
    u32 mesh_anchor = demo_scene_push_mesh(scene, demo_mesh_upload(dev, bv, 24, bi, 36));
    demo_box_geometry(0.75f, 1.0f, 0.05f, bv, bi);
    u32 mesh_wall = demo_scene_push_mesh(scene, demo_mesh_upload(dev, bv, 24, bi, 36));
    if (mesh_sphere == UINT32_MAX || mesh_box == UINT32_MAX ||
        mesh_chain == UINT32_MAX || mesh_platform == UINT32_MAX ||
        mesh_anchor == UINT32_MAX || mesh_wall == UINT32_MAX) return;

    /* ---- materials ---- */
    /* Row 1: metallic-gradient spheres (metallic 0/0.33/0.66/1.0, roughness
     * 0.2). Each sphere gets its OWN albedo + MR texture (shared handles would
     * double-free in asset_scene_free); the distinct (albedo, MR) pairs also
     * force distinct MatArray layers. */
    u32 mat_sphere[4];
    {
        const f32 metals[4] = { 0.0f, 0.33f, 0.66f, 1.0f };
        const u8 gray[4] = { 190, 190, 200, 255 };
        for (u32 i = 0; i < 4; i++)
            mat_sphere[i] = demo_scene_push_material(scene,
                demo_tex_pattern(dev, 3, gray, gray),
                demo_tex_mr(dev, metals[i], 0.2f));
    }
    /* Row 2: textured boxes — checker / stripes / gradient / solid albedos,
     * each with its own MR (dielectric, rough). */
    u32 mat_box[4];
    {
        static const u8 c0[4] = { 230, 120,  30, 255 }, c1[4] = {  30,  60, 200, 255 };
        static const u8 s0[4] = {  40, 180,  80, 255 }, s1[4] = { 240, 240, 240, 255 };
        static const u8 g0[4] = { 220,  40,  40, 255 }, g1[4] = { 250, 220,  60, 255 };
        static const u8 p0[4] = { 150,  60, 200, 255 };
        mat_box[0] = demo_scene_push_material(scene, demo_tex_pattern(dev, 0, c0, c1), demo_tex_mr(dev, 0.0f, 0.8f));
        mat_box[1] = demo_scene_push_material(scene, demo_tex_pattern(dev, 1, s0, s1), demo_tex_mr(dev, 0.0f, 0.8f));
        mat_box[2] = demo_scene_push_material(scene, demo_tex_pattern(dev, 2, g0, g1), demo_tex_mr(dev, 0.0f, 0.8f));
        mat_box[3] = demo_scene_push_material(scene, demo_tex_pattern(dev, 3, p0, p0), demo_tex_mr(dev, 0.0f, 0.8f));
    }
    /* Physics playground static props. */
    const u8 dark[4]  = {  90,  90,  95, 255 };
    const u8 light[4] = { 200, 200, 200, 255 };
    u32 mat_anchor = demo_scene_push_material(scene, demo_tex_pattern(dev, 3, dark, dark),  demo_tex_mr(dev, 0.0f, 0.9f));
    u32 mat_wall   = demo_scene_push_material(scene, demo_tex_pattern(dev, 3, light, light), demo_tex_mr(dev, 0.0f, 0.6f));
    for (u32 i = 0; i < 4; i++)
        if (mat_sphere[i] == UINT32_MAX || mat_box[i] == UINT32_MAX) return;
    if (mat_anchor == UINT32_MAX || mat_wall == UINT32_MAX) return;
    /* Sensible material for instanced draws of the shared meshes (CCD ball /
     * chain links / elevator render through the ECS instanced path, which keys
     * the material off the mesh, not the node). */
    scene->meshes[mesh_sphere].material_idx   = mat_sphere[3];
    scene->meshes[mesh_box].material_idx      = mat_box[0];
    scene->meshes[mesh_chain].material_idx    = mat_box[1];
    scene->meshes[mesh_platform].material_idx = mat_box[2];

    /* ---- multi-material display array (static; baked into the mega buffer) ----
     * Two rows in the default camera view (camera at (0,2,8) facing -Z):
     * spheres at z=-2, boxes at z=-4, 1.5m spacing, resting on the terrain. */
    {
        const f32 xs[4] = { -2.25f, -0.75f, 0.75f, 2.25f };
        for (u32 i = 0; i < 4; i++) {
            f32 y = terrain ? terrain_get_height(terrain, xs[i], -2.0f) + 0.55f : 0.55f;
            demo_scene_push_node(scene, mesh_sphere, mat_sphere[i], xs[i], y, -2.0f);
        }
        for (u32 i = 0; i < 4; i++) {
            f32 y = terrain ? terrain_get_height(terrain, xs[i], -4.0f) + 0.55f : 0.55f;
            demo_scene_push_node(scene, mesh_box, mat_box[i], xs[i], y, -4.0f);
        }
    }

    /* ---- physics playground ---- */
    /* (1) Ball-joint chain at x=-5: static anchor box + 3 dynamic links
     * connected by R443 ball constraints at adjacent-face anchors; the last
     * link is a heavy end weight. */
    {
        f32 cx = -5.0f, cz = -3.0f;
        f32 ty = terrain ? terrain_get_height(terrain, cx, cz) : 0.0f;
        f32 ya = ty + 3.6f;
        PhysicsBodyHandle anchor = physics_body_create(physics, vec3(cx, ya, cz),
                                         vec3(0.4f, 0.1f, 0.4f), 0.0f, true, 0);
        demo_scene_push_node(scene, mesh_anchor, mat_anchor, cx, ya, cz);
        PhysicsBodyHandle prev = anchor;
        f32 ly = ya - 0.1f - 0.25f; /* first link hangs from the anchor's bottom face */
        for (u32 i = 0; i < 3; i++) {
            f32 mass = (i == 2) ? 4.0f : 1.0f; /* heavy end weight */
            PhysicsBodyHandle link = physics_body_create(physics, vec3(cx, ly, cz),
                                           vec3(0.25f, 0.25f, 0.25f), mass, false, 0);
            demo_showcase_entity(world, mesh_chain, link, cx, ly, cz);
            f32 top_off = (i == 0) ? -0.1f : -0.25f;
            PhysicsConstraintHandle jc = physics_constraint_add_ball(physics, prev, link,
                                                 vec3(0, top_off, 0), vec3(0, 0.25f, 0));
            if (!physics_constraint_handle_is_valid(jc)) LOG_WARN("R445: chain joint %u rejected", i);
            prev = link;
            ly -= 0.5f;
        }
    }

    /* (2) CCD demo at x=5: 0.1m-thin static wall + a 60 m/s sphere aimed
     * straight at it. At 60 Hz the ball crosses ~1 m per step — ten times the
     * wall thickness — so discrete sampling would tunnel right through; the
     * swept CCD test (ccd=true) catches the crossing. Control semantics:
     * the same ball without physics_body_set_ccd would pass through. */
    {
        f32 wx = 5.0f, wz = -3.0f;
        f32 wy = (terrain ? terrain_get_height(terrain, wx, wz) : 0.0f) + 1.0f;
        PhysicsBodyHandle wall = physics_body_create(physics, vec3(wx, wy, wz),
                                       vec3(0.75f, 1.0f, 0.05f), 0.0f, true, 0);
        (void)wall;
        demo_scene_push_node(scene, mesh_wall, mat_wall, wx, wy, wz);
        PhysicsBodyHandle ball = physics_body_create_sphere(physics, vec3(wx, wy, wz + 4.5f),
                                              0.5f, 1.0f, false, 0);
        physics_body_set_ccd(physics, ball, true);
        if (physics_body_handle_is_valid(ball))
            physics->bodies[ball.index].velocity = vec3(0, 0, -60.0f);
        demo_showcase_entity(world, mesh_sphere, ball, wx, wy, wz + 4.5f);
    }

    /* (3) Elevator platform at (0, z=-6): dynamic box (inv_mass > 0) whose
     * velocity is re-scripted every frame to sin(t) on Y (gravity zeroed).
     * R437 carrying: a character standing on it rides via the support body's
     * velocity — watch the debug UI "grounded" line while standing on it. */
    {
        f32 ex = 0.0f, ez = -6.0f;
        f32 ey = (terrain ? terrain_get_height(terrain, ex, ez) : 0.0f) + 1.5f;
        PhysicsBodyHandle elev = physics_body_create(physics, vec3(ex, ey, ez),
                                       vec3(1.2f, 0.15f, 1.2f), 8.0f, false, 0);
        *out_elevator_body = elev;
        demo_showcase_entity(world, mesh_platform, elev, ex, ey, ez);
    }

    LOG_INFO("R445 showcase: %u meshes, %u materials, %u nodes total",
             scene->mesh_count, scene->material_count, scene->node_count);
}


/* BREAK_BENCH_STATS qsort comparator (plan C Task 15). */
static int bench_stats_cmp_f32(const void *a, const void *b) {
    f32 x = *(const f32 *)a, y = *(const f32 *)b;
    return (x > y) - (x < y);
}

/* FS2: window-mode switch measurement. A switch is a set/toggle request;
 * rebuild_ms is the time spent in the size-change rebuild block that follows
 * it, max_frame_ms_next5 the longest raw frame over the 5 frames after it. */
#define WINDOW_MODE_TOGGLE_MAX 64
#define WINDOW_MODE_SWITCH_WATCH_FRAMES 5u
typedef struct {
    u64 frames[WINDOW_MODE_TOGGLE_MAX];   /* BREAK_TOGGLE_FULLSCREEN_AT */
    u32 frame_count;
    u32 next;
    bool active;                          /* watching the frames after a switch */
    u64 switch_frame;
    u32 frames_seen;
    f64 rebuild_ms;
    f64 max_frame_ms;
    u32 switches;
    f64 worst_frame_ms;
    f64 worst_rebuild_ms;
} WindowModeSwitchStats;

static void window_mode_stats_parse(WindowModeSwitchStats *s, const char *list) {
    const char *p = list;
    while (p != NULL && *p && s->frame_count < WINDOW_MODE_TOGGLE_MAX) {
        char *end = NULL;
        long long v = strtoll(p, &end, 10);
        if (end == p) break;
        if (v > 0) s->frames[s->frame_count++] = (u64)v;
        p = end;
        if (*p == ',') p++; else break;
    }
}

/* Alt+T / BREAK_TOGGLE_TITLE_BAR_AT: flip the windowed title bar. The
 * drawable size is logged so a run shows it did not change. */
static void title_bar_toggle(Platform *platform, u64 frame) {
    bool want = !platform_get_window_decorated(platform);
    bool ok = platform_set_window_decorated(platform, want);
    u32 dw = 0u, dh = 0u;
    platform_get_drawable_size(platform, &dw, &dh);
    LOG_INFO("TITLE_BAR_SWITCH frame=%llu decorated=%d ok=%d visible=%d drawable=%ux%u",
             (unsigned long long)frame, want ? 1 : 0, ok ? 1 : 0,
             platform_window_title_bar_visible(platform) ? 1 : 0, dw, dh);
}

static void window_mode_switch(WindowModeSwitchStats *s, Platform *platform, u64 frame) {
    platform_toggle_fullscreen(platform);
    s->active = true;
    s->switch_frame = frame;
    s->frames_seen = 0u;
    s->rebuild_ms = 0.0;
    s->max_frame_ms = 0.0;
    s->switches++;
}

static void window_mode_switch_frame(WindowModeSwitchStats *s, Platform *platform,
                                     f64 raw_frame_ms) {
    u32 dw = 0u, dh = 0u;
    if (!s->active) return;
    if (raw_frame_ms > s->max_frame_ms) s->max_frame_ms = raw_frame_ms;
    if (++s->frames_seen < WINDOW_MODE_SWITCH_WATCH_FRAMES) return;
    platform_get_drawable_size(platform, &dw, &dh);
    LOG_INFO("WINDOW_MODE_SWITCH frame=%llu mode=%s drawable=%ux%u rebuild_ms=%.2f max_frame_ms_next5=%.2f",
             (unsigned long long)s->switch_frame,
             platform_get_window_mode(platform) == PLATFORM_WINDOW_MODE_BORDERLESS_FULLSCREEN
                 ? "borderless_fullscreen" : "windowed",
             dw, dh, s->rebuild_ms, s->max_frame_ms);
    if (s->max_frame_ms > s->worst_frame_ms) s->worst_frame_ms = s->max_frame_ms;
    if (s->rebuild_ms > s->worst_rebuild_ms) s->worst_rebuild_ms = s->rebuild_ms;
    s->active = false;
}

/* R447 frame pacing ownership: presentation pacing belongs to exactly ONE
 * clock. While vsync is enabled the swapchain presents at refresh rate, so
 * the CPU target_fps limiter must stay disengaged — sleeping to 1/target on
 * top of a vsync-presenting swapchain double-throttles (Windows Sleep
 * quantization beating against the vblank phase) and surfaces as
 * input-correlated judder. The limiter is the pacer only when vsync is off;
 * limit_when_off is the fps_limits[] preset to engage in that case. */
static void apply_frame_pacing(Engine *e, RHIDevice *dev, bool vsync_enabled,
                               f32 limit_when_off) {
    rhi_set_vsync(dev, vsync_enabled);
    e->target_fps = vsync_enabled ? 0.0f : limit_when_off;
}

/* F6/F7/F8 option tables, shared by the key cyclers, the imui Quality panel
 * and the startup sync; indexed by the preset indices the hardware spec level
 * selects (renderer/spec_preset.h). */
static const f32 demo_fxaa_thresholds[] = { 0.0832f, 0.0312f, 0.0125f };
static const f32 demo_bloom_strengths[] = { 0.0f, 0.2f, 0.4f, 0.7f };
static const f32 demo_ssao_radii[] = { 0.0f, 0.3f, 0.5f, 0.8f };
/* post_process_init's R446-tuned bloom (0.15) is the startup value of this
 * slot; only the other bloom presets take their table strength at startup. */
#define DEMO_BLOOM_DEFAULT_PRESET 2

/* Applies the quality preset indices to systems whose *_init just reset
 * them, at startup and after the FS3 resize fallback re-inits one. NULL
 * skips a system. BREAK_BLOOM=0 is re-applied after the bloom sync so the
 * switch survives both. */
static void engine_demo_sync_quality(PostProcess *pp, SSAOSystem *ssao, FXAASystem *fxaa,
                                     i32 bloom_preset, i32 ssao_preset, i32 fxaa_preset) {
    if (pp) {
        if (bloom_preset != DEMO_BLOOM_DEFAULT_PRESET)
            pp->bloom_strength = demo_bloom_strengths[bloom_preset];
        const char *e = getenv("BREAK_BLOOM");
        if (e && !atoi(e)) pp->bloom_strength = 0.0f;
    }
    if (ssao) ssao->radius = demo_ssao_radii[ssao_preset];
    if (fxaa) fxaa->threshold = demo_fxaa_thresholds[fxaa_preset];
}

/* Settings panel strings: en-US is the fallback, BREAK_LANG picks the
 * language. A table that does not load leaves its keys on screen. */
static Localization *engine_demo_load_strings(void) {
    static const char *const kFiles[] = {"assets/strings/en-US.strings",
                                         "assets/strings/zh-CN.strings"};
    Localization *strings = localization_create();
    char error[128];
    if (!strings) {
        LOG_WARN("lang: out of memory; settings labels show their keys");
        return NULL;
    }
    for (usize i = 0; i < sizeof(kFiles) / sizeof(kFiles[0]); i++) {
        if (localization_load_file(strings, kFiles[i], error, sizeof(error)) != LOCALIZATION_OK)
            LOG_WARN("lang: %s: %s", kFiles[i], error);
    }
    (void)localization_set_language(strings, "en-US");
    const char *requested = getenv("BREAK_LANG");
    if (requested && requested[0] && !localization_set_language(strings, requested)) {
        const char *kept = localization_language(strings);
        LOG_WARN("BREAK_LANG=\"%s\" is not a loaded language; keeping %s", requested,
                 kept[0] ? kept : "no language (labels show their keys)");
    }
    LOG_INFO("lang: current=%s fallback=en-US keys=%u",
             localization_language(strings)[0] ? localization_language(strings) : "none",
             localization_entry_count(strings));
    return strings;
}

/* Hardware spec level -> startup quality preset. BREAK_SPEC=low|medium|
 * high|ultra (case-insensitive) overrides the automatic level; an empty
 * value counts as unset, an unparsable one warns and keeps the automatic
 * level. */
static SpecPreset engine_demo_select_spec(const RHIDevice *dev) {
    SpecHardware hw = { platform_cpu_thread_count(), platform_system_memory_bytes(),
                        RHI_DEVICE_TYPE_UNKNOWN };
    RHIDeviceInfo info;
    if (dev && rhi_device_get_info(dev, &info)) hw.gpu_type = info.device_type;
    SpecLevel level = spec_level_detect(&hw);
    const char *source = "auto";
    const char *e = getenv("BREAK_SPEC");
    if (e && e[0]) {
        SpecLevel forced;
        if (spec_level_parse(e, &forced)) {
            level = forced;
            source = "env";
        } else {
            LOG_WARN("BREAK_SPEC=\"%s\" is not low|medium|high|ultra; keeping auto level %s",
                     e, spec_level_name(level));
        }
    }
    SpecPreset preset;
    if (!spec_preset_for_level(level, &preset)) {
        level = SPEC_LEVEL_MEDIUM;
        spec_preset_for_level(level, &preset);
    }
    LOG_INFO("spec: level=%s source=%s cpu_threads=%u memory=%llu gpu=%s",
             spec_level_name(level), source, hw.cpu_threads,
             (unsigned long long)hw.system_memory_bytes, rhi_device_type_name(hw.gpu_type));
    return preset;
}

#if !defined(ENGINE_PLATFORM_IOS)
int main(int argc, char **argv) {
    return engine_demo_main(argc, argv, NULL);
}
#endif

int engine_demo_main(int argc, char **argv, const EngineConfig *host_config) {
    log_set_level(LOG_DEBUG);

    EngineConfig cfg = { .width = 1280, .height = 720, .title = "Pure C Engine - Phase 4", .target_fps = 60.0 };
    if (host_config != NULL) cfg = *host_config;
    /* FS2: BREAK_FULLSCREEN=1 starts in borderless fullscreen. */
    { const char *e = getenv("BREAK_FULLSCREEN"); if (e && atoi(e)) cfg.start_fullscreen = true; }
    /* BREAK_UNDECORATED=1 starts the window without title bar. */
    { const char *e = getenv("BREAK_UNDECORATED"); if (e && atoi(e)) cfg.undecorated = true; }
    Engine engine = {0};
    if (!engine_init(&engine, &cfg)) { LOG_FATAL("Engine init failed"); return 1; }

    RenderState render = {0};
    if (!render_init(&render, engine.platform)) { LOG_FATAL("Render init failed"); engine_shutdown(&engine); return 1; }
    /* R447: apply the vsync default to the backend at startup — without this
     * the swapchain was created with vsync=false (IMMEDIATE) while the UI
     * reported "on", leaving pacing entirely to the jittery CPU limiter.
     * vsync_on is declared here (moved up from the settings block) so the
     * startup pacing decision and the UI/hotkey toggles share one variable. */
    bool vsync_on = true;
    apply_frame_pacing(&engine, render.device, vsync_on, 60.0f);

    Skybox skybox = {0};
    skybox_init(&skybox, render.device, true);

    Terrain terrain = {0};
    terrain_init(&terrain, render.device, 64, 40.0f, 1.5f, true);

    WaterPlane water = {0};
    if (!water_init(&water, render.device, -1.0f, 80.0f, true)) {
        LOG_WARN("Water init failed; underwater tint / water draws disabled");
    }

    LightSystem lights = {0};
    light_system_init(&lights, render.device);
    light_system_init_gpu_cull(&lights);

    PointShadowSystem pt_shadows = {0};
    point_shadow_init(&pt_shadows, render.device, POINT_SHADOW_DEFAULT_RES);

    ParticleSystem particles = {0};
    particles_init(&particles, render.device, true);

    DebugUI ui = {0};
    debug_ui_init(&ui);
    debug_ui_init_renderer(&ui, render.device);

    /* Immediate-mode settings panel (Round 10). Uses its own font renderer so
     * its quad batch never clobbers the debug-text batch in the same frame.
     * Toggle with the backtick (`) key; mouse-look is paused while it is open. */
    Localization *demo_strings = engine_demo_load_strings();
    const char *imui_font_paths[2] = {"assets/LiberationSans-Regular.ttf",
                                      "assets/fonts/NotoSansSC-VF.ttf"};
    /* Latin text never needs the CJK face, so only zh-CN loads the chain. */
    u32 imui_font_count = strcmp(localization_language(demo_strings), "zh-CN") == 0 ? 2u : 1u;
    FontRenderer imui_font = {0};
    ImUI imui_ctx = {0};
    bool imui_font_ready = font_renderer_init_fonts(&imui_font, render.device, imui_font_paths,
                                                    imui_font_count, 18.0f);
    if (imui_font_ready) imui_init(&imui_ctx, &imui_font);
    bool imui_visible = false;
    /* BREAK_SETTINGS=1 opens the settings panel at startup (scripted captures). */
    { const char *e = getenv("BREAK_SETTINGS"); if (e && atoi(e)) imui_visible = imui_font_ready; }
    /* R437: collapsing-header open state for the settings panel groups.
     * Caller-owned (the widgets take a bool*), so it lives here next to
     * imui_visible and persists across frames. */
    bool imui_sec_general = true;
    bool imui_sec_quality = true;

    HotReloadPipeline hotreload = {0};
    {
        char hvs_path[128], hfs_path[128];
        if (shader_variant_path("shaders/blinn_phong.vert", (RHIShaderVariant)render.caps.shader_variant, hvs_path, sizeof(hvs_path)) &&
            shader_variant_path("shaders/blinn_phong.frag", (RHIShaderVariant)render.caps.shader_variant, hfs_path, sizeof(hfs_path)))
            hotreload_pipeline_init(&hotreload, render.device, hvs_path, hfs_path, NULL);
    }

    HotReloadTexture hotreload_tex = {0};
    bool hotreload_tex_ready = false;
    { const char *e = getenv("BREAK_HOTRELOAD_TEX");
      if (e && e[0]) {
          hotreload_tex_ready = hotreload_texture_init(&hotreload_tex, render.device,
                                                        e, &render.fallback_tex);
          if (hotreload_tex_ready)
              LOG_INFO("Hot reload texture: watching %s (BREAK_HOTRELOAD_TEX)", e);
      } }

    NetReplicator net_rep = {0};
    NetAddress net_rep_dst = {0};
    bool netrep_enabled = false;
    bool netrep_apply = true;
    bool netrep_lerp = true;
    f32 netrep_ghost_target[3] = {0.0f, 5.0f, 0.0f};
    Entity netrep_ghost = {0};
    bool netrep_ghost_valid = false;
    u32 netrep_sent = 0, netrep_recv = 0, netrep_stale = 0, netrep_retries = 0;
    u32 netrep_reordered = 0, netrep_reord_dup = 0, netrep_last_count = 0;
    u32 netrep_hb_sent = 0, netrep_hb_recv = 0, netrep_hb_echo = 0;
    f32 netrep_hb_rtt_ms = 0.0f;
    f32 netrep_hb_rt_ms = 0.0f;
    bool netrep_heartbeat = true;
    NetTransformSnapshot netrep_last[NET_REPL_MAX_SNAPSHOTS];
    char netrep_peer_file[256] = {0};
    char netrep_peer_dir[256] = {0};
    { const char *e = getenv("BREAK_NETREP_APPLY");
      if (e && !atoi(e)) netrep_apply = false; }
    { const char *e = getenv("BREAK_NETREP_LERP");
      if (e && !atoi(e)) netrep_lerp = false; }
    net_rep.seq_dedup = true;
    { const char *e = getenv("BREAK_NETREP_DEDUP");
      if (e && !atoi(e)) net_rep.seq_dedup = false; }
    { const char *e = getenv("BREAK_NETREP_RELIABLE");
      if (e && atoi(e)) net_rep.reliable_retry = true; }
    { const char *e = getenv("BREAK_NETREP_ORDERED");
      if (e && atoi(e)) net_rep.ordered_layer = true; }
    { const char *e = getenv("BREAK_NETREP_RELIABLE_ORDERED");
      if (e && atoi(e)) { net_rep.reliable_retry = true; net_rep.ordered_layer = true; } }
    { const char *e = getenv("BREAK_NETREP_HEARTBEAT");
      if (e && !atoi(e)) netrep_heartbeat = false; }
    net_rep.hb_echo_reply = true;
    { const char *e = getenv("BREAK_NETREP_HB_ECHO");
      if (e && !atoi(e)) net_rep.hb_echo_reply = false; }
    { const char *e = getenv("BREAK_NETREP_PEER_TTL");
      if (e) {
          i32 ttl = atoi(e);
          net_rep.peer_evict_ms = ttl > 0 ? (u32)ttl : 0u;
      } }
    { const char *e = getenv("BREAK_NETREP");
      if (e && atoi(e)) {
          if (net_init() && net_replicator_init(&net_rep, 19900)) {
              net_set_nonblocking(net_rep.socket, true);
              if (net_address_resolve("127.0.0.1", 19900, &net_rep_dst)) {
                  netrep_enabled = true;
                  { const char *pf = getenv("BREAK_NETREP_PEER_FILE");
                    if (pf && pf[0]) {
                        strncpy(netrep_peer_file, pf, sizeof(netrep_peer_file) - 1u);
                        netrep_peer_file[sizeof(netrep_peer_file) - 1u] = '\0';
                        if (net_replicator_peer_load(&net_rep, netrep_peer_file))
                            LOG_INFO("NetRep peers loaded: %s (%u peers)",
                                     netrep_peer_file, net_replicator_peer_count(&net_rep));
                    }
                  }
                  { const char *pd = getenv("BREAK_NETREP_PEER_DIR");
                    if (pd && pd[0]) {
                        strncpy(netrep_peer_dir, pd, sizeof(netrep_peer_dir) - 1u);
                        netrep_peer_dir[sizeof(netrep_peer_dir) - 1u] = '\0';
                        if (net_replicator_peer_load_dir(&net_rep, netrep_peer_dir))
                            LOG_INFO("NetRep peers loaded: %s/ (%u peers)",
                                     netrep_peer_dir, net_replicator_peer_count(&net_rep));
                    }
                  }
                  LOG_INFO("Net replication: on (UDP :19900 loopback, BREAK_NETREP=1)");
              } else {
                  net_replicator_shutdown(&net_rep);
                  net_shutdown();
              }
          }
      } }

    ScriptEngine script = {0};
    script_engine_init(&script);
    script_load(&script, "assets/init.script");

    CharacterController character = character_create(vec3(0, 5, 5), 0.3f, 1.8f);

    AssetCtx asset = {0};
    asset_ctx_init(&asset, render.device);

    /* Virtual filesystem + async I/O loader (2 worker threads). */
    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, ".");
    async_loader_init(2, vfs);
    LOG_INFO("Async I/O loader ready (2 threads)");

    /* Round 10: visibility-driven mipmap streaming with real GPU uploads.
     * Generate a streamable texture file, create a GPU texture with a full mip
     * chain, and stream levels in/out based on the camera's distance. A small
     * budget keeps eviction exercised. */
    MipmapStreamManager mip_stream = {0};
    RHITexture mip_stream_tex = {0};
    MipUploadCtx mip_upload_ctx = {0};
    i32 mip_stream_idx = -1;
    bool mip_stream_inited = false; /* R433: gate shutdown on init, not register */
    const u32 MIP_STREAM_SIZE = 256;
    const char *mip_stream_path = "stream_texture.bin";
    u32 mip_stream_levels = demo_write_stream_texture(mip_stream_path, MIP_STREAM_SIZE);
    if (mip_stream_levels > 0) {
        RHITextureDesc mtd = {0};
        mtd.width = MIP_STREAM_SIZE;
        mtd.height = MIP_STREAM_SIZE;
        mtd.format = RHI_FORMAT_R8G8B8A8_UNORM;
        mtd.mip_levels = mip_stream_levels;
        mtd.data = NULL; /* levels are streamed in on demand */
        mip_stream_tex = rhi_texture_create(render.device, &mtd);
        mip_upload_ctx.dev = render.device;
        mip_upload_ctx.tex = mip_stream_tex;
        /* 96 KB budget: fits a few coarse levels, forces eviction of fine ones. */
        if (mipmap_stream_init(&mip_stream, 96 * 1024)) {
            mip_stream_inited = true; /* R433 */
            mipmap_stream_set_upload(&mip_stream, demo_mip_upload, &mip_upload_ctx);
            mip_stream_idx = mipmap_stream_register(&mip_stream, mip_stream_path,
                MIP_STREAM_SIZE, MIP_STREAM_SIZE, mip_stream_levels, 4);
        }
        LOG_INFO("MipmapStream demo: %u levels, GPU tex %s",
                 mip_stream_levels, rhi_handle_valid(mip_stream_tex) ? "ok" : "FAILED");
    }

    Scene scene = {0};
    /* Model path: first non-flag argv (skipping --frames N and its value),
     * preserving the legacy argv[1] behavior. */
    const char *model_path = "assets/test.glb";
    for (int ai = 1; ai < argc; ++ai) {
        if (strcmp(argv[ai], "--frames") == 0) { ++ai; continue; }
        if (argv[ai][0] != '-') { model_path = argv[ai]; break; }
    }
    if (!asset_load_gltf(&asset, model_path, &scene)) {
        LOG_WARN("No model loaded (%s)", model_path);
    }
    { const char *e = getenv("BREAK_STRESS_LOD_SKIN");
      if (e && atoi(e) > 0) demo_build_lod_stress_skin(render.device, &scene, &terrain, (u32)atoi(e)); }
    /* BREAK_MODEL_VIEW=s: model inspection -- no terrain, water, showcase or
     * falling boxes; the camera frames the loaded model's bounds from +Z at
     * s times the fit distance (s=1 whole model, s<1 closer). BREAK_CAM
     * still overrides the placement. */
    f32 model_view_scale = 0.0f;
    Vec3 model_view_min = vec3(0, 0, 0), model_view_max = vec3(0, 0, 0);
    { const char *e = getenv("BREAK_MODEL_VIEW");
      if (e && e[0] && break_strtod_c(e, NULL) > 0.0) {
          if (demo_model_bounds(render.device, &scene, &model_view_min, &model_view_max)) {
              model_view_scale = break_strtof_c(e, NULL);
              LOG_INFO("BREAK_MODEL_VIEW: bounds (%.2f,%.2f,%.2f)-(%.2f,%.2f,%.2f), scale %.2f",
                       model_view_min.e[0], model_view_min.e[1], model_view_min.e[2],
                       model_view_max.e[0], model_view_max.e[1], model_view_max.e[2],
                       model_view_scale);
          } else {
              LOG_WARN("BREAK_MODEL_VIEW: model has no geometry; ignored");
          }
      } }
    const bool model_view = model_view_scale > 0.0f;

    if (scene.joint_count > 0 && scene.anim_clip_count > 0) {
        skeleton_set_joints(&render.skeleton, scene.joint_count, scene.joint_parents, scene.inverse_bind);
        render.anim_clip = scene.anim_clips[0];
        LOG_INFO("Skeleton: %u joints, anim '%.1fs'", scene.joint_count, render.anim_clip.duration);
    }

    World *world = world_create();
    world_register_component(world, COMP_TRANSFORM, sizeof(CTransform));
    world_register_component(world, COMP_RIGID_BODY, sizeof(CRigidBody));
    world_register_component(world, COMP_MESH_REF, sizeof(CMeshRef));

    PhysicsWorld *physics = physics_world_create(256);
    PhysicsBodyHandle ground = physics_body_create(physics, vec3(0, -2, 0), vec3(20, 0.5f, 20), 0, true, 0);

    for (u32 i = 0; i < (model_view ? 0u : 10u); i++) {
        Entity e = world_create_entity(world);
        CTransform *t = world_add_component(world, e, COMP_TRANSFORM);
        if (!t) {
            LOG_ERROR("Failed to add Transform to entity %u (gen=%u)", e.index, e.generation);
            continue;
        }
        t->pos[0] = (f32)(i % 5) * 2.0f - 4.0f;
        t->pos[1] = 8.0f + (f32)(i / 5) * 3.0f;
        t->pos[2] = 0.0f;

        CRigidBody *rb = world_add_component(world, e, COMP_RIGID_BODY);
        if (!rb) {
            LOG_ERROR("Failed to add RigidBody to entity %u", e.index);
            continue;
        }
        rb->physics_id = physics_body_create(physics, vec3(t->pos[0], t->pos[1], t->pos[2]),
                                              vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);

        CMeshRef *mr = world_add_component(world, e, COMP_MESH_REF);
        if (mr) mr->mesh_index = 0;
        (void)ground;
    }

    /* R445: showcase — multi-material display array (appended to the scene
     * before the one-shot mega bake) + physics playground (ball-joint chain,
     * CCD wall, scripted-velocity elevator). Must run after asset_load_gltf
     * and before scene_compute_world_transforms / the bake. */
    PhysicsBodyHandle showcase_elevator_body = PHYSICS_BODY_HANDLE_INVALID;
    if (!model_view)
        demo_build_showcase(render.device, &scene, physics, world, &terrain,
                            &showcase_elevator_body);
    { const char *e = getenv("BREAK_STRESS_LOD");
      if (e && atoi(e) > 0) demo_build_lod_stress(render.device, &scene, &terrain, (u32)atoi(e)); }
    { const char *e = getenv("BREAK_STRESS_LOD_ECS");
      if (e && atoi(e) > 0)
          demo_build_lod_stress_ecs(render.device, &scene, world, &terrain, (u32)atoi(e)); }

    if (netrep_enabled) {
        Entity ge = world_create_entity(world);
        CTransform *gt = world_add_component(world, ge, COMP_TRANSFORM);
        CMeshRef *gm = world_add_component(world, ge, COMP_MESH_REF);
        if (gt && gm) {
            gm->mesh_index = 0;
            gt->pos[0] = 0.0f;
            gt->pos[1] = 5.0f;
            gt->pos[2] = 0.0f;
            netrep_ghost_target[0] = gt->pos[0];
            netrep_ghost_target[1] = gt->pos[1];
            netrep_ghost_target[2] = gt->pos[2];
            netrep_ghost = ge;
            netrep_ghost_valid = true;
            LOG_INFO("Net replication ghost entity ready (entity_id=1)");
        }
    }

    /* Real Lua 5.4 scripting (Round 7): bind host systems, load assets/init.lua,
     * fire on_start once; on_update/reload run in the main loop below. */
    LuaScript lua_script;
    bool lua_ready = lua_script_init(&lua_script);
    if (lua_ready) {
        lua_script_bind_host(&lua_script, world, physics,
                             platform_input(engine.platform));
        if (lua_script_load(&lua_script, "assets/init.lua"))
            lua_script_call_start(&lua_script);
    }

    TaskSystem *tasks = task_system_create(2);
    /* Contacts and integration run on the workers once the scene is large
     * enough (bit-identical to the serial step); detached before shutdown. */
    if (tasks) physics_world_set_parallel_for(physics, physics_task_parallel_for, tasks, PHYSICS_MAX_PARALLEL_JOBS);
    /* Single alloc: instance_data (f32[]) + unified_udc_buf (GPUCullDrawCmd[]) + unified_uobj_buf (GPUCullObject[]) */
    #define INSTANCE_DATA_CAP 10000
    usize id_bytes = (usize)INSTANCE_DATA_CAP * 32 * sizeof(f32);
    usize udc_off  = (id_bytes + 3u) & ~(usize)3u;
    usize udc_bytes = (usize)GPUCULL_MAX_OBJECTS * sizeof(GPUCullDrawCmd);
    usize uobj_off  = (udc_off + udc_bytes + _Alignof(GPUCullObject) - 1) & ~(_Alignof(GPUCullObject) - 1);
    usize uobj_bytes = (usize)GPUCULL_MAX_OBJECTS * sizeof(GPUCullObject);
    u8 *render_buf   = (u8 *)malloc(uobj_off + uobj_bytes);
    if (!render_buf) { LOG_FATAL("OOM render_buf"); return 1; }
    f32              *instance_data    = (f32 *)render_buf;
    GPUCullDrawCmd   *unified_udc_buf  = (GPUCullDrawCmd *)(render_buf + udc_off);
    GPUCullObject    *unified_uobj_buf = (GPUCullObject *)(render_buf + uobj_off);
    /* R445: per-instance mesh index + per-mesh compaction scratch for the
     * mesh-grouped instanced draw below. */
    u32 *inst_mesh_idx = (u32 *)malloc((usize)INSTANCE_DATA_CAP * sizeof(u32));
    f32 *instance_draw = (f32 *)malloc(id_bytes);
    if (!inst_mesh_idx || !instance_draw) { LOG_FATAL("OOM instance buffers"); return 1; }
    /* Single alloc: cull_node_map + cull_aabbs + cull_visible */
    #define CULL_BUF_CAP 16384
    u32      *cull_node_map_buf;
    CullAABB *cull_aabbs_buf;
    u32      *cull_visible_buf;
    {
        usize nm_bytes = (usize)CULL_BUF_CAP * sizeof(u32);
        usize ab_off   = (nm_bytes + _Alignof(CullAABB) - 1) & ~(_Alignof(CullAABB) - 1);
        usize ab_bytes = (usize)CULL_BUF_CAP * sizeof(CullAABB);
        usize vb_off   = (ab_off + ab_bytes + 3u) & ~(usize)3u;
        usize vb_bytes = (usize)CULL_BUF_CAP * sizeof(u32);
        u8 *cull_block = (u8 *)malloc(vb_off + vb_bytes);
        if (!cull_block) { LOG_FATAL("OOM cull_block"); free(render_buf); return 1; }
        cull_node_map_buf = (u32 *)cull_block;
        cull_aabbs_buf    = (CullAABB *)(cull_block + ab_off);
        cull_visible_buf  = (u32 *)(cull_block + vb_off);
    }
    /* Round 14: persistent per-frame arena for temps. */
    #define FRAME_ARENA_SIZE (256 * 1024)
    static u8 frame_arena_mem[FRAME_ARENA_SIZE];
    Arena frame_arena;
    arena_init(&frame_arena, frame_arena_mem, FRAME_ARENA_SIZE);
    AudioSystem *audio = audio_system_create();

    /* Round 10: stream a procedurally generated 3D sound from disk so the demo
     * actually plays audio with real distance attenuation. */
    AudioStreamManager audio_stream_mgr = {0};
    i32 audio_stream_id = -1;
    bool audio_stream_inited = false; /* R433: gate shutdown on init, not open */
    const char *audio_stream_path = "stream_tone.wav";
    Vec3 audio_emitter_pos = vec3(8.0f, 1.5f, 0.0f);
    /* R445: sfx bus one-shot state (collision blips). Function scope so the
     * main loop's collision handler can reach it. */
    u32 audio_sfx_bus = AUDIO_BUS_INVALID;
    const char *sfx_clip_path = "sfx_blip.wav";
    bool sfx_clip_ready = false;
    u32 sfx_handle = 0;
    u32 sfx_play_count = 0;
    f32 sfx_cooldown = 0.0f;
    f32 sfx_prev_col_speed = 0.0f;
    if (audio && demo_write_sine_wav(audio_stream_path, 44100, 4.0f, 220.0f)) {
        if (audio_stream_init(&audio_stream_mgr, audio)) {
            audio_stream_inited = true; /* R433 */
            audio_stream_id = audio_stream_open_3d(&audio_stream_mgr, audio_stream_path,
                audio_emitter_pos, 1.0f, /*looping*/ true,
                /*min*/ 2.0f, /*max*/ 40.0f, /*rolloff*/ 1.0f);
            LOG_INFO("Audio stream demo: %s (id=%d)",
                     audio_stream_id >= 0 ? "playing 3D tone" : "open FAILED",
                     audio_stream_id);
            /* R435: route the demo tone through a "music" mixing bus.
             * R445: the "sfx" bus is no longer empty — it carries the
             * collision one-shot blips (see the collision delta hook). */
            audio_sfx_bus          = audio_bus_create(audio, "sfx");
            u32 audio_music_bus = audio_bus_create(audio, "music");
            /* R445: short 880Hz blip for collision one-shots. */
            sfx_clip_ready = demo_write_sine_wav(sfx_clip_path, 44100, 0.2f, 880.0f);
            if (audio_stream_id >= 0 && audio_music_bus != AUDIO_BUS_INVALID) {
                audio_source_set_bus(audio,
                    audio_stream_mgr.streams[audio_stream_id].source_id,
                    audio_music_bus);
            }
        }
    }

    Camera camera = {0};
    u32 w, h;
    u32 logical_w, logical_h;
    platform_get_drawable_size(engine.platform, &w, &h);
    platform_get_logical_size(engine.platform, &logical_w, &logical_h);
    /* R142: Guard against h==0 (window minimized) producing Inf/NaN aspect */
    camera_init(&camera, 1.047f, (f32)w / (f32)(h > 0 ? h : 1), 0.1f, 100.0f);
    if (model_view) {
        Vec3 c = vec3_scale(vec3_add(model_view_min, model_view_max), 0.5f);
        f32 r = 0.5f * vec3_len(vec3_sub(model_view_max, model_view_min));
        if (r < 0.01f) r = 0.01f;
        f32 dist = model_view_scale * r / tanf(0.5f * camera.fov);
        if (dist < 2.0f * camera.near_plane) dist = 2.0f * camera.near_plane;
        camera.position = vec3(c.e[0], c.e[1], c.e[2] + dist);
        LOG_INFO("BREAK_MODEL_VIEW: camera (%.2f,%.2f,%.2f) radius %.2f", camera.position.e[0],
                 camera.position.e[1], camera.position.e[2], r);
    } else {
        /* The terrain heightfield rises above the camera_init eye point
         * (0,2,8), which leaves the default view inside the hill. Keep the eye
         * 2 m above the ground under it and 1 m above the ground in the first
         * 6 m ahead along the view direction (-Z at yaw 0). */
        f32 ex = camera.position.e[0], ez = camera.position.e[2];
        f32 ground_y = terrain_get_height(&terrain, ex, ez);
        f32 eye_y = ground_y + 2.0f;
        for (int i = 1; i <= 3; i++) {
            f32 ahead = terrain_get_height(&terrain, ex, ez - 2.0f * (f32)i) + 1.0f;
            if (ahead > eye_y) eye_y = ahead;
        }
        if (camera.position.e[1] < eye_y) {
            camera.position.e[1] = eye_y;
            LOG_INFO("Camera: lifted above terrain to y=%.2f (ground %.2f)", eye_y, ground_y);
        }
    }
    /* R445: BREAK_CAM=x,y,z[,yaw_deg,pitch_deg] — scripted camera placement for
     * headless screenshot verification. Overrides the terrain-lifted default
     * eye point above. */
    { const char *e = getenv("BREAK_CAM");
      if (e && e[0]) {
          float cx = 0, cy = 0, cz = 0, cyaw = 0, cpitch = 0;
          int n = sscanf(e, "%f,%f,%f,%f,%f", &cx, &cy, &cz, &cyaw, &cpitch);
          if (n >= 3) {
              camera.position = vec3(cx, cy, cz);
              if (n >= 5) {
                  camera.yaw   = cyaw   * (3.14159265f / 180.0f);
                  camera.pitch = cpitch * (3.14159265f / 180.0f);
              }
              LOG_INFO("BREAK_CAM: pos=(%.1f,%.1f,%.1f) yaw=%.1f pitch=%.1f",
                       cx, cy, cz, camera.yaw * 57.2958f, camera.pitch * 57.2958f);
          } else {
              LOG_WARN("BREAK_CAM: malformed '%s' (want x,y,z[,yaw,pitch])", e);
          }
      } }
    /* R446: BREAK_CAM_SPIN=deg — scripted per-frame yaw increment for
     * headless reproduction of camera-motion artifacts (TAA reprojection /
     * velocity stress). Composes with BREAK_CAM initial placement; 0/absent
     * keeps default behavior. */
    /* BREAK_CAM_DOLLY=m: scripted per-frame move of m metres backwards
     * along the view direction (negative = forwards); runtime LOD
     * hysteresis check. */
    f32 cam_dolly = 0.0f;
    { const char *e = getenv("BREAK_CAM_DOLLY");
      if (e && e[0]) {
          cam_dolly = break_strtof_c(e, NULL);
          if (cam_dolly != 0.0f) LOG_INFO("BREAK_CAM_DOLLY: %.3f m/frame", cam_dolly);
      } }
    f32 cam_spin_deg = 0.0f;
    { const char *e = getenv("BREAK_CAM_SPIN");
      if (e && e[0]) {
          cam_spin_deg = break_strtof_c(e, NULL);
          if (cam_spin_deg != 0.0f)
              LOG_INFO("BREAK_CAM_SPIN: %.2f deg/frame", cam_spin_deg);
      } }

    LOG_INFO("Phase 4 running — ECS: %u entities, Physics: %u bodies, Script: %s",
             world->entity_count - 1, physics->count, script.loaded ? "yes" : "no");
    LOG_INFO("WASD+mouse | ESC quit | Tab UI | F1-F12 | KP5-9/Dec:CG/lens | 1-8 actions | 9 gravity 0 water | Shift+` FPS | +/- exp | CapsLock autoexp");

    RHIGPUTimer *gpu_scene_timer = NULL;
    RHIGPUTimer *gpu_postfx_timer = NULL;
    RHIGPUTimer *gpu_shadow_timer = NULL;
    RHIGPUTimer *gpu_forward_timer = NULL;

    profiler_set_enabled(true);
    gpu_scene_timer = rhi_gpu_timer_create(render.device);
    gpu_postfx_timer = rhi_gpu_timer_create(render.device);
    gpu_shadow_timer = rhi_gpu_timer_create(render.device);
    gpu_forward_timer = rhi_gpu_timer_create(render.device);
    u32 frame_w = w, frame_h = h;
    /* FS3: swapchain size last handed to rhi_device_resize (the swapchain
     * follows the window at once; the render targets follow the coalesced
     * request below). */
    u32 dev_w = w, dev_h = h;
    /* FS3: target rebuild request waiting for one quiet frame. */
    bool rebuild_pending = false;
    u32 pending_rw = 0, pending_rh = 0, pending_w = 0, pending_h = 0;
    u64 pending_frame = 0;
    f64 total_time = 0.0;
    u32 taa_frame = 0;
    Mat4 prev_view_proj = mat4_identity();
    /* R446: jitter-free twin of prev_view_proj — see the unjittered-pair
     * comment at curr_view_proj_unjit below. */
    Mat4 prev_view_proj_unjit = mat4_identity();
    MotionHistory node_motion_history = {0};
    if (scene.node_count > 0u &&
        !motion_history_init(&node_motion_history, scene.node_count)) {
        LOG_WARN("Node motion history allocation failed; object velocity starts at zero");
    }
    MotionHistory entity_motion_history = {0};
    if (!motion_history_init(&entity_motion_history, ECS_MAX_ENTITIES))
        LOG_WARN("Entity motion history allocation failed; instance velocity starts at zero");
    RHIPipeline last_hr_pipeline = RHI_HANDLE_NULL;
    /* 计划 E Task 5 T1/T2：hotreload 管线的 bindings 表——管线句柄变化时
     * 重建（与 last_hr_pipeline 同一判据），shutdown 一并销毁。 */
    RHIPipelineBindings *hr_bind = NULL;

    /* The device exists (render_init above) and render_scale_idx sizes rw/rh
     * just below, so the spec preset is chosen here. */
    SpecPreset demo_spec = engine_demo_select_spec(render.device);
    const f32 render_scale_options[] = { 0.3f, 0.5f, 0.75f, 1.0f };
    i32 render_scale_idx = (i32)demo_spec.render_scale_index;
    f32 render_scale = render_scale_options[render_scale_idx];
    u32 rw = (u32)(w * render_scale); if (rw < 1) rw = 1;
    u32 rh = (u32)(h * render_scale); if (rh < 1) rh = 1;
    /* R690: render_init allocates the G-Buffer at the window size before the
     * render scale is known; the window-resize path below already resizes it
     * to rw x rh. Without this the deferred path filled a 1280x720 G-Buffer
     * (4x the 640x360 scene it lights into) and Hi-Z reduced that full-size
     * depth every frame. */
    deferred_resize(&render.deferred, render.device, rw, rh);
    if (render.render_path == RENDER_PATH_DEFERRED && !render.deferred.initialized) {
        render.render_path = RENDER_PATH_FORWARD;
        LOG_WARN("Deferred resize to render scale failed; switched to FORWARD");
    }

    const RHIFormat forward_formats[2] = {
        RHI_FORMAT_R16G16B16A16_SFLOAT, RHI_FORMAT_R16G16_SFLOAT
    };
    /* Forward MRT: color is forward_scene.color_tex[0], velocity is
     * forward_scene.color_tex[1] (RG16F), both sharing forward_scene.depth_tex. */
    RHIMRTFBO forward_scene = rhi_mrt_fbo_create(render.device, rw > 0 ? rw : 1,
                                                   rh > 0 ? rh : 1, forward_formats, 2u);
    RHIOffscreenFBO scene_fbo = rhi_offscreen_fbo_create_fmt(render.device, rw > 0 ? rw : 1,
                                                              rh > 0 ? rh : 1, RHI_FORMAT_R16G16B16A16_SFLOAT);
    /* R356/R359: forward/post sample color+depth — reject partial FBO (fb without tex). */
    if (!rhi_handle_valid(scene_fbo.fb) ||
        !rhi_handle_valid(scene_fbo.color_tex) ||
        !rhi_handle_valid(scene_fbo.depth_tex) ||
        !rhi_handle_valid(forward_scene.fb) ||
        !rhi_handle_valid(forward_scene.color_tex[0]) ||
        !rhi_handle_valid(forward_scene.color_tex[1]) ||
        !rhi_handle_valid(forward_scene.depth_tex)) {
        LOG_ERROR("Scene FBO creation failed (%ux%u)", rw > 0 ? rw : 1u, rh > 0 ? rh : 1u);
        if (rhi_handle_valid(scene_fbo.fb))
            rhi_offscreen_fbo_destroy(render.device, &scene_fbo);
        if (rhi_handle_valid(forward_scene.fb))
            rhi_mrt_fbo_destroy(render.device, &forward_scene);
    }
    PostProcess postfx = {0};
    SSAOSystem ssao = {0};
    TAASystem taa = {0};
    SSRSystem ssr_sys = {0};
    DOFSystem dof_sys = {0};
    VolumetricSystem vol = {0};
    TonemapSystem tonemap = {0};
    FXAASystem fxaa_sys = {0};
    SSGISystem ssgi_sys = {0};
    LensFlareSystem lens_flare = {0};
    SharpenSystem sharpen_sys = {0};
    MotionBlurSystem motion_blur = {0};
    ContactShadowSystem contact_shadow = {0};
    SSSSystem sss_sys = {0};
    UpscaleSystem upscale_sys = {0};
ColorGradeSystem cg_sys = {0};
GodRaysSystem gr_sys = {0};
DebugVizSystem debug_viz = {0};
i32 debug_viz_mode = 0;
LensEffectsSystem lens_fx = {0};
CinematicSystem cine_sys = {0};
AnimBlendState anim_blend = {0};
bool anim_blend_ready = false;
u32 anim_blend_clip_idx = 0;
IKSystem anim_ik = {0};
bool anim_ik_ready = false;
/* R445: blend source indirection — glTF clips (scene path, env-gated) or the
 * procedural arm's two clips (default path). blend_procedural selects the
 * per-frame weight oscillation and the arm-local IK target. */
const AnimClip *blend_clips = NULL;
u32 blend_clip_count = 0;
bool blend_procedural = false;
f32 anim_blend_weight = 0.0f;
CombinedAA combined_aa = {0};
CombinedColor combined_color = {0};
LODSystem lod_sys = {0};

MegaBuffer mega_buf = {0};
IndirectDrawSystem indirect_sys = {0};
GPUCullSystem gpucull_sys = {0};
bool gpu_indirect_enabled = false;
/* R589: forward clustered PBR for the static-scene draws
 * (BREAK_FORWARD_CLUSTERED). R597: DEFAULT ON — the blinn-vs-clustered
 * comparison (steady-state median GPU ms over 120 frames: VK 10.71 -> 8.75,
 * GL 23.92 -> 12.81) landed in clustered's favor on both backends, and it
 * carries the PBR + point-light feature set blinn lacks; env=0 opts out.
 * terrain/water/wireframe/postfx draws keep their own pipelines (design). */
bool fwd_clustered_mode = true;
/* R596: BREAK_FORCE_PER_ENTITY=1 — diagnostic that bypasses the ECS instanced
 * branch so the per-entity fallback loop runs with real entities (it
 * otherwise requires an instanced-pipeline creation failure to trigger). */
bool force_per_entity = false;
f32 cg_saturation = 1.1f;
f32 cg_contrast = 1.05f;
f32 cg_brightness = 1.0f;
f32 cg_temperature = 0.0f;
f32 cg_tint = 0.0f;
i32 fxaa_preset = (i32)demo_spec.fxaa_preset;
i32 bloom_preset = (i32)demo_spec.bloom_preset;
i32 ssao_preset = (i32)demo_spec.ssao_preset;
f32 god_rays_intensity = 0.3f;
i32 gr_preset = 2;
bool taa_enabled = demo_spec.taa;
bool fxaa_enabled = true;
bool mb_enabled = true;
bool dof_enabled = false; /* R446: default off -- DOF focus behavior was never visually validated pre-R445 (post chain was dead); toggle key keeps it available */
/* R446: BREAK_TAA=0 / BREAK_MB=0 — scripted effect kill-switches for headless
 * A/B measurement (TAA-off reference frames at identical scripted camera
 * angles). Default behavior unchanged. */
{ const char *e = getenv("BREAK_TAA"); if (e && !atoi(e)) taa_enabled = false; }
{ const char *e = getenv("BREAK_MB");  if (e && !atoi(e)) mb_enabled = false; }
{ const char *e = getenv("BREAK_DOF"); if (e && !atoi(e)) dof_enabled = false; }
/* R636: the R630/R631 mitigation is GONE. Both passes used to lose the
 * D3D12 device on frame 1, and the cause is now located: the scene depth
 * was a plain D32_FLOAT resource, which cannot back a shader resource
 * view at all. The SRV creation failed, the descriptor stayed empty, and
 * the pass read a null descriptor -- the device went down at present
 * time (0x887a0001). The depth attachments now go through the
 * depth_samplable path (R32_TYPELESS aliased as D32_FLOAT for the
 * depth-stencil view and R32_FLOAT for the SRV), so the passes read real
 * depth values and the demo runs them by default again.
 *
 * BREAK_TAA=0 / BREAK_MB=0 keep their R446 meaning: they turn the pass
 * off for a scripted A/B measurement. `=1` is no longer special. */
/* R446: BREAK_UI=0 — hide the debug HUD for clean scripted captures (HUD text
 * is drawn post-tonemap and polluted pixel-diff A/B measurements). */
{ const char *e = getenv("BREAK_UI"); if (e && !atoi(e)) ui.visible = false; }
/* R550-A: all five now self-composite into the frame chain (god_rays idiom)
 * — enabling them visibly affects the frame.  Defaults stay off: the GPU
 * cost trade-off is unchanged (full-res ray marching is opt-in). */
bool ssr_enabled = false;
bool ssgi_enabled = false;
bool cs_enabled = false;
bool vol_enabled = false;
bool lf_enabled = false;
/* R550-A: BREAK_SSR=1 / BREAK_SSGI=1 / BREAK_CS=1 / BREAK_VOL=1 / BREAK_LF=1
 * — scripted effect enable-switches for headless A/B captures (keyboard
 * toggles exist but are not scriptable), mirroring the R446 kill-switch
 * family.  Default behavior unchanged. */
{ const char *e = getenv("BREAK_SSR");  if (e && atoi(e)) ssr_enabled = true; }
{ const char *e = getenv("BREAK_SSGI"); if (e && atoi(e)) ssgi_enabled = true; }
{ const char *e = getenv("BREAK_CS");   if (e && atoi(e)) cs_enabled = true; }
{ const char *e = getenv("BREAK_VOL");  if (e && atoi(e)) vol_enabled = true; }
{ const char *e = getenv("BREAK_LF");   if (e && atoi(e)) lf_enabled = true; }
bool sharpen_enabled = true;
bool sss_enabled = true;
bool cg_enabled = true;
/* R446: same kill-switch family for the remaining post-chain passes — needed
 * to bisect which pass amplifies jitter-phase alternation at depth edges. */
{ const char *e = getenv("BREAK_SHARPEN"); if (e && !atoi(e)) sharpen_enabled = false; }
{ const char *e = getenv("BREAK_SSS"); if (e && !atoi(e)) sss_enabled = false; }
{ const char *e = getenv("BREAK_GR"); if (e && !atoi(e)) god_rays_intensity = 0.0f; }
/* R559: dynamic IBL re-capture. The skybox responds to the live sun while the
 * pre-baked IBL stays at its launch direction, so metallic/environment
 * lighting drifts from the visible sky during TOD cycles or L/J/I/K edits.
 * A re-capture starts at this interval, then advances one compute dispatch per
 * frame. BREAK_IBL_STATIC=1 keeps the old static behavior;
 * BREAK_IBL_REBAKE_FRAMES=N overrides the interval for headless validation. */
bool ibl_static = false;
{ const char *e = getenv("BREAK_IBL_STATIC"); if (e && atoi(e)) ibl_static = true; }
u32 ibl_recapture_interval = 36000u;
{ const char *e = getenv("BREAK_IBL_REBAKE_FRAMES");
  if (e) { i32 v = atoi(e); if (v > 0) ibl_recapture_interval = (u32)v; } }
bool lensfx_enabled = true;
bool cine_enabled = false;
f32 lens_ca = 0.003f;
f32 lens_vignette = 0.45f;
f32 lens_grain = 0.015f;
i32 inspector_mode = 0;
i32 effect_preset = 0;
f32 sun_azimuth = 1.03f;
f32 sun_elevation = 0.93f;
/* BREAK_SUN=azimuth_deg,elevation_deg: scripted sun for headless shadow
 * checks (R706); absent keeps the default sun. */
{ const char *e = getenv("BREAK_SUN");
  float az = 0.0f, el = 0.0f;
  if (e && e[0] && sscanf(e, "%f,%f", &az, &el) == 2) {
      sun_azimuth = az * (3.14159265f / 180.0f);
      sun_elevation = el * (3.14159265f / 180.0f);
      LOG_INFO("BREAK_SUN: azimuth=%.1f elevation=%.1f deg", az, el);
  } }
bool wireframe_mode = false;
bool nearest_filter = false;
bool show_help = false;
bool terrain_follow = false;
i32 layout_mode = 0;
bool fog_enabled = false;
f32 fog_near = 10.0f;
f32 fog_far = 50.0f;
f32 screen_shake = 0.0f;
u32 prev_collision_count = 0;
f32 brush_radius = 3.0f;
bool brush_flatten = false;
bool slow_motion = false;
bool top_down_view = false;
u32 selected_entity_id = 0;
u32 selected_entity_count = 0;
u32 selected_entity_idx = 0;
f32 fps_history[64] = {0};
u32 fps_history_idx = 0;
u32 terrain_preset = 0;
u32 time_preset = 0;
u32 particle_preset = 0;
bool third_person = false;
f32 third_person_dist = 5.0f;
bool gravity_enabled = true;
u32 water_color_preset = 0;
bool particle_trail = false;
bool tornado_mode = false;
f32 ambient_mult = 1.0f;
bool cam_height_lock = false;
f32 cam_locked_y = 0.0f;
bool velocity_damping = false;
bool gravity_well = false;
f32 camera_distance_traveled = 0.0f;
f32 camera_frame_dist = 0.0f;
Vec3 camera_prev_pos = {.e={0,0,0}};
Vec3 prev_com = {.e={0,0,0}};
f32 com_drift = 0.0f;
u32 brush_mode = 0;
#define ENTITY_SPAWN_CAP 64
/* R373: entity_count is high-water; destroy only pushes free_stack. */
#define entity_spawn_allowed(w) \
    ((w)->free_stack_top > 0 || (w)->entity_count < ENTITY_SPAWN_CAP)
Vec3 custom_gravity = {.e={0, -9.81f, 0}};
u32 physics_mode = 0;
f32 terrain_hmin = 0, terrain_hmax = 0, terrain_havg = 0, terrain_hstd = 0;
f32 terrain_hstd_delta = 0;
f32 terrain_water_pct = 0.0f;
f32 terrain_water_vol = 0.0f;
u32 terrain_shoreline = 0;
f32 terrain_water_depth_avg = 0.0f;
f32 terrain_water_depth_max = 0.0f;
f32 terrain_water_cx = 0.0f, terrain_water_cz = 0.0f;
u32 collision_peak = 0;
f32 collision_flash = 0.0f;
Vec3 last_collision_pos = {.e={0,0,0}};
u32 last_collision_frame = 0;
Vec3 prev_entity_pos = {.e={0,0,0}};
bool recording_path = false;
bool playing_path = false;
bool path_offer_playback = false; /* R370: also set when path hits CAM_PATH_CAPACITY */
u32 path_count = 0;
u32 path_idx = 0;
#define CAM_PATH_CAPACITY 600
struct { f32 px,py,pz, yaw,pitch; } cam_path[CAM_PATH_CAPACITY];
/* FPS limit presets: 30, 60, 120, 144, 240, 0(unlimited) */
static f32 fps_limits[] = {60.0f, 30.0f, 120.0f, 144.0f, 240.0f, 0.0f};
static i32 fps_limit_idx = 0;
f32 bg_r = 0.05f, bg_g = 0.05f, bg_b = 0.1f;
i32 bg_preset = 0;
f32 shadow_bias = 0.002f;
bool tod_cycle = false;
f32 tod_speed = 0.3f;
i32 bench_frames = 0;
/* BREAK_BENCH_STATS=N: record per-frame ms (cap 4096) and print
 * fps_avg/fps_p1/frame_ms_avg/frame_ms_p99 at shutdown (rhi benchmark
 * receipt schema, plan C Task 15); also disables vsync so the numbers
 * measure throughput rather than display pacing. R683: the first
 * BENCH_STATS_WARMUP frames are not recorded -- frame 0 carries all of
 * startup (0.75-1.7 s: asset load, PSO/shader creation) and alone added
 * 3-7 ms to a 240-frame average, which also put fps_p1 above fps_avg. */
#define BENCH_STATS_WARMUP 8u
static f32 bench_stats_ms[4096];
static u32 bench_stats_count = 0u;
static u32 bench_stats_target = 0u;
f64 bench_start = 0;
i32 bench_result_show = 0;
/* R433: also save the actual f32 values + preset indices so restore is exact. */
struct { bool taa,fxaa,mb,dof,ssr,ssgi,cs,vol,lf,bloom,gr,sss,sharpen,cg,lensfx;
         f32 bloom_val, gr_val; i32 bloom_preset_idx, gr_preset_idx; } bench_saved = {0};

    post_process_init(&postfx, render.device, rw, rh);
    ssao_init(&ssao, render.device, rw, rh);
    taa_init(&taa, render.device, rw, rh);
    ssr_init(&ssr_sys, render.device, rw, rh);
    dof_init(&dof_sys, render.device, rw, rh);
    volumetric_init(&vol, render.device, rw, rh);
    tonemap_init(&tonemap, render.device);
    fxaa_init(&fxaa_sys, render.device, rw, rh);
    /* post_process_init/ssao_init/fxaa_init reset these values, so the spec
     * preset (and BREAK_BLOOM=0, which used to be overwritten here) follows
     * them. */
    engine_demo_sync_quality(&postfx, &ssao, &fxaa_sys, bloom_preset, ssao_preset, fxaa_preset);
    LOG_INFO("spec: effective render_scale=%.2f fxaa_threshold=%.4f bloom=%.2f ssao_radius=%.2f taa=%s",
             render_scale, fxaa_sys.threshold, postfx.bloom_strength, ssao.radius,
             taa_enabled ? "on" : "off");
    ssgi_init(&ssgi_sys, render.device, rw, rh);
    lens_flare_init(&lens_flare, render.device, rw, rh);
    sharpen_init(&sharpen_sys, render.device, rw, rh);
    motion_blur_init(&motion_blur, render.device, rw, rh);
    contact_shadow_init(&contact_shadow, render.device, rw, rh);
    sss_init(&sss_sys, render.device, rw, rh);
    upscale_init(&upscale_sys, render.device, rw, rh, w, h);
    color_grade_init(&cg_sys, render.device, rw, rh);
    god_rays_init(&gr_sys, render.device, rw, rh);
    debug_viz_init(&debug_viz, render.device, rw, rh);
    lens_effects_init(&lens_fx, render.device, rw, rh);
    cinematic_init(&cine_sys, render.device);
    combined_aa_init(&combined_aa, render.device, rw, rh);
    combined_color_init(&combined_color, render.device, rw, rh);
    if (scene.joint_count > 0u && scene.anim_clip_count > 0u) {
        const char *blend_e = getenv("BREAK_ANIM_BLEND");
        const char *ik_e = getenv("BREAK_ANIM_IK");
        bool want_blend = blend_e && atoi(blend_e);
        bool want_ik = ik_e && atoi(ik_e);
        if (want_blend || want_ik) {
            anim_blend_state_init(&anim_blend, scene.joint_count);
            anim_layer_play(&anim_blend, 0, 0u, 1.0f, true);
            anim_blend_ready = true;
            blend_clips = scene.anim_clips;
            blend_clip_count = scene.anim_clip_count;
            if (want_blend)
                LOG_INFO("Anim blend: on (Ctrl crossfade, BREAK_ANIM_BLEND=1)");
        }
        if (want_ik && scene.joint_count >= 3u) {
            anim_ik_init(&anim_ik);
            Vec3 ik_pole = {{0.0f, 1.0f, 0.0f}};
            anim_ik_set_target(&anim_ik, 0, 0u, 1u, 2u, (Vec3){{0.0f, 1.5f, 2.0f}}, ik_pole);
            anim_ik_set_weight(&anim_ik, 0, 1.0f);
            anim_ik_ready = true;
            LOG_INFO("Anim IK: on (BREAK_ANIM_IK=1, chain 0-1-2)");
        }
    } else if (render.skeleton.joint_count >= 3u && rhi_handle_valid(render.skinned_vbo)) {
        /* R445: default asset (test.glb) has no joints, so the glTF branch
         * above is dead code out of the box. Drive the render_init
         * procedural arm (4 joints, 2 clips) with blend + IK by DEFAULT so
         * both features are visible without env vars. Opt out with
         * BREAK_ANIM_BLEND=0 / BREAK_ANIM_IK=0 — blend off implies IK off,
         * because the solver runs on the blend output. */
        const char *blend_e = getenv("BREAK_ANIM_BLEND");
        const char *ik_e = getenv("BREAK_ANIM_IK");
        bool want_blend = !blend_e || !blend_e[0] || atoi(blend_e) != 0;
        bool want_ik = !ik_e || !ik_e[0] || atoi(ik_e) != 0;
        if (want_blend) {
            /* AnimClip is ~330KB (64 channels x 256 keys) — static, not
             * stack; populated once here. */
            static AnimClip proc_clips[2];
            proc_clips[0] = render.anim_clip;
            proc_clips[1] = render.anim_clip2;
            anim_blend_state_init(&anim_blend, render.skeleton.joint_count);
            anim_layer_play(&anim_blend, 0, 0u, 1.0f, true);
            anim_layer_play(&anim_blend, 1, 1u, 1.0f, true);
            blend_clips = proc_clips;
            blend_clip_count = 2;
            blend_procedural = true;
            anim_blend_ready = true;
            LOG_INFO("Anim blend: on (procedural arm, 2 clips, default; BREAK_ANIM_BLEND=0 disables)");
        }
        if (want_ik && anim_blend_ready) {
            anim_ik_init(&anim_ik);
            anim_ik_set_target(&anim_ik, 0, 1u, 2u, 3u,
                (Vec3){{3.5f, 3.0f, -2.3f}}, (Vec3){{3.5f, 2.2f, 0.0f}});
            anim_ik_set_weight(&anim_ik, 0, 1.0f);
            anim_ik_ready = true;
            LOG_INFO("Anim IK: on (procedural arm chain 1-2-3, default; BREAK_ANIM_IK=0 disables)");
        }
    }
    lod_init(&lod_sys);
    /* R357: default occ_cull_enabled=true must not outlive a failed init. */
    if (!occlusion_cull_init(&occ_sys, render.device, rw, rh)) {
        occ_cull_enabled = false;
        LOG_WARN("OcclusionCull: init failed; Hi-Z cull disabled");
    }

    /* Register scene meshes as LOD groups for distance-based culling. */
    /* R428: bounding_radius now depends on world_transform (node scale), and
     * asset_load_gltf does not compute it — compute before the loop. The call
     * below at the mega-buffer build is idempotent. */
    scene_compute_world_transforms(&scene);
    for (u32 ni = 0; ni < scene.node_count && ni < LOD_MAX_GROUPS; ni++) {
        SceneNode *nd = &scene.nodes[ni];
        if (!nd->has_mesh || nd->mesh_index >= scene.mesh_count) continue;
        Mesh *m = &scene.meshes[nd->mesh_index];
        LODGroup grp = {0};
        grp.meshes[0].vertex_buf = m->vertex_buf;
        grp.meshes[0].index_buf  = m->index_buf;
        grp.meshes[0].index_count = m->index_count;
        grp.meshes[0].vertex_count = 0;
        grp.level_count = 1;
        grp.thresholds[0] = 80.0f;
        /* R428: scale-aware radius — half the local AABB diagonal times the
         * largest basis-column length of world_transform (was local-only). */
        Vec3 ext = vec3_sub(m->aabb_max, m->aabb_min);
        const Mat4 *wt = &nd->world_transform;
        f32 sx = sqrtf(wt->e[0][0]*wt->e[0][0] + wt->e[0][1]*wt->e[0][1] + wt->e[0][2]*wt->e[0][2]);
        f32 sy = sqrtf(wt->e[1][0]*wt->e[1][0] + wt->e[1][1]*wt->e[1][1] + wt->e[1][2]*wt->e[1][2]);
        f32 sz = sqrtf(wt->e[2][0]*wt->e[2][0] + wt->e[2][1]*wt->e[2][1] + wt->e[2][2]*wt->e[2][2]);
        f32 smax = fmaxf(sx, fmaxf(sy, sz));
        grp.bounding_radius = vec3_len(ext) * 0.5f * smax;
        lod_register(&lod_sys, ni, &grp);
    }

    /* ---- Build mega-buffer: combine all scene mesh geometry ----
     * Vertices are pre-transformed to world space so that u_model=identity
     * can be used for shadow / forward passes.  Enables IndirectDraw to
     * issue all mesh draws in a single GPU call. */
    scene_compute_world_transforms(&scene);
    /* R441: parsed before the mega bake — the bake builds (or skips) the
     * material texture array. Default on; 0 keeps the R437 per-group path. */
    { const char *e = getenv("BREAK_MAT_INDIRECT"); if (e && !atoi(e)) mat_indirect_enabled = false; }
    /* R589/R597: forward clustered PBR is the DEFAULT forward path
     * (R597 bench: faster on both backends); BREAK_FORWARD_CLUSTERED=0
     * opts out back to the blinn forward family. */
    { const char *e = getenv("BREAK_FORWARD_CLUSTERED"); if (e && !atoi(e)) fwd_clustered_mode = false; }
    /* R596: diagnostic — force the ECS per-entity fallback branch. */
    { const char *e = getenv("BREAK_FORCE_PER_ENTITY"); if (e && atoi(e)) force_per_entity = true; }
    if (fwd_clustered_mode)
        LOG_INFO("Forward clustered PBR: ON (default since R597 — BREAK_FORWARD_CLUSTERED=0 opts out to blinn)");
    else
        LOG_INFO("Forward clustered PBR: OFF (BREAK_FORWARD_CLUSTERED=0) — blinn forward family active");
    { const char *e = getenv("BREAK_LOD"); if (e && e[0] && !atoi(e)) mega_lod_enabled = false; }
    /* R704: disk caching is strictly opt-in; unset/empty preserves the old
     * generate-only call and performs no cache file I/O. */
    lod_cache_init(&g_lod_cache, getenv("BREAK_LOD_CACHE"));
    { const char *e = getenv("BREAK_LOD_PIXEL_ERROR");
      if (e && e[0]) { f32 v = break_strtof_c(e, NULL); if (v > 0.0f) mega_lod_pixel_error = v; } }
    { const char *e = getenv("BREAK_LOD_SHADOW_BIAS");
      if (e && e[0]) { int v = atoi(e); mega_lod_shadow_bias = v > 0 ? (u32)v : 0u; } }
    { const char *e = getenv("BREAK_LOD_TRACE"); if (e && e[0]) mega_lod_trace_node = atoi(e); }
    { const char *e = getenv("BREAK_LOD_SELFTEST"); if (e && atoi(e)) mega_lod_selftest = true; }
    {
        typedef struct { f32 pos[3]; f32 nrm[3]; f32 uv[2]; } MegaVert;
        u32 total_verts = 0, total_idxs = 0, mesh_cmd_count = 0;
        u32 mega_node_count = 0, lod0_idxs = 0;
        bool mega_sizes_ok = true;

        for (u32 ni = 0; ni < scene.node_count; ni++) {
            SceneNode *nd = &scene.nodes[ni];
            if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene.mesh_count) continue;
            Mesh *m = &scene.meshes[nd->mesh_index];
            if (m->vertex_count == 0 || m->index_count == 0) continue;
            if (total_verts > UINT32_MAX - m->vertex_count ||
                total_idxs > UINT32_MAX - m->index_count) {
                mega_sizes_ok = false;
                break;
            }
            total_verts += m->vertex_count;
            total_idxs  += m->index_count;
            mesh_cmd_count++;
        }
        mega_node_count = mesh_cmd_count;
        lod0_idxs = total_idxs;
        u32 lod0_verts = total_verts;

        /* Runtime LOD: simplified levels per unique mesh, then node x level
         * cmd / index totals. Over MEGA_MAX_CMDS (or u32 index overflow) the
         * bake falls back to LOD0 only. BREAK_LOD=0 skips all of it. */
        LodMeshLevels *lod_levels = NULL;
        if (mega_lod_enabled && mega_sizes_ok && mesh_cmd_count > 0 &&
            mesh_cmd_count <= MEGA_MAX_CMDS) {
            lod_levels = mega_lod_generate(render.device, &scene);
            if (lod_levels) {
                u64 cmds_all = 0, idx_all = 0, verts_all = total_verts;
                for (u32 ni = 0; ni < scene.node_count; ni++) {
                    SceneNode *nd = &scene.nodes[ni];
                    if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene.mesh_count) continue;
                    Mesh *m = &scene.meshes[nd->mesh_index];
                    if (m->vertex_count == 0 || m->index_count == 0) continue;
                    const LodMeshLevels *ml = &lod_levels[nd->mesh_index];
                    u32 lc = ml->level_count ? ml->level_count : 1u;
                    cmds_all += lc;
                    idx_all += m->index_count;
                    for (u32 l = 1; l < lc; l++) {
                        idx_all += ml->index_count[l];
                        if (ml->authored && m->authored_lod[l - 1u] < scene.mesh_count)
                            verts_all += scene.meshes[m->authored_lod[l - 1u]].vertex_count;
                    }
                }
                if (cmds_all > MEGA_MAX_CMDS || idx_all > UINT32_MAX || verts_all > UINT32_MAX) {
                    LOG_WARN("LOD: %llu cmds / %llu indices exceed the mega limits (%u cmds); baking LOD0 only",
                             (unsigned long long)cmds_all, (unsigned long long)idx_all, MEGA_MAX_CMDS);
                    for (u32 mi = 0; mi < scene.mesh_count; mi++) lod_mesh_levels_free(&lod_levels[mi]);
                    free(lod_levels);
                    lod_levels = NULL;
                } else {
                    mesh_cmd_count = (u32)cmds_all;
                    total_idxs = (u32)idx_all;
                    total_verts = (u32)verts_all;
                }
            }
        }

        if (mega_sizes_ok && mesh_cmd_count > 0 && mesh_cmd_count <= MEGA_MAX_CMDS) {
            bool lod_tables_ok = mega_lod_alloc(&g_mega_lod, mega_node_count, mesh_cmd_count);
            if (!lod_tables_ok && lod_levels) {
                LOG_WARN("LOD: table alloc failed; baking LOD0 only");
                for (u32 mi = 0; mi < scene.mesh_count; mi++) lod_mesh_levels_free(&lod_levels[mi]);
                free(lod_levels);
                lod_levels = NULL;
                mesh_cmd_count = mega_node_count;
                total_idxs = lod0_idxs;
                total_verts = lod0_verts;
            }
            /* Single alloc: vdata + idata + cmds */
            usize v_bytes = (usize)total_verts * sizeof(MegaVert);
            usize i_off   = (v_bytes + 3u) & ~(usize)3u;
            usize i_bytes = (usize)total_idxs * sizeof(u32);
            usize c_off   = (i_off + i_bytes + 3u) & ~(usize)3u;
            usize c_bytes = (usize)mesh_cmd_count * sizeof(DrawIndexedIndirectCmd);
            usize block_bytes = c_off + c_bytes;
            if (v_bytes / sizeof(MegaVert) != (usize)total_verts ||
                i_bytes / sizeof(u32) != (usize)total_idxs ||
                block_bytes < c_off) {
                LOG_WARN("MegaBuffer: vertex/index totals overflow; mega GPU path disabled");
            } else {
            u8 *mega_block = (u8 *)malloc(block_bytes);
            if (!mega_block) { LOG_FATAL("OOM mega_block"); return 1; }
            MegaVert *vdata = (MegaVert *)mega_block;
            u32      *idata = (u32 *)(mega_block + i_off);
            DrawIndexedIndirectCmd *cmds = (DrawIndexedIndirectCmd *)(mega_block + c_off);
            u32 voff = 0, ioff = 0, cidx = 0, bnode = 0;

            for (u32 ni = 0; ni < scene.node_count; ni++) {
                SceneNode *nd = &scene.nodes[ni];
                if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene.mesh_count) continue;
                Mesh *m = &scene.meshes[nd->mesh_index];
                if (m->vertex_count == 0 || m->index_count == 0) continue;
                u32 vc = m->vertex_count;
                u32 vbase = voff;

                /* R186: Read DEVICE_LOCAL mesh via staging (map fails on dGPU). */
                usize sv_bytes = (usize)vc * sizeof(MegaVert);
                usize si_bytes = (usize)m->index_count * sizeof(u32);
                if (sv_bytes / sizeof(MegaVert) != (usize)vc ||
                    si_bytes / sizeof(u32) != (usize)m->index_count) {
                    LOG_WARN("Mega: mesh %u staging size overflow; aborting mega bake",
                             nd->mesh_index);
                    free(mega_block);
                    mega_block = NULL;
                    break;
                }
                MegaVert *src_v = (MegaVert *)malloc(sv_bytes);
                u32 *src_i = (u32 *)malloc(si_bytes);
                if (!src_v || !src_i ||
                    !rhi_buffer_read(render.device, m->vertex_buf, src_v, 0, sv_bytes) ||
                    !rhi_buffer_read(render.device, m->index_buf, src_i, 0, si_bytes)) {
                    LOG_WARN("Mega: failed to read mesh %u; aborting mega bake", nd->mesh_index);
                    free(src_v); free(src_i); free(mega_block);
                    mega_block = NULL;
                    break;
                }
                {
                    Mat4 *wt = &nd->world_transform;
                    for (u32 vi = 0; vi < vc; vi++) {
                        f32 px = src_v[vi].pos[0], py = src_v[vi].pos[1], pz = src_v[vi].pos[2];
                        vdata[voff+vi].pos[0] = wt->e[0][0]*px + wt->e[1][0]*py + wt->e[2][0]*pz + wt->e[3][0];
                        vdata[voff+vi].pos[1] = wt->e[0][1]*px + wt->e[1][1]*py + wt->e[2][1]*pz + wt->e[3][1];
                        vdata[voff+vi].pos[2] = wt->e[0][2]*px + wt->e[1][2]*py + wt->e[2][2]*pz + wt->e[3][2];
                        f32 nx = src_v[vi].nrm[0], ny = src_v[vi].nrm[1], nz = src_v[vi].nrm[2];
                        vdata[voff+vi].nrm[0] = wt->e[0][0]*nx + wt->e[1][0]*ny + wt->e[2][0]*nz;
                        vdata[voff+vi].nrm[1] = wt->e[0][1]*nx + wt->e[1][1]*ny + wt->e[2][1]*nz;
                        vdata[voff+vi].nrm[2] = wt->e[0][2]*nx + wt->e[1][2]*ny + wt->e[2][2]*nz;
                        vdata[voff+vi].uv[0] = src_v[vi].uv[0];
                        vdata[voff+vi].uv[1] = src_v[vi].uv[1];
                    }
                }
                for (u32 ii = 0; ii < m->index_count; ii++)
                    idata[ioff + ii] = src_i[ii] + vbase;
                free(src_v);
                free(src_i);
                voff += vc;

                /* One indirect draw command per (node, LOD level). Simplified
                 * levels index the node's LOD0 vertices (shared); authored
                 * MSFT_lod levels append their own vertices after them, so a
                 * node's vertices are [vbase, voff) and every cmd keeps
                 * vertex_offset 0 with absolute indices (R687). */
                const LodMeshLevels *ml = lod_levels ? &lod_levels[nd->mesh_index] : NULL;
                u32 lc = (ml && ml->level_count > 1u) ? ml->level_count : 1u;
                f32 node_scale = 1.0f;
                if (lc > 1u) {
                    const Mat4 *wt = &nd->world_transform;
                    f32 sx = sqrtf(wt->e[0][0]*wt->e[0][0] + wt->e[0][1]*wt->e[0][1] + wt->e[0][2]*wt->e[0][2]);
                    f32 sy = sqrtf(wt->e[1][0]*wt->e[1][0] + wt->e[1][1]*wt->e[1][1] + wt->e[1][2]*wt->e[1][2]);
                    f32 sz = sqrtf(wt->e[2][0]*wt->e[2][0] + wt->e[2][1]*wt->e[2][1] + wt->e[2][2]*wt->e[2][2]);
                    node_scale = fmaxf(sx, fmaxf(sy, sz));
                }
                if (lod_tables_ok) {
                    g_mega_lod.node_scene[bnode] = ni;
                    g_mega_lod.node_cmd_base[bnode] = cidx;
                    g_mega_lod.node_level_count[bnode] = (u8)lc;
                    g_mega_lod.node_vbase[bnode] = vbase;
                    g_mega_lod.node_vcount[bnode] = vc;
                }
                for (u32 l = 0; l < lc; l++) {
                    u32 lic = m->index_count, level_vbase = vbase, level_vcount = vc;
                    if (l > 0u) {
                        lic = ml->index_count[l];
                        if (ml->authored) {
                            const Mesh *alt = &scene.meshes[m->authored_lod[l - 1u]];
                            u32 avc = alt->vertex_count;
                            MegaVert *av = (MegaVert *)malloc((usize)avc * sizeof(MegaVert));
                            if (!av || !rhi_buffer_read(render.device, alt->vertex_buf, av, 0,
                                                        (usize)avc * sizeof(MegaVert))) {
                                free(av); free(mega_block); mega_block = NULL;
                                LOG_WARN("Mega: failed to read authored LOD mesh %u", m->authored_lod[l - 1u]);
                                break;
                            }
                            const Mat4 *wt = &nd->world_transform;
                            for (u32 vi = 0; vi < avc; vi++) {
                                f32 px = av[vi].pos[0], py = av[vi].pos[1], pz = av[vi].pos[2];
                                vdata[voff+vi].pos[0] = wt->e[0][0]*px + wt->e[1][0]*py + wt->e[2][0]*pz + wt->e[3][0];
                                vdata[voff+vi].pos[1] = wt->e[0][1]*px + wt->e[1][1]*py + wt->e[2][1]*pz + wt->e[3][1];
                                vdata[voff+vi].pos[2] = wt->e[0][2]*px + wt->e[1][2]*py + wt->e[2][2]*pz + wt->e[3][2];
                                f32 nx = av[vi].nrm[0], ny = av[vi].nrm[1], nz = av[vi].nrm[2];
                                vdata[voff+vi].nrm[0] = wt->e[0][0]*nx + wt->e[1][0]*ny + wt->e[2][0]*nz;
                                vdata[voff+vi].nrm[1] = wt->e[0][1]*nx + wt->e[1][1]*ny + wt->e[2][1]*nz;
                                vdata[voff+vi].nrm[2] = wt->e[0][2]*nx + wt->e[1][2]*ny + wt->e[2][2]*nz;
                                vdata[voff+vi].uv[0] = av[vi].uv[0]; vdata[voff+vi].uv[1] = av[vi].uv[1];
                            }
                            free(av);
                            level_vbase = voff;
                            level_vcount = avc;
                            voff += avc;
                        }
                        const u32 *li = ml->indices[l];
                        for (u32 ii = 0; ii < lic; ii++)
                            idata[ioff + ii] = li[ii] + level_vbase;
                    }
                    cmds[cidx].index_count    = lic;
                    cmds[cidx].instance_count = 1;
                    cmds[cidx].first_index    = ioff;
                    cmds[cidx].vertex_offset  = 0; /* absolute mega indices, R687 */
                    cmds[cidx].first_instance = 0;
                    mega_buf.cmd_node_index[cidx] = ni;
                    if (lod_tables_ok) {
                        usize ek = (usize)bnode * MEGA_LOD_LEVELS + l;
                        g_mega_lod.node_err[ek] = (l > 0u) ? ml->rel_error[l] * ml->scale * node_scale : 0.0f;
                        g_mega_lod.node_tris[ek] = lic / 3u;
                        g_mega_lod.cmd_node[cidx] = bnode;
                        g_mega_lod.cmd_level[cidx] = (u8)l;
                        g_mega_lod.cmd_vbase[cidx] = level_vbase;
                        g_mega_lod.cmd_vcount[cidx] = level_vcount;
                        g_mega_lod.selected[cidx] = (l == 0u) ? 1u : 0u;
                        u32 sl0 = mega_lod_shadow_bias < lc - 1u ? mega_lod_shadow_bias : lc - 1u;
                        g_mega_lod.shadow_selected[cidx] = (l == sl0) ? 1u : 0u;
                        if (l == 0u) g_mega_lod.node_shadow_level[bnode] = (u8)sl0;
                    }
                    ioff += lic;
                    cidx++;
                }
                if (!mega_block) break;
                bnode++;
            }

            if (!mega_block) {
                /* Bake aborted — leave mega_buf.valid false. */
            } else {
            /* Create combined GPU buffers */
            RHIBufferDesc vd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                                 .size  = total_verts * sizeof(MegaVert),
                                 .initial_data = vdata };
            mega_buf.vbo = rhi_buffer_create(render.device, &vd);

            RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                                 .size  = total_idxs * sizeof(u32),
                                 .initial_data = idata };
            mega_buf.ibo = rhi_buffer_create(render.device, &id);

            /* R357: valid must mean bindable geometry — otherwise shadow/forward
             * still bind VBO/IBO under mega_buf.valid && gpu_indirect_enabled. */
            bool mega_geom_ok = rhi_handle_valid(mega_buf.vbo) && rhi_handle_valid(mega_buf.ibo);
            if (!mega_geom_ok) {
                LOG_WARN("MegaBuffer: VBO/IBO creation failed; mega GPU path disabled");
                if (rhi_handle_valid(mega_buf.vbo)) {
                    rhi_buffer_destroy(render.device, mega_buf.vbo);
                    mega_buf.vbo = RHI_HANDLE_NULL;
                }
                if (rhi_handle_valid(mega_buf.ibo)) {
                    rhi_buffer_destroy(render.device, mega_buf.ibo);
                    mega_buf.ibo = RHI_HANDLE_NULL;
                }
            }

            /* Initialize indirect draw system */
            /* R356: do not force gpu_indirect_enabled when init fails — compact/execute
             * no-op with count=0 would drop mega shadow draws while still bumping draw_calls. */
            bool indirect_ok = false;
            bool gpucull_ok = false;
            if (mega_geom_ok) {
                indirect_ok = indirect_draw_init(&indirect_sys, render.device, mesh_cmd_count);
                if (indirect_ok) {
                    indirect_draw_upload(&indirect_sys, render.device, cmds, mesh_cmd_count);
                } else {
                    LOG_WARN("IndirectDraw: init failed; mega GPU indirect disabled");
                }

                gpucull_ok = gpucull_init(&gpucull_sys, render.device);
                if (!gpucull_ok) {
                    LOG_WARN("GPUCull: init failed; GPU frustum cull toggle disabled");
                } else {
                    gpucull_init_unified(&gpucull_sys, render.device);
                }
            }

            mega_buf.draw_cmd_count    = mesh_cmd_count;
            mega_buf.total_index_count = total_idxs;
            mega_buf.lod0_index_count  = lod0_idxs;
            mega_buf.direct_cmds = (DrawIndexedIndirectCmd *)malloc((usize)mesh_cmd_count * sizeof(cmds[0]));
            mega_buf.direct_ready = mega_buf.direct_cmds != NULL;
            if (mega_buf.direct_ready)
                memcpy(mega_buf.direct_cmds, cmds, mesh_cmd_count * sizeof(cmds[0]));
            else
                LOG_WARN("MegaBuffer: direct shadow cmd table alloc failed; direct shadow path off");
            mega_buf.valid = mega_geom_ok;
            gpu_indirect_enabled = mega_geom_ok && indirect_ok;
            gpucull_enabled = mega_geom_ok && gpucull_ok;

            /* Build per-material groups for G-Buffer/forward batched indirect draw */
            memset(mega_buf.cmd_mat_group, -1, sizeof(mega_buf.cmd_mat_group));
            mega_buf.mat_group_count = 0;
            {
                u32 gcmd = 0;
                for (u32 ni = 0; ni < scene.node_count; ni++) {
                    SceneNode *nd = &scene.nodes[ni];
                    if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene.mesh_count) continue;
                    Mesh *m = &scene.meshes[nd->mesh_index];
                    if (m->vertex_count == 0 || m->index_count == 0) continue;
                    /* Every LOD level of a node joins the node's material group. */
                    const LodMeshLevels *gml = lod_levels ? &lod_levels[nd->mesh_index] : NULL;
                    u32 glc = (gml && gml->level_count > 1u) ? gml->level_count : 1u;

                    u32 mat_idx = nd->material_idx;
                    /* Find existing group or create new one */
                    u32 g;
                    for (g = 0; g < mega_buf.mat_group_count; g++) {
                        if (mega_buf.mat_indices[g] == mat_idx) break;
                    }
                    if (g == mega_buf.mat_group_count && g < MEGA_MAX_MAT_GROUPS) {
                        mega_buf.mat_indices[g] = mat_idx;
                        mega_buf.mat_group_count++;
                    }
                    for (u32 l = 0; l < glc; l++) {
                        mega_buf.cmd_mat_group[gcmd] = (i32)g;
                        gcmd++;
                    }
                }

                /* R75-2: Build inverse index (group→cmd list) in O(N) — replaces
                 * O(N×G) linear scans in mega_mat_groups_draw/indirect and here.
                 * R76-1: Bounds-check group index — when >64 materials exist,
                 * cmd_mat_group[ci] can be >= mat_group_count (overflow cmds
                 * that couldn't create a new group). Skip those to avoid
                 * stack buffer overflow on group_counts/fill_pos. */
                {
                    u32 group_counts[MEGA_MAX_MAT_GROUPS] = {0};
                    for (u32 ci = 0; ci < gcmd; ci++) {
                        u32 g = (u32)mega_buf.cmd_mat_group[ci];
                        if (g < mega_buf.mat_group_count) group_counts[g]++;
                    }
                    mega_buf.group_cmd_offsets[0] = 0;
                    for (u32 g = 0; g < mega_buf.mat_group_count; g++)
                        mega_buf.group_cmd_offsets[g + 1] = mega_buf.group_cmd_offsets[g] + group_counts[g];
                    u32 fill_pos[MEGA_MAX_MAT_GROUPS] = {0};
                    for (u32 ci = 0; ci < gcmd; ci++) {
                        u32 g = (u32)mega_buf.cmd_mat_group[ci];
                        if (g >= mega_buf.mat_group_count) continue;
                        mega_buf.group_cmd_list[mega_buf.group_cmd_offsets[g] + fill_pos[g]++] = ci;
                    }
                }

                /* R437: ONE merged IndirectDrawSystem for all material groups.
                 * Cmds are uploaded in group_cmd_list (group-sorted) order with
                 * per-group sizes; group_cmd_offsets doubles as the capacity
                 * interval layout the compact shader scatters into. Replaces
                 * the old per-group systems (G compacts -> 1 per pass). */
                DrawIndexedIndirectCmd *gcmds_scratch = malloc((usize)mesh_cmd_count * sizeof(DrawIndexedIndirectCmd));
                if (!gcmds_scratch) { LOG_FATAL("OOM gcmds_scratch"); free(mega_block); return 1; }
                {
                    u32 group_sizes[MEGA_MAX_MAT_GROUPS] = {0};
                    for (u32 g = 0; g < mega_buf.mat_group_count; g++)
                        group_sizes[g] = mega_buf.group_cmd_offsets[g + 1] - mega_buf.group_cmd_offsets[g];
                    u32 total_grouped = mega_buf.group_cmd_offsets[mega_buf.mat_group_count];
                    for (u32 ci = 0; ci < total_grouped; ci++)
                        gcmds_scratch[ci] = cmds[mega_buf.group_cmd_list[ci]];
                    /* R357: skip upload when init fails — avoid silent empty mat batches. */
                    mega_buf.group_system_ready =
                        mega_buf.mat_group_count > 0 && total_grouped > 0 &&
                        indirect_draw_init_grouped(&mega_buf.group_system, render.device,
                                                   total_grouped, mega_buf.mat_group_count);
                    if (mega_buf.group_system_ready) {
                        indirect_draw_upload_grouped(&mega_buf.group_system, render.device,
                                                     gcmds_scratch, group_sizes,
                                                     mega_buf.mat_group_count);
                    } else {
                        LOG_WARN("MegaBuffer: merged group indirect init failed");
                    }
                }
                free(gcmds_scratch);

                LOG_INFO("MegaBuffer: %u material groups", mega_buf.mat_group_count);

                /* R441: material texture-array set + ungrouped single-execute
                 * system. first_instance was 0 for the shadow path upload above
                 * (depth shaders ignore it); here the cmds get their array
                 * layer before the array system uploads them. The grouped
                 * upload above already happened with first_instance=0 — the
                 * R437 fallback path never reads it. */
                mega_buf.array_system_ready = false;
                mega_buf.mats.ready = false;
                /* R637: the array path carries each draw's texture layer in
                 * first_instance. A backend that cannot deliver it to the
                 * shader would shade every mesh with layer 0, silently, so
                 * keep the R437 per-group path there. */
                if (mat_indirect_enabled && !render.caps.indirect_first_instance_supported) {
                    LOG_WARN("MatArray: disabled (backend drops the indirect first_instance the layer rides in)");
                } else if (mat_indirect_enabled && mega_buf.mat_group_count > 0 &&
                    rhi_handle_valid(render.arr_pipeline)) {
                    if (hotreload_tex_ready) {
                        /* Texture hot reload replaces texture handles at
                         * runtime; the baked array layers would go stale.
                         * Simple + reliable: keep the R437 path then. */
                        LOG_WARN("MatArray: disabled (BREAK_HOTRELOAD_TEX replaces texture handles)");
                    } else {
                        u32 group_layer[MEGA_MAX_MAT_GROUPS];
                        if (mat_array_set_build(&mega_buf.mats, render.device, &scene,
                                                mega_buf.mat_indices,
                                                mega_buf.mat_group_count, group_layer)) {
                            for (u32 ci = 0; ci < mesh_cmd_count; ci++) {
                                i32 mg = mega_buf.cmd_mat_group[ci];
                                cmds[ci].first_instance =
                                    (mg >= 0 && (u32)mg < mega_buf.mat_group_count)
                                        ? group_layer[mg] : 0u;
                            }
                            mega_buf.array_system_ready =
                                indirect_draw_init(&mega_buf.array_system, render.device,
                                                   mesh_cmd_count);
                            if (mega_buf.array_system_ready) {
                                indirect_draw_upload(&mega_buf.array_system, render.device,
                                                     cmds, mesh_cmd_count);
                                /* R580/R581/R582: hand the baked per-layer
                                 * factor + emissive tables to the deferred
                                 * G-Buffer path (no-op when the deferred
                                 * system is uninitialized). */
                                deferred_set_gbuffer_factor_array(&render.deferred,
                                    &mega_buf.mats.mat_factors[0][0], mega_buf.mats.layers);
                                deferred_set_gbuffer_emissive_array(&render.deferred,
                                    &mega_buf.mats.emissive_factors[0][0], mega_buf.mats.layers);
                            } else {
                                LOG_WARN("MatArray: array indirect system init failed");
                                /* R442: all arrays go — ready is shared. */
                                rhi_texture_destroy(render.device, mega_buf.mats.albedo_array);
                                rhi_texture_destroy(render.device, mega_buf.mats.mr_array);
                                rhi_texture_destroy(render.device, mega_buf.mats.emissive_array);
                                rhi_texture_destroy(render.device, mega_buf.mats.occlusion_array);
                                mega_buf.mats.albedo_array    = RHI_HANDLE_NULL;
                                mega_buf.mats.mr_array        = RHI_HANDLE_NULL;
                                mega_buf.mats.emissive_array  = RHI_HANDLE_NULL;
                                mega_buf.mats.occlusion_array = RHI_HANDLE_NULL;
                                mega_buf.mats.ready = false;
                            }
                        }
                    }
                }
            }

            /* Canonical CPU commands retain the final material layers; per-frame
             * fade uploads add high bits without mutating this shadow-safe base. */
            if (mega_buf.direct_ready)
                memcpy(mega_buf.direct_cmds, cmds, mesh_cmd_count * sizeof(cmds[0]));

            /* Precompute per-node bounding sphere cache for fast visibility tests */
            mega_buf.sphere_count = 0;
            for (u32 ni = 0; ni < scene.node_count && ni < 16384; ni++) {
                SceneNode *nd = &scene.nodes[ni];
                if (!nd->has_mesh || nd->skinned || nd->mesh_index >= scene.mesh_count) {
                    mega_buf.node_spheres[ni].r = -1.0f;  /* invalid = skip */
                    continue;
                }
                Mesh *m = &scene.meshes[nd->mesh_index];
                if (m->vertex_count == 0 || m->index_count == 0) {
                    mega_buf.node_spheres[ni].r = -1.0f;
                    continue;
                }
                /* R428: match the CPU fallback (transforms all 8 AABB corners).
                 * Old code used translation-only center and half the LOCAL AABB
                 * diagonal, ignoring node scale and off-center mesh pivots, so
                 * GPU cull / vis_task_fn / LOD disagreed with the CPU path.
                 * center = world_transform * local AABB center;
                 * radius = half local diagonal * max basis-column length. */
                Vec3 ext = vec3_sub(m->aabb_max, m->aabb_min);
                Vec3 ctr = vec3_scale(vec3_add(m->aabb_min, m->aabb_max), 0.5f);
                const Mat4 *wt = &nd->world_transform;
                f32 sx = sqrtf(wt->e[0][0]*wt->e[0][0] + wt->e[0][1]*wt->e[0][1] + wt->e[0][2]*wt->e[0][2]);
                f32 sy = sqrtf(wt->e[1][0]*wt->e[1][0] + wt->e[1][1]*wt->e[1][1] + wt->e[1][2]*wt->e[1][2]);
                f32 sz = sqrtf(wt->e[2][0]*wt->e[2][0] + wt->e[2][1]*wt->e[2][1] + wt->e[2][2]*wt->e[2][2]);
                f32 smax = fmaxf(sx, fmaxf(sy, sz));
                mega_buf.node_spheres[ni].cx = wt->e[0][0]*ctr.e[0] + wt->e[1][0]*ctr.e[1] + wt->e[2][0]*ctr.e[2] + wt->e[3][0];
                mega_buf.node_spheres[ni].cy = wt->e[0][1]*ctr.e[0] + wt->e[1][1]*ctr.e[1] + wt->e[2][1]*ctr.e[2] + wt->e[3][1];
                mega_buf.node_spheres[ni].cz = wt->e[0][2]*ctr.e[0] + wt->e[1][2]*ctr.e[1] + wt->e[2][2]*ctr.e[2] + wt->e[3][2];
                mega_buf.node_spheres[ni].r = vec3_len(ext) * 0.5f * smax;
                mega_buf.sphere_count++;
            }
            LOG_INFO("Sphere cache: %u valid nodes", mega_buf.sphere_count);

            /* R82-2/R82-4: Pre-compute occlusion AABBs + node map at init.
             * Scene data is static after load (local_transform never modified at runtime),
             * so world AABBs and node mapping are immutable. */
            g_occ_aabbs_count = 0;
            occ_rebuild_node_map(&scene);
            for (u32 ni = 0; ni < scene.node_count && g_occ_aabbs_count < OCCLUSION_MAX_OBJECTS; ni++) {
                SceneNode *nd = &scene.nodes[ni];
                if (!nd->has_mesh || nd->skinned) continue;
                if (nd->mesh_index >= scene.mesh_count) continue;
                Mesh *om = &scene.meshes[nd->mesh_index];
                Vec3 wmin = vec3(1e30f, 1e30f, 1e30f), wmax = vec3(-1e30f, -1e30f, -1e30f);
                for (int ci = 0; ci < 8; ci++) {
                    f32 lx = (ci & 1) ? om->aabb_max.e[0] : om->aabb_min.e[0];
                    f32 ly = (ci & 2) ? om->aabb_max.e[1] : om->aabb_min.e[1];
                    f32 lz = (ci & 4) ? om->aabb_max.e[2] : om->aabb_min.e[2];
                    f32 wx = nd->world_transform.e[0][0]*lx + nd->world_transform.e[1][0]*ly + nd->world_transform.e[2][0]*lz + nd->world_transform.e[3][0];
                    f32 wy = nd->world_transform.e[0][1]*lx + nd->world_transform.e[1][1]*ly + nd->world_transform.e[2][1]*lz + nd->world_transform.e[3][1];
                    f32 wz = nd->world_transform.e[0][2]*lx + nd->world_transform.e[1][2]*ly + nd->world_transform.e[2][2]*lz + nd->world_transform.e[3][2];
                    if (wx < wmin.e[0]) wmin.e[0] = wx;
                    if (wx > wmax.e[0]) wmax.e[0] = wx;
                    if (wy < wmin.e[1]) wmin.e[1] = wy;
                    if (wy > wmax.e[1]) wmax.e[1] = wy;
                    if (wz < wmin.e[2]) wmin.e[2] = wz;
                    if (wz > wmax.e[2]) wmax.e[2] = wz;
                }
                g_occ_aabbs[g_occ_aabbs_count].min = wmin;
                g_occ_aabbs[g_occ_aabbs_count].max = wmax;
                g_occ_aabbs_count++;
            }
            LOG_INFO("Occlusion: %u cached AABBs", g_occ_aabbs_count);
            /* R83-4: Upload AABBs once at init — data is static, no per-frame re-upload needed. */
            if (g_occ_aabbs_count > 0)
                occlusion_cull_upload_aabbs(&occ_sys, g_occ_aabbs, g_occ_aabbs_count);

            if (gpucull_sys.unified_ready)
                mega_upload_unified_cull(&gpucull_sys, cmds, mega_buf.cmd_node_index,
                                         mega_buf.node_spheres, mesh_cmd_count,
                                         unified_udc_buf, unified_uobj_buf);

            if (mega_buf.mat_group_count > 0u && gpucull_sys.unified_ready) {
                /* R357: only auto-enable unified paths when the merged mat-group
                 * IndirectDrawSystem is ready (R437: single system, was per-group). */
                if (mega_buf.group_system_ready) {
                    unified_shadow_enabled = true;
                    unified_forward_enabled = true;
                    unified_deferred_enabled = true;
                } else {
                    LOG_WARN("Unified mega paths disabled: merged mat-group indirect system not ready");
                }
            }

            if (lod_levels) {
                LOG_INFO("MegaBuffer: %u verts, %u indices, %u draw cmds (LOD: %u nodes, LOD0 %u indices)",
                         total_verts, total_idxs, mesh_cmd_count, mega_node_count, lod0_idxs);
            } else {
                LOG_INFO("MegaBuffer: %u verts, %u indices, %u draw cmds",
                         total_verts, total_idxs, mesh_cmd_count);
            }

            if (lod_tables_ok && mega_buf.valid) {
                mega_buf.lod = &g_mega_lod;
                u32 multi = 0, lvl_nodes[MEGA_LOD_LEVELS] = {0};
                u64 lvl_tris[MEGA_LOD_LEVELS] = {0};
                for (u32 b = 0; b < g_mega_lod.node_count; b++) {
                    u32 lc = g_mega_lod.node_level_count[b];
                    if (lc > 1u) multi++;
                    for (u32 l = 0; l < lc; l++) {
                        lvl_nodes[l]++;
                        lvl_tris[l] += g_mega_lod.node_tris[(usize)b * MEGA_LOD_LEVELS + l];
                    }
                }
                g_mega_lod.active = mega_lod_enabled && multi > 0u;
                if (!mega_lod_enabled)
                    LOG_INFO("LOD: off (BREAK_LOD=0) -- LOD0 only, %u cmds", mesh_cmd_count);
                else
                    LOG_INFO("LOD: %s -- %u/%u nodes with levels; nodes per level %u/%u/%u, tris per level %llu/%llu/%llu; "
                             "pixel_error=%.2f shadow_bias=%u",
                             g_mega_lod.active ? "on" : "on (no mesh simplified; inactive)",
                             multi, g_mega_lod.node_count, lvl_nodes[0], lvl_nodes[1], lvl_nodes[2],
                             (unsigned long long)lvl_tris[0], (unsigned long long)lvl_tris[1],
                             (unsigned long long)lvl_tris[2], mega_lod_pixel_error, mega_lod_shadow_bias);
                if (mega_lod_selftest) {
                    char lerr[256] = {0};
                    bool ok = lod_bake_validate_ex((const u32 *)cmds, mesh_cmd_count, idata, total_idxs,
                                                   total_verts, g_mega_lod.node_cmd_base,
                                                   g_mega_lod.node_level_count, g_mega_lod.node_vbase,
                                                   g_mega_lod.node_vcount, g_mega_lod.node_count,
                                                   g_mega_lod.cmd_node, g_mega_lod.cmd_level,
                                                   g_mega_lod.cmd_vbase, g_mega_lod.cmd_vcount,
                                                   lerr, sizeof(lerr));
                    /* cmd_node_index (cmd -> scene node) must agree with the dense tables. */
                    for (u32 ci = 0; ok && ci < mesh_cmd_count; ci++) {
                        if (mega_buf.cmd_node_index[ci] != g_mega_lod.node_scene[g_mega_lod.cmd_node[ci]]) {
                            snprintf(lerr, sizeof(lerr), "cmd %u cmd_node_index %u != node_scene %u", ci,
                                     mega_buf.cmd_node_index[ci], g_mega_lod.node_scene[g_mega_lod.cmd_node[ci]]);
                            ok = false;
                        }
                        i32 mg = mega_buf.cmd_mat_group[ci];
                        u32 b0 = g_mega_lod.node_cmd_base[g_mega_lod.cmd_node[ci]];
                        if (ok && mg != mega_buf.cmd_mat_group[b0]) {
                            snprintf(lerr, sizeof(lerr), "cmd %u material group %d != its LOD0 group %d",
                                     ci, mg, mega_buf.cmd_mat_group[b0]);
                            ok = false;
                        }
                    }
                    if (ok) LOG_INFO("LOD_SELFTEST: PASS (%u cmds, %u nodes, %u indices, %u verts)",
                                     mesh_cmd_count, g_mega_lod.node_count, total_idxs, total_verts);
                    else    LOG_ERROR("LOD_SELFTEST: FAIL: %s", lerr);
                }
            }

            free(mega_block); /* single free: vdata + idata + cmds */
            } /* else mega bake succeeded */
            } /* R408: overflow-safe mega_block alloc */
        }
        /* Runtime ECS LOD (phase 2.1): reuses the mega levels computed above
         * for meshes the bake already simplified. */
        if (mega_lod_enabled)
            ecs_lod_setup(&g_ecs_lod, render.device, &scene, world, lod_levels, INSTANCE_DATA_CAP);
        if (mega_lod_enabled)
            skin_lod_setup(&g_skin_lod, render.device, &scene, skin_lod_fade_seconds(&render.caps));
        if (lod_levels) {
            for (u32 mi = 0; mi < scene.mesh_count; mi++) lod_mesh_levels_free(&lod_levels[mi]);
            free(lod_levels);
        }
    }

    /* Headless / CI smoke-test hooks (no effect unless env vars are set):
     *   BREAK_FRAMES=N   auto-exit after N frames
     *   BREAK_GPUCULL=1  start with GPU frustom culling enabled
     *   BREAK_CAM_SPIN=deg  scripted per-frame camera yaw increment (R446) */
    i64 auto_exit_frames = 0;
    { const char *e = getenv("BREAK_FRAMES");    if (e) auto_exit_frames = atoll(e); }
    /* Task 13: --frames N argv early-exit (consumer smoke on CI/SSH hosts;
     * last of BREAK_FRAMES/--frames wins). */
    for (int ai = 1; ai + 1 < argc; ++ai)
        if (strcmp(argv[ai], "--frames") == 0)
            auto_exit_frames = atoll(argv[ai + 1]);
    { const char *e = getenv("BREAK_BENCH_STATS");
      if (e) bench_stats_target = (u32)atoll(e); }
    /* FS2: BREAK_TOGGLE_FULLSCREEN_AT=f1,f2,... toggles the window mode at
     * those frames (ascending) and logs WINDOW_MODE_SWITCH for each. */
    WindowModeSwitchStats wm_stats;
    memset(&wm_stats, 0, sizeof(wm_stats));
    window_mode_stats_parse(&wm_stats, getenv("BREAK_TOGGLE_FULLSCREEN_AT"));
    if (bench_stats_target > 0u) {
        vsync_on = false;
        apply_frame_pacing(&engine, render.device, vsync_on, 0.0f); /* raw stats: no limiter */
    }
    /* R445: BREAK_SCREENSHOT=N saves one screenshot after frame N completes
     * (same readback path as F12). A bare/0 value falls back to the
     * BREAK_FRAMES exit frame. Independent of and composable with
     * BREAK_FRAMES. */
    /* R446: BREAK_SCREENSHOT extended to a comma-separated frame list
     * ("30,31,32") so one run can capture a burst of consecutive frames for
     * temporal-artifact measurement. A single value behaves as before; a
     * bare/0 value still falls back to the BREAK_FRAMES exit frame. */
    i64 screenshot_frames[64];
    int screenshot_count = 0;
    int screenshot_next = 0;
    { const char *e = getenv("BREAK_SCREENSHOT");
      if (e) {
          const char *p = e;
          while (*p && screenshot_count < 64) {
              i64 v = strtoll(p, (char **)&p, 10);
              if (v > 0) screenshot_frames[screenshot_count++] = v;
              if (*p == ',') p++; else break;
          }
          if (screenshot_count == 0 && auto_exit_frames > 0)
              screenshot_frames[screenshot_count++] = auto_exit_frames;
      } }
    /* FS3: BREAK_RESIZE_AT=frame:WxH[,frame:WxH...] forces the render size
     * (rw x rh) from that frame on, driving the need_rebuild block below
     * without a real window resize; each rebuild logs RESIZE_REBUILD. */
    struct { i64 frame; u32 w, h; } resize_at[16];
    int resize_at_count = 0;
    u32 resize_force_w = 0, resize_force_h = 0;
    { const char *e = getenv("BREAK_RESIZE_AT");
      if (e) {
          const char *p = e;
          while (*p && resize_at_count < 16) {
              char *end = NULL;
              i64 fr = strtoll(p, &end, 10);
              unsigned long rw_req = 0, rh_req = 0;
              if (end == p || *end != ':') break;
              p = end + 1;
              rw_req = strtoul(p, &end, 10);
              if (end == p || (*end != 'x' && *end != 'X')) break;
              p = end + 1;
              rh_req = strtoul(p, &end, 10);
              if (end == p) break;
              p = end;
              if (fr > 0 && rw_req > 0 && rh_req > 0 && rw_req <= 16384 && rh_req <= 16384) {
                  resize_at[resize_at_count].frame = fr;
                  resize_at[resize_at_count].w = (u32)rw_req;
                  resize_at[resize_at_count].h = (u32)rh_req;
                  resize_at_count++;
              }
              if (*p == ',') p++; else break;
          }
      } }
    /* R446: BREAK_INSPECT=N — preset the F3 inspector mode (1..10) for headless
     * intermediate-buffer captures (composes with BREAK_SCREENSHOT; the
     * inspector present path already has its own pre-present hook). */
    { const char *e = getenv("BREAK_INSPECT");
      if (e) { int v = atoi(e); if (v >= 1 && v <= 10) inspector_mode = v; } }
    { const char *e = getenv("BREAK_GPUCULL");
      if (e && atoi(e)) {
          /* R356: env must not enable cull when gpucull_init failed. */
          if (gpucull_sys.ready) gpucull_enabled = true;
          else LOG_WARN("BREAK_GPUCULL=1 ignored: GPUCull not ready");
      } }
    { const char *e = getenv("BREAK_UNIFIED_FORWARD");
      if (e && !atoi(e)) unified_forward_enabled = false;
      else if (e && atoi(e)) {
          /* R359: env must not enable when unified cull path is unavailable. */
          if (gpucull_sys.unified_ready) unified_forward_enabled = true;
          else LOG_WARN("BREAK_UNIFIED_FORWARD=1 ignored: unified GPUCull not ready");
      } }
    { const char *e = getenv("BREAK_UNIFIED_DEFERRED");
      if (e && !atoi(e)) unified_deferred_enabled = false;
      else if (e && atoi(e)) {
          if (gpucull_sys.unified_ready) unified_deferred_enabled = true;
          else LOG_WARN("BREAK_UNIFIED_DEFERRED=1 ignored: unified GPUCull not ready");
      } }
    { const char *e = getenv("BREAK_UNIFIED_SHADOW");
      if (e && !atoi(e)) unified_shadow_enabled = false;
      else if (e && atoi(e)) {
          if (gpucull_sys.unified_ready) unified_shadow_enabled = true;
          else LOG_WARN("BREAK_UNIFIED_SHADOW=1 ignored: unified GPUCull not ready");
      } }
    { const char *e = getenv("BREAK_OCCLUSION"); if (e && !atoi(e)) occ_cull_enabled = false; }
    { const char *e = getenv("BREAK_DRAW_BENCH"); if (e && atoi(e)) draw_bench_enabled = true; }
    if (gpucull_enabled) LOG_INFO("GPU Frustum Cull: on (default with mega-buffer)");
    if (unified_cull_enabled) LOG_INFO("Unified GPU Cull+Compact: on (shadow/point-shadow)");
    if (unified_forward_enabled) {
        const char *fw = getenv("BREAK_UNIFIED_FORWARD");
        LOG_INFO("Unified forward draw: on (%s)", fw ? "BREAK_UNIFIED_FORWARD=1" : "default mega-buffer");
    }
    if (unified_deferred_enabled) {
        const char *df = getenv("BREAK_UNIFIED_DEFERRED");
        LOG_INFO("Unified deferred draw: on (%s)", df ? "BREAK_UNIFIED_DEFERRED=1" : "default mega-buffer");
    }
    if (unified_shadow_enabled) {
        const char *sh = getenv("BREAK_UNIFIED_SHADOW");
        LOG_INFO("Unified shadow draw: on (%s)", sh ? "BREAK_UNIFIED_SHADOW=1" : "default mega-buffer");
    }
    { const char *e = getenv("BREAK_MEGA_DIRECT_SHADOW"); if (e && !atoi(e)) mega_direct_shadow_enabled = false; }
    if (mega_use_direct_shadow(&mega_buf))
        LOG_INFO("Shadow mega draw (CSM + point): direct, CPU sphere cull (%u cmds; BREAK_MEGA_DIRECT_SHADOW=0 for GPU cull)",
                 mega_buf.draw_cmd_count);
    if (occ_cull_enabled) LOG_INFO("Hi-Z Occlusion Cull: on (1-frame latency, opt-out BREAK_OCCLUSION=0)");
    /* R441: report the material-array single-execute path state at startup. */
    if (mat_indirect_enabled && mega_buf.array_system_ready && mega_buf.mats.ready) {
        const char *mi = getenv("BREAK_MAT_INDIRECT");
        LOG_INFO("Material indirect: on (%u array layers, %s)",
                 mega_buf.mats.layers, mi ? "BREAK_MAT_INDIRECT=1" : "default");
    } else if (!mat_indirect_enabled) {
        LOG_INFO("Material indirect: off (BREAK_MAT_INDIRECT=0) — R437 per-group path");
    }    if (draw_bench_enabled) LOG_INFO("DrawBench: on (BREAK_DRAW_BENCH=1, mega vs legacy draw est)");

    /* Pre-compute orbit light base angles and static colors (avoids 64 trig + 96 int ops per frame). */
    f32 orbit_cos[32], orbit_sin[32];
    f32 orbit_r[32], orbit_g[32], orbit_b[32];
    for (u32 i = 0; i < 32; i++) {
        f32 base = (f32)i * 6.283185f / 32.0f;
        orbit_cos[i] = cosf(base) * 8.0f;
        orbit_sin[i] = sinf(base) * 8.0f;
        orbit_r[i] = (f32)((i * 7919) % 256) / 256.0f;
        orbit_g[i] = (f32)((i * 6271) % 256) / 256.0f;
        orbit_b[i] = (f32)((i * 4253) % 256) / 256.0f;
    }

    /* Cached sun direction: only recompute when elevation/azimuth change (avoids 4 trig/normalize per frame). */
    f32 cached_sun_az = 1e9f, cached_sun_el = 1e9f;
    Vec3 cached_sun_dir = {{0.0f, 1.0f, 0.0f}};

    /* R445: draw counters persist across frames — declared inside the loop
     * they reset before the debug UI (which reads them at the top of the
     * frame) ever saw a nonzero value, so the HUD permanently showed
     * "Draws: 0 Tris: 0" even while the scene rendered. The per-frame reset
     * lives further below (before the shadow/scene passes accumulate). */
    u32 draw_calls = 0;
    u32 tri_count = 0;
    u32 culled_count = 0;

    while (engine_frame(&engine)) {
#if defined(ENGINE_PLATFORM_IOS)
        @autoreleasepool {
#endif
        arena_free_all(&frame_arena);
        if (bench_stats_target > 0u && bench_stats_count < 4096u &&
            engine.frame_count > BENCH_STATS_WARMUP)
            bench_stats_ms[bench_stats_count++] =
                (f32)(engine.raw_delta_time * 1000.0);
        window_mode_switch_frame(&wm_stats, engine.platform, engine.raw_delta_time * 1000.0);
        if (auto_exit_frames > 0 && (i64)engine.frame_count >= auto_exit_frames) break;
        while (wm_stats.next < wm_stats.frame_count &&
               wm_stats.frames[wm_stats.next] <= engine.frame_count) {
            if (wm_stats.frames[wm_stats.next++] == engine.frame_count)
                window_mode_switch(&wm_stats, engine.platform, engine.frame_count);
        }
        /* BREAK_TOGGLE_TITLE_BAR_AT=f1,f2,...: scripted title-bar toggles
         * (same as Alt+T), logged as TITLE_BAR_SWITCH. */
        {
            static u64 tb_frames[16];
            static u32 tb_count, tb_next;
            static bool tb_parsed;
            if (!tb_parsed) {
                const char *e = getenv("BREAK_TOGGLE_TITLE_BAR_AT");
                tb_parsed = true;
                while (e && *e && tb_count < 16u) {
                    char *end = NULL;
                    unsigned long long f = strtoull(e, &end, 10);
                    if (end == e) break;
                    tb_frames[tb_count++] = (u64)f;
                    e = (*end == ',') ? end + 1 : end;
                }
            }
            while (tb_next < tb_count && tb_frames[tb_next] <= engine.frame_count) {
                if (tb_frames[tb_next++] == engine.frame_count)
                    title_bar_toggle(engine.platform, engine.frame_count);
            }
        }
        profiler_begin_frame();

        if (bench_frames > 0) {
            bench_start += engine.delta_time;
            bench_frames--;
            if (bench_frames == 0) {
                f64 avg_ms = bench_start / 120.0 * 1000.0;
                LOG_INFO("Benchmark: avg %.2f ms (%.0f FPS) with all effects OFF", avg_ms, avg_ms > 0.0 ? 1000.0 / avg_ms : 0.0);
                taa_enabled = bench_saved.taa; fxaa_enabled = bench_saved.fxaa;
                /* R291: benchmark runs with effects off (TAA history frozen);
                 * restoring TAA must invalidate the stale history (see key-280
                 * toggle) so the first restored frame doesn't blend old texels. */
                if (taa_enabled) { taa.first_frame = true; combined_aa.first_frame = true; }
                mb_enabled = bench_saved.mb; dof_enabled = bench_saved.dof;
                ssr_enabled = bench_saved.ssr; ssgi_enabled = bench_saved.ssgi;
                cs_enabled = bench_saved.cs; vol_enabled = bench_saved.vol;
                lf_enabled = bench_saved.lf;
                /* R433: restore actual values + preset indices, not hardcoded
                 * 0.8f/0.5f (which are not even F7/F9 preset values). */
                postfx.bloom_strength = bench_saved.bloom_val;
                bloom_preset = bench_saved.bloom_preset_idx;
                god_rays_intensity = bench_saved.gr_val;
                gr_preset = bench_saved.gr_preset_idx;
                sss_enabled = bench_saved.sss; sharpen_enabled = bench_saved.sharpen;
                cg_enabled = bench_saved.cg; lensfx_enabled = bench_saved.lensfx;
                bench_result_show = 180;
            }
        }
        if (bench_result_show > 0) bench_result_show--;

        platform_get_drawable_size(engine.platform, &w, &h);
        platform_get_logical_size(engine.platform, &logical_w, &logical_h);

        /* F1: cycle render scale */
        if (input_key_pressed(platform_input(engine.platform), 271)) {
            render_scale_idx = (render_scale_idx + 1) % 4;
            render_scale = render_scale_options[render_scale_idx];
            LOG_INFO("Render scale: %.0f%% (%.2fx)", render_scale * 100.0f, render_scale);
        }

        if (input_key_pressed(platform_input(engine.platform), 272)) {
            debug_viz_mode = (debug_viz_mode + 1) % 5;
            const char *names[] = { "off", "depth", "normals", "AO", "cascades" };
            LOG_INFO("Debug viz: %s", names[debug_viz_mode]);
        }

        if (input_key_pressed(platform_input(engine.platform), 273)) {
            inspector_mode = (inspector_mode + 1) % 11;
            static const char *insp_names[] = {
                "off", "scene_color", "scene_depth", "ssao_raw", "ssao_blur",
                "taa_out", "fxaa_out", "dof_out", "bloom", "godrays", "sharpen_out"
            };
            LOG_INFO("Inspector: %s", insp_names[inspector_mode]);
        }

        /* F4: cycle tonemap mode (0=ACES, 1=AgX, 2=Khronos) */
        if (input_key_pressed(platform_input(engine.platform), 274)) {
            tonemap.mode = (tonemap.mode + 1) % 3;
            const char *tm_names[] = { "ACES", "AgX", "Khronos" };
            LOG_INFO("Tonemap: %s", tm_names[tonemap.mode]);
        }

        /* F6: cycle FXAA quality (low/med/high) */
        if (input_key_pressed(platform_input(engine.platform), 276)) {
            fxaa_preset = (fxaa_preset + 1) % 3;
            const char *qp_names[] = { "low", "medium", "high" };
            fxaa_sys.threshold = demo_fxaa_thresholds[fxaa_preset];
            LOG_INFO("FXAA quality: %s", qp_names[fxaa_preset]);
        }

        /* F7: cycle bloom intensity (off/low/med/high) */
        if (input_key_pressed(platform_input(engine.platform), 277)) {
            bloom_preset = (bloom_preset + 1) % 4;
            const char *bl_names[] = { "off", "low", "medium", "high" };
            postfx.bloom_strength = demo_bloom_strengths[bloom_preset];
            LOG_INFO("Bloom: %s (%.1f)", bl_names[bloom_preset], postfx.bloom_strength);
        }

        /* F8: cycle SSAO intensity (off/low/med/high) */
        if (input_key_pressed(platform_input(engine.platform), 278)) {
            ssao_preset = (ssao_preset + 1) % 4;
            const char *ao_names[] = { "off", "low", "medium", "high" };
            ssao.radius = demo_ssao_radii[ssao_preset];
            LOG_INFO("SSAO: %s (radius %.1f)", ao_names[ssao_preset], ssao.radius);
        }

        /* F9: cycle god rays intensity (off/low/med/high) */
        if (input_key_pressed(platform_input(engine.platform), 279)) {
            gr_preset = (gr_preset + 1) % 4;
            const float gr_vals[] = { 0.0f, 0.15f, 0.3f, 0.6f };
            const char *gr_names[] = { "off", "low", "medium", "high" };
            god_rays_intensity = gr_vals[gr_preset];
            LOG_INFO("God rays: %s (%.2f)", gr_names[gr_preset], god_rays_intensity);
        }

        if (input_key_pressed(platform_input(engine.platform), 280)) {
            taa_enabled = !taa_enabled;
            /* R291: re-enabling TAA must invalidate the history that was frozen
             * while TAA was off. While disabled, taa_resolve/combined_aa_apply
             * are skipped so history_fbo keeps the color from the frame TAA was
             * turned off, yet prev_view_proj keeps updating. Without resetting
             * first_frame, the first re-enabled frame reprojects using the
             * current n-1 VP but samples stale texels from that old frame and
             * blends ~90% of them (u_taa_blend), causing a ghost/flash. Setting
             * first_frame=true makes that frame take current color only, exactly
             * as taa_init does on resize. */
            if (taa_enabled) { taa.first_frame = true; combined_aa.first_frame = true; }
            LOG_INFO("TAA: %s", taa_enabled ? "on" : "off");
        }

        if (input_key_pressed(platform_input(engine.platform), 281)) {
            mb_enabled = !mb_enabled;
            LOG_INFO("Motion blur: %s", mb_enabled ? "on" : "off");
        }

        if (input_key_pressed(platform_input(engine.platform), 282)) {
            /* R445: extracted to demo_save_screenshot, shared with the
             * BREAK_SCREENSHOT env hook below.
             * R577: defer into the frame — legal only while acquired. */
            g_screenshot_pending = true;
        }

        /* Page_Up: export Chrome profiler trace (also set PROFILER_TRACE=1 on exit).
         * R360: was also bound to auto-exposure — that moved to CapsLock (294).
         * R362: skip when entity MoveY / custom-gravity also own PageUp. */
        if (input_key_pressed(platform_input(engine.platform), 283) &&
            selected_entity_id == 0 && physics_mode != 3) {
            export_profiler_chrome_trace(gpu_shadow_timer, gpu_forward_timer,
                                         gpu_scene_timer, gpu_postfx_timer,
                                         "profile_trace.json");
        }

        /* R362: PageDown also moves selected entity / custom gravity Y. */
        if (input_key_pressed(platform_input(engine.platform), 284) &&
            selected_entity_id == 0 && physics_mode != 3) {
            cine_enabled = !cine_enabled;
            LOG_INFO("Cinematic: %s", cine_enabled ? "on" : "off");
        }

        if (anim_blend_ready && scene.anim_clip_count > 0u &&
            input_key_pressed(platform_input(engine.platform), 290)) {
            u32 next = (anim_blend_clip_idx + 1u) % scene.anim_clip_count;
            anim_crossfade(&anim_blend, 0, next, 0.35f);
            anim_blend_clip_idx = next;
            LOG_INFO("Anim crossfade -> clip %u (%.1fs)",
                     next, scene.anim_clips[next].duration);
        }

        if (input_key_pressed(platform_input(engine.platform), 286)) {
            if (!gpu_indirect_enabled && !indirect_sys.ready) {
                LOG_WARN("GPU Indirect Draw: cannot enable (init failed)");
            } else {
                gpu_indirect_enabled = !gpu_indirect_enabled;
                LOG_INFO("GPU Indirect Draw: %s", gpu_indirect_enabled ? "on" : "off");
            }
        }

        if (input_key_pressed(platform_input(engine.platform), 287)) {
            if (!gpucull_enabled && !gpucull_sys.ready) {
                LOG_WARN("GPU Frustum Cull: cannot enable (init failed)");
            } else {
                gpucull_enabled = !gpucull_enabled;
                LOG_INFO("GPU Frustum Cull: %s", gpucull_enabled ? "on" : "off");
            }
        }

        if (input_key_pressed(platform_input(engine.platform), 285)) {
            effect_preset = (effect_preset + 1) % 4;
            const char *pnames[] = { "full", "balanced", "performance", "minimal" };
            switch (effect_preset) {
            case 0:
                render_scale = render_scale_options[1]; render_scale_idx = 1;
                ssao.radius = 0.5f; ssao_preset = 2;
                god_rays_intensity = 0.3f; gr_preset = 2;
                postfx.bloom_strength = 0.4f; bloom_preset = 2;
                taa_enabled = true; mb_enabled = true;
                fxaa_sys.threshold = 0.0312f; fxaa_preset = 1;
                cg_saturation = 1.1f; cg_contrast = 1.05f;
            dof_enabled = true; ssr_enabled = true; ssgi_enabled = true;
            cs_enabled = true; vol_enabled = true; lf_enabled = true;
            sharpen_enabled = true; sss_enabled = true; cg_enabled = true;
                lensfx_enabled = true; lens_ca = 0.003f; lens_vignette = 0.45f;
            lensfx_enabled = true; lens_ca = 0.003f; lens_vignette = 0.45f; lens_grain = 0.015f;
                break;
            case 1:
                render_scale = render_scale_options[1]; render_scale_idx = 1;
                ssao.radius = 0.3f; ssao_preset = 1;
                god_rays_intensity = 0.15f; gr_preset = 1;
                postfx.bloom_strength = 0.2f; bloom_preset = 1;
                taa_enabled = true; mb_enabled = false;
                fxaa_sys.threshold = 0.0312f; fxaa_preset = 1;
                cg_saturation = 1.05f; cg_contrast = 1.0f;
                dof_enabled = false; ssr_enabled = false; ssgi_enabled = false;
                cs_enabled = false; vol_enabled = false; lf_enabled = false;
                sharpen_enabled = true; sss_enabled = false; cg_enabled = false;
                lensfx_enabled = false;
                break;
            case 2:
                render_scale = render_scale_options[2]; render_scale_idx = 2;
                ssao.radius = 0.0f; ssao_preset = 0;
                god_rays_intensity = 0.0f; gr_preset = 0;
                postfx.bloom_strength = 0.0f; bloom_preset = 0;
                taa_enabled = true; mb_enabled = false;
                fxaa_sys.threshold = 0.0832f; fxaa_preset = 0;
                cg_saturation = 1.0f; cg_contrast = 1.0f;
                dof_enabled = false; ssr_enabled = false; ssgi_enabled = false;
                cs_enabled = false; vol_enabled = false; lf_enabled = false;
                sharpen_enabled = false; sss_enabled = false; cg_enabled = false;
                lensfx_enabled = false;
                break;
            case 3:
                render_scale = render_scale_options[3]; render_scale_idx = 3;
                ssao.radius = 0.0f; ssao_preset = 0;
                god_rays_intensity = 0.0f; gr_preset = 0;
                postfx.bloom_strength = 0.0f; bloom_preset = 0;
                taa_enabled = false; mb_enabled = false;
                fxaa_sys.threshold = 0.0832f; fxaa_preset = 0;
                cg_saturation = 1.0f; cg_contrast = 1.0f;
                dof_enabled = false; ssr_enabled = false; ssgi_enabled = false;
                cs_enabled = false; vol_enabled = false; lf_enabled = false;
                sharpen_enabled = false; sss_enabled = false; cg_enabled = false;
                lensfx_enabled = false;
                break;
            }
            LOG_INFO("Preset: %s", pnames[effect_preset]);
        }

        /* R360/R370: Pause (291) — align with Home "full" (was missing sharpen/SSS/CG/…). */
        if (input_key_pressed(platform_input(engine.platform), 291)) {
            effect_preset = 0;
            render_scale = render_scale_options[1]; render_scale_idx = 1;
            ssao.radius = 0.5f; ssao_preset = 2;
            god_rays_intensity = 0.3f; gr_preset = 2;
            postfx.bloom_strength = 0.4f; bloom_preset = 2;
            taa_enabled = true; mb_enabled = true;
            fxaa_sys.threshold = 0.0312f; fxaa_preset = 1;
            cg_saturation = 1.1f; cg_contrast = 1.05f;
            tonemap.exposure = 1.5f; tonemap.auto_exposure = true;
            debug_viz_mode = 0; tonemap.mode = 0;
            camera.move_speed = 3.0f; inspector_mode = 0; sun_azimuth = 1.03f; sun_elevation = 0.93f; wireframe_mode = false; fxaa_enabled = true; taa_enabled = true; shadow_bias = 0.002f; tod_cycle = false; terrain_follow = false;
            dof_enabled = true; ssr_enabled = true; ssgi_enabled = true;
            cs_enabled = true; vol_enabled = true; lf_enabled = true;
            sharpen_enabled = true; sss_enabled = true; cg_enabled = true;
            lensfx_enabled = true; lens_ca = 0.003f; lens_vignette = 0.45f; lens_grain = 0.015f;
            LOG_INFO("All effects reset to defaults");
        }

        /* R360: ScrollLock (292) — was Insert, which also toggled GPU Cull. */
        if (input_key_pressed(platform_input(engine.platform), 292)) {
            dof_enabled = !dof_enabled;
            LOG_INFO("DOF: %s", dof_enabled ? "on" : "off");
        }
        /* R361: Delete also destroys the selected entity — only toggle SSR when none. */
        if (input_key_pressed(platform_input(engine.platform), 288) && selected_entity_id == 0) {
            ssr_enabled = !ssr_enabled;
            LOG_INFO("SSR: %s", ssr_enabled ? "on" : "off");
        }
        /* R361: '[' also cycles camera mode — SSGI moved to Menu (295). */
        if (input_key_pressed(platform_input(engine.platform), 295)) {
            ssgi_enabled = !ssgi_enabled;
            LOG_INFO("SSGI: %s", ssgi_enabled ? "on" : "off");
        }
        /* R361: ']' also duplicates the selected entity — only toggle vol when none. */
        if (input_key_pressed(platform_input(engine.platform), 93) && selected_entity_id == 0) {
            vol_enabled = !vol_enabled;
            LOG_INFO("Volumetric: %s", vol_enabled ? "on" : "off");
        }
        /* R361: ';' also cycles terrain presets — contact shadow → KP_Add (299). */
        if (input_key_pressed(platform_input(engine.platform), 299)) {
            cs_enabled = !cs_enabled;
            LOG_INFO("Contact shadow: %s", cs_enabled ? "on" : "off");
        }
        /* R360: NumLock (293) — was '=' which also bumped tonemap exposure. */
        if (input_key_pressed(platform_input(engine.platform), 293)) {
            static u32 ws = 0; /* R433: hoisted so re-enable can reset the cycle */
            if (!rhi_handle_valid(water.pipeline)) {
                LOG_WARN("Water: cannot enable (init failed)");
            } else if (!water.enabled) {
                water.enabled = true;
                water.time_scale = 1.0f;
                ws = 0; /* R433: restart speed cycle from "normal" on re-enable */
                LOG_INFO("Water: on");
            } else {
                ws = (ws + 1) % 4;
                if (ws == 3) { water.enabled = false; LOG_INFO("Water: off"); }
                else {
                    static const f32 speeds[] = {0.25f, 1.0f, 3.0f};
                    static const char *sn[] = {"slow", "normal", "fast"};
                    water.time_scale = speeds[ws];
                    LOG_INFO("Water waves: %s (%.1fx)", sn[ws], water.time_scale);
                }
            }
        }
        /* R366: water level on Shift+- / Shift+= (bare +/- stay exposure).
         * Wayland cannot type bare '(' / ')' on US layouts after R365 cam-speed. */
        {
            InputState *w_inp = platform_input(engine.platform);
            if (input_key_down(w_inp, 289) && input_key_pressed(w_inp, (i32)'-')) {
                water.water_y -= 0.5f;
                LOG_INFO("Water level: %.1f", water.water_y);
            }
            if (input_key_down(w_inp, 289) && input_key_pressed(w_inp, (i32)'=')) {
                water.water_y += 0.5f;
                LOG_INFO("Water level: %.1f", water.water_y);
            }
        }
        /* R361: ''' also cycles particle rate — SSS → KP_Multiply (296). */
        if (input_key_pressed(platform_input(engine.platform), 296)) {
            sss_enabled = !sss_enabled;
            LOG_INFO("SSS: %s", sss_enabled ? "on" : "off");
        }
        /* R361: ',' also starts path recording — LF → KP_Divide (297). */
        if (input_key_pressed(platform_input(engine.platform), 297)) {
            lf_enabled = !lf_enabled;
            LOG_INFO("Lens flare: %s", lf_enabled ? "on" : "off");
        }
        /* R361: '.' also cycles time-of-day — sharpen → KP_Subtract (298). */
        if (input_key_pressed(platform_input(engine.platform), 298)) {
            sharpen_enabled = !sharpen_enabled;
            LOG_INFO("Sharpen: %s", sharpen_enabled ? "on" : "off");
        }
        /* R364: digits 1–8 are actions (explosion/magnet/…). CG/lens → KP_5..9 + Decimal. */
        {
            InputState *inp = platform_input(engine.platform);
            if (input_key_pressed(inp, 310)) { cg_temperature -= 0.05f; LOG_INFO("Temperature: %.2f", cg_temperature); }
            if (input_key_pressed(inp, 311)) { cg_temperature += 0.05f; LOG_INFO("Temperature: %.2f", cg_temperature); }
            if (input_key_pressed(inp, 312)) { cg_tint -= 0.05f; LOG_INFO("Tint: %.2f", cg_tint); }
            if (input_key_pressed(inp, 313)) { cg_tint += 0.05f; LOG_INFO("Tint: %.2f", cg_tint); }
            if (input_key_pressed(inp, 314)) { cg_enabled = !cg_enabled; LOG_INFO("Color grade: %s", cg_enabled ? "on" : "off"); }
            if (input_key_pressed(inp, 315)) {
                static i32 lens_cycle = 0;
                lens_cycle = (lens_cycle + 1) % 4;
                lensfx_enabled = (lens_cycle != 0);
                lens_ca = (lens_cycle >= 2) ? 0.002f : 0.0f;
                lens_vignette = (lens_cycle >= 3) ? 0.3f : 0.0f;
                static const char *ln[] = { "off", "lensfx", "lensfx+CA", "lensfx+CA+vig" };
                LOG_INFO("Lens: %s", ln[lens_cycle]);
            }
        }

        {
            InputState *inp = platform_input(engine.platform);
            /* R366: bare +/- exposure; Shift+/- is water level. */
            if (!input_key_down(inp, 289) && input_key_pressed(inp, '='))
                tonemap.exposure = fminf(tonemap.exposure + 0.2f, 8.0f);
            if (!input_key_down(inp, 289) && input_key_pressed(inp, '-'))
                tonemap.exposure = fmaxf(tonemap.exposure - 0.2f, 0.1f);
            /* R360: CapsLock (294) — was Page_Up, which also exports the profiler trace. */
            if (input_key_pressed(inp, 294)) {
                tonemap.auto_exposure = !tonemap.auto_exposure;
                LOG_INFO("Auto-exposure: %s", tonemap.auto_exposure ? "on" : "off");
            }
        }

        u64 wm_rebuild_t0 = time_microseconds();
        bool need_rebuild = false;
        if (w != frame_w || h != frame_h) {
            PlatformWsiSurface wsi_snapshot;
            if (platform_wsi_surface_query(engine.platform, &wsi_snapshot) &&
                wsi_snapshot.state == PLATFORM_WSI_RESIZED) {
                w = wsi_snapshot.drawable_width;
                h = wsi_snapshot.drawable_height;
            }
            if (w != dev_w || h != dev_h) {
                rhi_device_resize(render.device, w, h);
                dev_w = w;
                dev_h = h;
            }
            camera.aspect = (f32)w / (f32)(h > 0 ? h : 1); /* R142: guard h==0 */
            need_rebuild = true;
        }
        u32 new_rw = (u32)(w * render_scale); if (new_rw < 1) new_rw = 1;
        u32 new_rh = (u32)(h * render_scale); if (new_rh < 1) new_rh = 1;
        for (int ri = 0; ri < resize_at_count; ri++) {
            if (resize_at[ri].frame == (i64)engine.frame_count) {
                resize_force_w = resize_at[ri].w;
                resize_force_h = resize_at[ri].h;
                LOG_INFO("RESIZE_REQUEST frame=%llu rw=%u rh=%u",
                         (unsigned long long)engine.frame_count, resize_force_w, resize_force_h);
            }
        }
        if (resize_force_w > 0u) { new_rw = resize_force_w; new_rh = resize_force_h; }
        if (new_rw != rw || new_rh != rh) need_rebuild = true;

        /* FS3: coalesce size changes. A new size is only rebuilt once it is
         * still the requested size on the next frame; a change in between
         * (window drag, fullscreen toggle settling) replaces the pending
         * request, so only the final size is ever built. */
        if (need_rebuild) {
            bool same_request = rebuild_pending && pending_rw == new_rw &&
                                pending_rh == new_rh && pending_w == w && pending_h == h;
            if (!same_request) {
                if (rebuild_pending)
                    LOG_INFO("RESIZE_COALESCE frame=%llu drop=%ux%u keep=%ux%u",
                             (unsigned long long)engine.frame_count,
                             pending_rw, pending_rh, new_rw, new_rh);
                rebuild_pending = true;
                pending_rw = new_rw; pending_rh = new_rh;
                pending_w = w; pending_h = h;
                pending_frame = engine.frame_count;
                need_rebuild = false;
            } else if (engine.frame_count == pending_frame) {
                need_rebuild = false;
            }
        } else {
            rebuild_pending = false;
        }

        if (need_rebuild) {
            u64 rebuild_t0 = time_microseconds();
            u64 rebuild_t_post = rebuild_t0, rebuild_t_tail = rebuild_t0;
            u32 rebuild_fallbacks = 0;
            rebuild_pending = false;
            /* R362: create into temp first — never destroy the live FBO until the
             * replacement is valid, and do not commit rw/rh/frame_* on failure
             * (otherwise same-size rebuild never retries → permanent blank). */
            RHIOffscreenFBO new_scene = rhi_offscreen_fbo_create_fmt(
                render.device, new_rw, new_rh, RHI_FORMAT_R16G16B16A16_SFLOAT);
            RHIMRTFBO new_forward = rhi_mrt_fbo_create(render.device, new_rw, new_rh,
                                                       forward_formats, 2u);
            if (!rhi_handle_valid(new_scene.fb) ||
                !rhi_handle_valid(new_scene.color_tex) ||
                !rhi_handle_valid(new_scene.depth_tex) ||
                !rhi_handle_valid(new_forward.fb) ||
                !rhi_handle_valid(new_forward.color_tex[0]) ||
                !rhi_handle_valid(new_forward.color_tex[1]) ||
                !rhi_handle_valid(new_forward.depth_tex)) {
                LOG_ERROR("Scene FBO recreate failed (%ux%u); keeping previous",
                          new_rw, new_rh);
                if (rhi_handle_valid(new_scene.fb))
                    rhi_offscreen_fbo_destroy(render.device, &new_scene);
                if (rhi_handle_valid(new_forward.fb))
                    rhi_mrt_fbo_destroy(render.device, &new_forward);
            } else {
            if (rhi_handle_valid(scene_fbo.fb))
                rhi_offscreen_fbo_destroy(render.device, &scene_fbo);
            if (rhi_handle_valid(forward_scene.fb))
                rhi_mrt_fbo_destroy(render.device, &forward_scene);
            scene_fbo = new_scene;
            forward_scene = new_forward;
            rw = new_rw;
            rh = new_rh;
            rebuild_t_post = time_microseconds();
            /* FS3: only size-dependent targets are rebuilt; pipelines,
             * bindings and samplers stay (each *_init used to recompile its
             * shaders here). Tonemap/cinematic have no size-dependent targets.
             * A system whose resize fails falls back to shutdown + init. */
#define FS3_RESIZE_OR_REINIT(resize_ok, shutdown_call, init_call, label) \
            do { if (!(resize_ok)) { LOG_WARN("RESIZE_FALLBACK %s", label); \
                 shutdown_call; init_call; rebuild_fallbacks++; } } while (0)
            /* A fallback re-init resets bloom strength, SSAO radius and FXAA
             * threshold; they are re-synced from the preset indices below. */
            bool pp_reinit = false, ssao_reinit = false, fxaa_reinit = false;
            FS3_RESIZE_OR_REINIT(post_process_resize(&postfx, render.device, rw, rh),
                                 post_process_shutdown(&postfx),
                                 { post_process_init(&postfx, render.device, rw, rh); pp_reinit = true; },
                                 "post_process");
            FS3_RESIZE_OR_REINIT(ssao_resize(&ssao, render.device, rw, rh),
                                 ssao_shutdown(&ssao),
                                 { ssao_init(&ssao, render.device, rw, rh); ssao_reinit = true; }, "ssao");
            FS3_RESIZE_OR_REINIT(taa_resize(&taa, render.device, rw, rh),
                                 taa_shutdown(&taa),
                                 taa_init(&taa, render.device, rw, rh), "taa");
            FS3_RESIZE_OR_REINIT(ssr_resize(&ssr_sys, render.device, rw, rh),
                                 ssr_shutdown(&ssr_sys),
                                 ssr_init(&ssr_sys, render.device, rw, rh), "ssr");
            FS3_RESIZE_OR_REINIT(dof_resize(&dof_sys, render.device, rw, rh),
                                 dof_shutdown(&dof_sys),
                                 dof_init(&dof_sys, render.device, rw, rh), "dof");
            FS3_RESIZE_OR_REINIT(volumetric_resize(&vol, render.device, rw, rh),
                                 volumetric_shutdown(&vol),
                                 volumetric_init(&vol, render.device, rw, rh), "volumetric");
            FS3_RESIZE_OR_REINIT(fxaa_resize(&fxaa_sys, render.device, rw, rh),
                                 fxaa_shutdown(&fxaa_sys),
                                 { fxaa_init(&fxaa_sys, render.device, rw, rh); fxaa_reinit = true; }, "fxaa");
            FS3_RESIZE_OR_REINIT(ssgi_resize(&ssgi_sys, render.device, rw, rh),
                                 ssgi_shutdown(&ssgi_sys),
                                 ssgi_init(&ssgi_sys, render.device, rw, rh), "ssgi");
            FS3_RESIZE_OR_REINIT(lens_flare_resize(&lens_flare, render.device, rw, rh),
                                 lens_flare_shutdown(&lens_flare),
                                 lens_flare_init(&lens_flare, render.device, rw, rh), "lens_flare");
            FS3_RESIZE_OR_REINIT(sharpen_resize(&sharpen_sys, render.device, rw, rh),
                                 sharpen_shutdown(&sharpen_sys),
                                 sharpen_init(&sharpen_sys, render.device, rw, rh), "sharpen");
            FS3_RESIZE_OR_REINIT(motion_blur_resize(&motion_blur, render.device, rw, rh),
                                 motion_blur_shutdown(&motion_blur),
                                 motion_blur_init(&motion_blur, render.device, rw, rh), "motion_blur");
            FS3_RESIZE_OR_REINIT(contact_shadow_resize(&contact_shadow, render.device, rw, rh),
                                 contact_shadow_shutdown(&contact_shadow),
                                 contact_shadow_init(&contact_shadow, render.device, rw, rh), "contact_shadow");
            FS3_RESIZE_OR_REINIT(sss_resize(&sss_sys, render.device, rw, rh),
                                 sss_shutdown(&sss_sys),
                                 sss_init(&sss_sys, render.device, rw, rh), "sss");
            FS3_RESIZE_OR_REINIT(upscale_resize(&upscale_sys, render.device, rw, rh, w, h),
                                 upscale_shutdown(&upscale_sys),
                                 upscale_init(&upscale_sys, render.device, rw, rh, w, h), "upscale");
            FS3_RESIZE_OR_REINIT(color_grade_resize(&cg_sys, render.device, rw, rh),
                                 color_grade_shutdown(&cg_sys),
                                 color_grade_init(&cg_sys, render.device, rw, rh), "color_grade");
            FS3_RESIZE_OR_REINIT(god_rays_resize(&gr_sys, render.device, rw, rh),
                                 god_rays_shutdown(&gr_sys),
                                 god_rays_init(&gr_sys, render.device, rw, rh), "god_rays");
            FS3_RESIZE_OR_REINIT(debug_viz_resize(&debug_viz, render.device, rw, rh),
                                 debug_viz_shutdown(&debug_viz),
                                 debug_viz_init(&debug_viz, render.device, rw, rh), "debug_viz");
            FS3_RESIZE_OR_REINIT(lens_effects_resize(&lens_fx, render.device, rw, rh),
                                 lens_effects_shutdown(&lens_fx),
                                 lens_effects_init(&lens_fx, render.device, rw, rh), "lens_effects");
            FS3_RESIZE_OR_REINIT(combined_aa_resize(&combined_aa, render.device, rw, rh),
                                 combined_aa_shutdown(&combined_aa),
                                 combined_aa_init(&combined_aa, render.device, rw, rh), "combined_aa");
            FS3_RESIZE_OR_REINIT(combined_color_resize(&combined_color, render.device, rw, rh),
                                 combined_color_shutdown(&combined_color),
                                 combined_color_init(&combined_color, render.device, rw, rh), "combined_color");
#undef FS3_RESIZE_OR_REINIT
            engine_demo_sync_quality(pp_reinit ? &postfx : NULL, ssao_reinit ? &ssao : NULL,
                                     fxaa_reinit ? &fxaa_sys : NULL,
                                     bloom_preset, ssao_preset, fxaa_preset);
            rebuild_t_tail = time_microseconds();
            occlusion_cull_resize(&occ_sys, rw, rh);
            deferred_resize(&render.deferred, render.device, rw, rh);
            /* R358: resize may destroy deferred — fall back so 'p' path stays drawable. */
            if (render.render_path == RENDER_PATH_DEFERRED && !render.deferred.initialized) {
                render.render_path = RENDER_PATH_FORWARD;
                LOG_WARN("Deferred resize failed; switched to FORWARD");
            }
            frame_w = w;
            frame_h = h;
            } /* end successful scene_fbo recreate */
            {
                u64 rebuild_t1 = time_microseconds();
                if (rebuild_t_post < rebuild_t0) rebuild_t_post = rebuild_t0;
                if (rebuild_t_tail < rebuild_t_post) rebuild_t_tail = rebuild_t_post;
                LOG_INFO("RESIZE_REBUILD frame=%llu rw=%u rh=%u w=%u h=%u fallbacks=%u "
                         "ms=%.2f scene_ms=%.2f post_ms=%.2f tail_ms=%.2f",
                         (unsigned long long)engine.frame_count, rw, rh, w, h,
                         rebuild_fallbacks,
                         (f64)(rebuild_t1 - rebuild_t0) / 1000.0,
                         (f64)(rebuild_t_post - rebuild_t0) / 1000.0,
                         (f64)(rebuild_t_tail - rebuild_t_post) / 1000.0,
                         (f64)(rebuild_t1 - rebuild_t_tail) / 1000.0);
            }
        }
        if (wm_stats.active && need_rebuild)
            wm_stats.rebuild_ms += (f64)(time_microseconds() - wm_rebuild_t0) / 1000.0;

        draw_bench_reset();
        if (playing_path && path_count > 0) {
            camera.position.e[0] = cam_path[path_idx].px;
            camera.position.e[1] = cam_path[path_idx].py;
            camera.position.e[2] = cam_path[path_idx].pz;
            camera.yaw = cam_path[path_idx].yaw;
            camera.pitch = cam_path[path_idx].pitch;
            /* R60-fix: Update cached trig to match new yaw/pitch.
             * Without camera_update call, _cy/_sy/_cp/_sp would be stale. */
            camera._cy = cosf(camera.yaw); camera._sy = sinf(camera.yaw);
            camera._cp = cosf(camera.pitch); camera._sp = sinf(camera.pitch);
            path_idx = (path_idx + 1) % path_count;
        } else {
            if (!imui_visible)
                camera_update(&camera, platform_input(engine.platform), (f32)engine.delta_time);
            if (engine.frame_count > 1) {
                f32 cdist = vec3_len(vec3_sub(camera.position, camera_prev_pos));
                camera_distance_traveled += cdist;
                camera_frame_dist = cdist;
            }
            camera_prev_pos = camera.position;
        }
        /* R446: scripted yaw spin (BREAK_CAM_SPIN). Runs after camera_update
         * so scripted and input motion compose; refresh the cached yaw trig
         * exactly like the path-playback branch above. */
        if (cam_spin_deg != 0.0f) {
            camera.yaw += cam_spin_deg * (3.14159265f / 180.0f);
            camera._cy = cosf(camera.yaw); camera._sy = sinf(camera.yaw);
        }
        if (cam_dolly != 0.0f) {
            f32 dcp = cosf(camera.pitch), dsp = sinf(camera.pitch);
            Vec3 dfwd = vec3(dcp * sinf(camera.yaw), dsp, -dcp * cosf(camera.yaw));
            camera.position = vec3_sub(camera.position, vec3_scale(dfwd, cam_dolly));
        }
        if (recording_path && path_count < CAM_PATH_CAPACITY) {
            cam_path[path_count].px = camera.position.e[0];
            cam_path[path_count].py = camera.position.e[1];
            cam_path[path_count].pz = camera.position.e[2];
            cam_path[path_count].yaw = camera.yaw;
            cam_path[path_count].pitch = camera.pitch;
            path_count++;
        }
        if (recording_path && path_count >= CAM_PATH_CAPACITY) {
            recording_path = false;
            path_offer_playback = true; /* R370: was only set on manual ',' stop */
            LOG_INFO("Path recording FULL (%u frames). Press , to playback.", path_count);
        }
        if (cam_height_lock) {
            camera.position.e[1] = cam_locked_y;
        }
        /* R52: Reuse trig cached by camera_update (avoids 4 redundant cosf/sinf per frame). */
        f32 cam_cy = camera._cy, cam_sy = camera._sy;
        f32 cam_cp = camera._cp, cam_sp = camera._sp;
        /* R60-fix: Forward direction MUST match camera_view/camera_update convention.
         * camera_view forward f = (cp*sy, sp, -cp*cy) — yaw=0 faces -Z (standard FPS).
         * Old formula (cy*cp, sp, sy*cp) was perpendicular to actual forward at pitch=0. */
        Vec3 cam_fwd = vec3(cam_cp * cam_sy, cam_sp, -cam_cp * cam_cy);
        /* R54: Static identity matrix — avoids 16 float stores per frame. */
        static const Mat4 frame_identity = {{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
        if (ui.visible) {
        {
            /* Throttle terrain stats to every 10 frames (debug UI only) */
            static u32 terrain_stats_frame = 0;
            if (engine.frame_count - terrain_stats_frame >= 10 || terrain_stats_frame == 0) {
                terrain_stats_frame = (u32)engine.frame_count;
                /* R439: terrain_init failure (e.g. VK terrain shader compile
                 * error) frees heightmap but leaves grid_size set — the loop
                 * below would dereference NULL heightmap[0..nn). Skip stats. */
                if (terrain.heightmap) {
                f32 hmin = 1e9f, hmax = -1e9f;
                f32 hsum = 0.0f, hsum2 = 0.0f;
                u32 n = terrain.grid_size;
                u32 nn = n * n;
                u32 underwater_count = 0;
                f32 water_depth_sum = 0.0f;
                f32 water_depth_max_l = 0.0f;
                f32 water_cx_sum = 0.0f, water_cz_sum = 0.0f;
                f32 max_slope_val = 0.0f;
                u32 max_slope_idx = 0;
                u32 shoreline = 0;
                f32 wy = water.water_y;
                for (u32 i = 0; i < nn; i++) {
                    f32 terrain_h = terrain.heightmap[i];
                    if (terrain_h < hmin) hmin = terrain_h;
                    if (terrain_h > hmax) hmax = terrain_h;
                    hsum += terrain_h;
                    hsum2 += terrain_h * terrain_h;
                    u32 gx = i % n, gz = i / n;
                    bool below = terrain_h < wy;
                    if (below) {
                        underwater_count++;
                        f32 wd = wy - terrain_h;
                        water_depth_sum += wd;
                        if (wd > water_depth_max_l) water_depth_max_l = wd;
                        water_cx_sum += (f32)gx * wd;
                        water_cz_sum += (f32)gz * wd;
                    }
                    if (gx > 0 && gx < n-1 && gz > 0 && gz < n-1) {
                        f32 sdx = terrain.heightmap[i+1] - terrain.heightmap[i-1];
                        f32 sdz = terrain.heightmap[(gz+1)*n + gx] - terrain.heightmap[(gz-1)*n + gx];
                        f32 sl = sdx*sdx + sdz*sdz;
                        if (sl > max_slope_val) { max_slope_val = sl; max_slope_idx = i; }
                    }
                    if (below) {
                        if (gx > 0 && terrain.heightmap[gz*n+gx-1] >= wy) shoreline++;
                        if (gx < n-1 && terrain.heightmap[gz*n+gx+1] >= wy) shoreline++;
                        if (gz > 0 && terrain.heightmap[(gz-1)*n+gx] >= wy) shoreline++;
                        if (gz < n-1 && terrain.heightmap[(gz+1)*n+gx] >= wy) shoreline++;
                    }
                }
                f32 havg = hsum / (f32)nn;
                f32 hvar = hsum2 / (f32)nn - havg * havg;
                terrain_hstd = sqrtf(hvar > 0.0f ? hvar : 0.0f);
                static f32 prev_hstd = 0.0f;
                terrain_hstd_delta = terrain_hstd - prev_hstd;
                prev_hstd = terrain_hstd;
                terrain_water_pct = (f32)underwater_count / (f32)nn * 100.0f;
                f32 cell_area = terrain.scale * terrain.scale / (f32)((n - 1) * (n - 1));
                terrain_water_vol = water_depth_sum * cell_area;
                terrain_water_depth_avg = underwater_count > 0 ? water_depth_sum / (f32)underwater_count : 0.0f;
                terrain_water_depth_max = water_depth_max_l;
                terrain_water_cx = water_depth_sum > 0.01f ? water_cx_sum / water_depth_sum / (f32)n * terrain.scale : 0.0f;
                terrain_water_cz = water_depth_sum > 0.01f ? water_cz_sum / water_depth_sum / (f32)n * terrain.scale : 0.0f;
                terrain_shoreline = shoreline;
                terrain_hmin = hmin; terrain_hmax = hmax; terrain_havg = havg;
                if (max_slope_val > 0.0f) {
                    f32 ms_gx = ((f32)(max_slope_idx % n) / (f32)(n-1) - 0.5f) * terrain.scale;
                    f32 ms_gz = ((f32)(max_slope_idx / n) / (f32)(n-1) - 0.5f) * terrain.scale;
                    f32 ms_deg = atanf(sqrtf(max_slope_val) * 0.5f) * 57.2958f;
                    if (ms_deg > 5.0f) {
                        debug_ui_text(&ui, "Terrain max slope: %.1f° at (%.0f, %.0f)", ms_deg, ms_gx, ms_gz);
                    }
                }
                } /* R439: end heightmap NULL guard */
            }
        }
        } /* end terrain stats ui.visible gate */
        /* Cache camera terrain height once per frame (avoids 3+ redundant lookups at same xz). */
        f32 cam_terrain_h = terrain_get_height(&terrain, camera.position.e[0], camera.position.e[2]);
        if (terrain_follow) {
            camera.position.e[1] = cam_terrain_h + 1.7f;
        }
        {
            InputState *iscroll = platform_input(engine.platform);
            if (iscroll->scroll_dy != 0.0f) {
                /* R284 (CORRECTNESS): camera.fov is in RADIANS (camera_init gets
                 * 1.047≈60°, camera_projection→mat4_perspective expects radians).
                 * The old clamp/step used degree magnitudes (20/120 bound, 5 step)
                 * directly on the radian value, so the very first scroll snapped
                 * fov to 20 rad (~1146°): tan(fov/2) exploded and the projection /
                 * frustum broke. Apply the 20°..120° range and 5°/notch step in
                 * radians. Up-scroll (scroll_dy>0) narrows fov → zooms in. */
                const f32 deg2rad = 3.14159265f / 180.0f;
                camera.fov = fmaxf(20.0f * deg2rad,
                                   fminf(camera.fov - iscroll->scroll_dy * 5.0f * deg2rad,
                                         120.0f * deg2rad));
            }
        }

        /* R361: Tab also cycled selected entities — entity cycle moved to Enter (257). */
        if (input_key_pressed(platform_input(engine.platform), 259)) {
            debug_ui_toggle(&ui);
        }

        /* R364: bare ` toggles ImUI; Shift+` cycles FPS (was dual-bound on `). */
        if (input_key_pressed(platform_input(engine.platform), 96)) {
            InputState *bt_inp = platform_input(engine.platform);
            if (input_key_down(bt_inp, 289)) {
                fps_limit_idx = (fps_limit_idx + 1) % 6;
                engine.target_fps = vsync_on ? 0.0f : fps_limits[fps_limit_idx];
                LOG_INFO("FPS limit: %.0f%s%s", engine.target_fps,
                         engine.target_fps == 0.0f ? " (unlimited)" : "",
                         vsync_on ? " [vsync on — limiter stays off]" : "");
            } else if (imui_font_ready) {
                imui_visible = !imui_visible;
            }
        }

        hotreload_pipeline_poll(&hotreload);
        if (hotreload_tex_ready) hotreload_texture_poll(&hotreload_tex);

        if (netrep_enabled) {
            u32 prev_hb = net_rep.hb_recv;
            u32 prev_hb_rt = net_rep.hb_roundtrip_recv;
            for (;;) {
                u32 hb_at_start = net_rep.hb_recv;
                u32 hb_rt_at_start = net_rep.hb_roundtrip_recv;
                u32 ord_pending = net_rep.ordered[NET_PKT_TRANSFORM_SNAPSHOT].reorder_pending;
                u32 recv_count = 0;
                NetAddress from = {0};
                i32 n = net_replicator_recv(&net_rep, netrep_last, NET_REPL_MAX_SNAPSHOTS,
                                            &recv_count, &from);
                if (n <= 0) break;
                if (recv_count == 0u && ord_pending == 0u &&
                    net_rep.hb_recv == hb_at_start &&
                    net_rep.hb_roundtrip_recv == hb_rt_at_start)
                    netrep_stale++;
                if (recv_count > 0) {
                    netrep_recv++;
                    netrep_last_count = recv_count;
                    if (netrep_apply && netrep_ghost_valid) {
                        for (u32 ri = 0; ri < recv_count; ri++) {
                            if (netrep_last[ri].entity_id != 1u) continue;
                            CTransform *gt = world_get_component(world, netrep_ghost, COMP_TRANSFORM);
                            if (!gt) break;
                            if (netrep_lerp) {
                                netrep_ghost_target[0] = netrep_last[ri].position[0];
                                netrep_ghost_target[1] = netrep_last[ri].position[1];
                                netrep_ghost_target[2] = netrep_last[ri].position[2];
                            } else {
                                gt->pos[0] = netrep_last[ri].position[0];
                                gt->pos[1] = netrep_last[ri].position[1];
                                gt->pos[2] = netrep_last[ri].position[2];
                            }
                            break;
                        }
                    }
                }
            }
            if (net_rep.hb_roundtrip_recv > prev_hb_rt) {
                netrep_hb_rt_ms = net_rep.hb_roundtrip_ms;
            } else if (net_rep.hb_recv > prev_hb) {
                netrep_hb_recv = net_rep.hb_recv;
                netrep_hb_rtt_ms = net_rep.hb_last_rtt_ms;
            }
            netrep_hb_echo = net_rep.hb_echo_sent;
            netrep_reordered = net_rep.ordered[NET_PKT_TRANSFORM_SNAPSHOT].reorder_delivered;
            netrep_reord_dup = net_rep.ordered[NET_PKT_TRANSFORM_SNAPSHOT].reorder_duplicate;
            if (engine.frame_count % 10u == 0u) {
                net_replicator_retry_pending(&net_rep);
                netrep_retries = net_rep.retry_count;
                Vec3 pos = character_get_position(&character);
                NetTransformSnapshot snap = {
                    .entity_id = 1u,
                    .position = { pos.e[0], pos.e[1], pos.e[2] },
                };
                if (net_replicator_broadcast(&net_rep, &snap, 1u, &net_rep_dst) > 0)
                    netrep_sent++;
            }
            if (netrep_heartbeat && engine.frame_count % 60u == 0u) {
                u32 now_ms = (u32)(time_microseconds() / 1000ull);
                net_replicator_peer_evict_stale(&net_rep, now_ms);
                if (netrep_peer_dir[0]) {
                    char delta_path[320];
                    snprintf(delta_path, sizeof(delta_path), "%s/delta.log", netrep_peer_dir);
                    net_replicator_peer_save_delta(&net_rep, delta_path);
                }
                if (net_replicator_send_heartbeat(&net_rep, &net_rep_dst, now_ms) > 0)
                    netrep_hb_sent = net_rep.hb_sent;
            }
        }

        if (netrep_enabled && netrep_apply && netrep_ghost_valid && netrep_lerp) {
            CTransform *gt = world_get_component(world, netrep_ghost, COMP_TRANSFORM);
            if (gt) {
                f32 t = fminf(1.0f, (f32)engine.delta_time * 12.0f);
                gt->pos[0] += (netrep_ghost_target[0] - gt->pos[0]) * t;
                gt->pos[1] += (netrep_ghost_target[1] - gt->pos[1]) * t;
                gt->pos[2] += (netrep_ghost_target[2] - gt->pos[2]) * t;
            }
        }

        async_loader_tick();

        /* Round 10: drive mipmap streaming from camera proximity to the origin.
         * Closer camera -> higher coverage -> finer mip streamed in; moving away
         * lowers coverage and lets the budget evict the fine levels. */
        if (mip_stream_idx >= 0) {
            f32 cam_dist = vec3_len(camera.position);
            f32 coverage = 12.0f / (cam_dist + 1.0f);
            if (coverage > 1.0f) coverage = 1.0f;
            mipmap_stream_update_visibility(&mip_stream, mip_stream_idx,
                                            coverage, engine.frame_count);
            mipmap_stream_update(&mip_stream);
        }

        script_reload_if_changed(&script, "assets/init.script");
        if (lua_ready) {
            lua_script_reload_if_changed(&lua_script);
            lua_script_call_update(&lua_script, (f32)engine.delta_time);
        }

        /* Update audio listener from camera orientation */
        {
            Vec3 up  = vec3(0, 1, 0);
            audio_system_update(audio, camera.position, cam_fwd, up);
            if (audio_stream_id >= 0) audio_stream_update(&audio_stream_mgr);
        }

        /* Use hot-reloaded pipeline as active pipeline when available */
        RHIPipeline active_pipeline = wireframe_mode && rhi_handle_valid(render.wire_pipeline) ? render.wire_pipeline : render.pipeline;
        /* R589: BREAK_FORWARD_CLUSTERED — swap the forward STATIC-SCENE draws
         * (R438 mega/fallback block) to the repaired pbr_clustered pipeline
         * (R579 终局, R586/R588 pixel gates). Wireframe wins (debug solid
         * fill); instanced/skinned/mat-arr/terrain/water draws keep their own
         * pipelines — the per-draw sites below branch on fwd_clustered. */
        const bool fwd_clustered = !wireframe_mode && fwd_clustered_mode &&
                                   render.render_path == RENDER_PATH_FORWARD &&
                                   rhi_handle_valid(render.clustered_pipeline);
        RHIPipeline fwd_static_pipeline = fwd_clustered ? render.clustered_pipeline
                                                        : active_pipeline;
        /* Hot-reloaded shaders are single-attachment variants; keep them out
         * of the forward MRT pass until hotreload preserves the MRT contract. */
        if (render.render_path != RENDER_PATH_FORWARD &&
            hotreload.ready && rhi_handle_valid(hotreload.pipeline)) {
            active_pipeline = hotreload.pipeline;
            if (hotreload.pipeline.index != last_hr_pipeline.index ||
                hotreload.pipeline.generation != last_hr_pipeline.generation) {
                /* Pipeline changed — re-query uniform locations */
                if (hr_bind) rhi_pipeline_bindings_destroy(render.device, hr_bind);
                hr_bind = rhi_pipeline_bindings_create(render.device, active_pipeline);
                if (!hr_bind)
                    LOG_WARN("hotreload bindings create failed; locations resolve -1");
                render.loc_model       = rhi_pipeline_bindings_resolve(hr_bind, "u_model");
                render.loc_view        = rhi_pipeline_bindings_resolve(hr_bind, "u_view");
                render.loc_proj        = rhi_pipeline_bindings_resolve(hr_bind, "u_proj");
                render.loc_light_dir   = rhi_pipeline_bindings_resolve(hr_bind, "u_light_dir");
                render.loc_light_color = rhi_pipeline_bindings_resolve(hr_bind, "u_light_color");
                render.loc_ambient     = rhi_pipeline_bindings_resolve(hr_bind, "u_ambient");
                render.loc_camera_pos  = rhi_pipeline_bindings_resolve(hr_bind, "u_camera_pos");
                render.loc_albedo      = rhi_pipeline_bindings_resolve(hr_bind, "u_albedo");
                last_hr_pipeline = hotreload.pipeline;
            }
        }

        if (input_key_pressed(platform_input(engine.platform), 275)) {
            gravity_well = !gravity_well;
            LOG_INFO("Gravity well: %s", gravity_well ? "ON (attracts entities to camera)" : "OFF");
        }

        /* B: Save scene (BSCN binary)  N: Load scene  Shift+B: Export JSON.
         * BREAK_BSCN_ROUNDTRIP_AT=f: scripted save at frame f and load at
         * f+10 (the same code as B then N), so the reload path -- every LOD
         * table rebuilt for the loaded scene -- runs in headless checks. */
        static i64 bscn_roundtrip_at = -2;
        if (bscn_roundtrip_at == -2) {
            const char *e = getenv("BREAK_BSCN_ROUNDTRIP_AT");
            bscn_roundtrip_at = (e && e[0]) ? atoll(e) : -1;
        }
        const bool bscn_script_save = bscn_roundtrip_at >= 0 &&
                                      (i64)engine.frame_count == bscn_roundtrip_at;
        const bool bscn_script_load = bscn_roundtrip_at >= 0 &&
                                      (i64)engine.frame_count == bscn_roundtrip_at + 10;
        if (bscn_script_save || bscn_script_load)
            LOG_INFO("BSCN_ROUNDTRIP %s at frame %llu", bscn_script_save ? "save" : "load",
                     (unsigned long long)engine.frame_count);
        if (bscn_script_save || input_key_pressed(platform_input(engine.platform), (i32)'b')) {
            InputState *bs_inp = platform_input(engine.platform);
            /* R365: Shift is 289 on all platforms (was dead GLFW 340/344). */
            bool shift_held = !bscn_script_save && input_key_down(bs_inp, 289);
            if (shift_held) {
                /* Export as JSON for debugging / interoperability. */
                SerializeOptions opts = { .pretty_json = true };
                if (scene_save_json(world, &scene, "scene_export.json", &opts))
                    LOG_INFO("Scene exported to scene_export.json (JSON)");
                else
                    LOG_ERROR("JSON export failed");
            } else {
                /* Save BSCN binary (ECS entities + scene graph). R612: the
                 * static-mesh geometry payload rides along via the production
                 * readback reader, so the saved file is self-contained.
                 * R613: skinned meshes get the same treatment. */
                SerializeOptions opts = {0};
                opts.read_mesh_geometry = asset_mesh_geometry_reader;
                opts.read_mesh_geometry_user = render.device;
                opts.read_skinned_mesh_geometry = asset_skinned_mesh_geometry_reader;
                opts.read_skinned_mesh_geometry_user = render.device;
                if (scene_save_binary(world, &scene, "scene_save.bscn", &opts))
                    LOG_INFO("Scene saved (BSCN binary)");
                else
                    LOG_ERROR("BSCN save failed");
                /* Companion state file for runtime data (camera, physics, rendering). */
                SceneStateCtx sctx = {
                    .camera = &camera,
                    .sun_azimuth = &sun_azimuth,
                    .sun_elevation = &sun_elevation,
                    .exposure = &tonemap.exposure,
                    .render_scale = &render_scale,
                    .physics = physics,
                    .water_y = &water.water_y,
                    .water_enabled = &water.enabled,
                };
                if (!scene_state_save("scene_state.bin", &sctx))
                    LOG_WARN("Scene state save failed");
            }
        }
        if (bscn_script_load || input_key_pressed(platform_input(engine.platform), (i32)'n')) {
            /* R381: load into a temp World first — only swap after success so a
             * corrupt BSCN cannot empty the live scene. Companion state runs
             * only after a successful swap (bare N must not rewrite pose/camera). */
            bool bscn_ok = false;
            World *tmp_world = world_create();
            if (tmp_world) {
                world_register_component(tmp_world, COMP_TRANSFORM, sizeof(CTransform));
                world_register_component(tmp_world, COMP_RIGID_BODY, sizeof(CRigidBody));
                world_register_component(tmp_world, COMP_MESH_REF, sizeof(CMeshRef));
                Scene bscn_scene = {0};
                if (scene_load_binary(tmp_world, &bscn_scene, "scene_save.bscn")) {
                    for (u32 ei = 1; ei < world->entity_count; ei++) {
                        Entity ce = world->entities[ei];
                        if (!world_entity_exists(world, ce)) continue;
                        CRigidBody *cr = world_get_component(world, ce, COMP_RIGID_BODY);
                        if (cr) physics_body_park(physics, cr->physics_id);
                    }
                    World *old_world = world;
                    world = tmp_world;
                    tmp_world = NULL;
                    world_destroy(old_world);
                    selected_entity_id = 0;
                    selected_entity_count = 0;
                    selected_entity_idx = 0;
                    netrep_ghost_valid = false;
                    netrep_ghost = (Entity){0};
                    bscn_ok = true;
                    LOG_INFO("Scene loaded (BSCN binary)");
                    /* R615: full-scene restore — rebuild every GPU-facing
                     * store from the loaded manifest/payloads and replace the
                     * render scene (the N key used to swap only the ECS world
                     * and leave the render scene stale). The texture rebind
                     * base is the source model's directory (manifest texture
                     * paths are authored relative to the glTF — R604/R607
                     * policy: the caller supplies the base). On restore
                     * failure the old render scene is kept (the ECS world was
                     * already swapped; render stays as before). */
                    {
                        char tex_base[260];
                        const char *slash = strrchr(model_path, '/');
                        if (slash && (usize)(slash - model_path) < sizeof(tex_base)) {
                            memcpy(tex_base, model_path, (usize)(slash - model_path));
                            tex_base[slash - model_path] = '\0';
                        } else {
                            tex_base[0] = '\0';
                        }
                        if (asset_scene_restore(&asset, &bscn_scene, tex_base)) {
                            /* The ECS LOD tables index the old meshes' vertices. */
                            ecs_lod_free(&g_ecs_lod, render.device);
                            skin_lod_free(&g_skin_lod, render.device);
                            asset_scene_free(&asset, &scene);
                            scene = bscn_scene; /* move; bscn_scene zeroed below */
                            memset(&bscn_scene, 0, sizeof(bscn_scene));
                            if (mega_lod_enabled)
                                ecs_lod_setup(&g_ecs_lod, render.device, &scene, world, NULL,
                                              INSTANCE_DATA_CAP);
                            if (scene.joint_count > 0 && scene.anim_clip_count > 0) {
                                skeleton_set_joints(&render.skeleton, scene.joint_count,
                                                    scene.joint_parents, scene.inverse_bind);
                                render.anim_clip = scene.anim_clips[0];
                            }
                            if (mega_lod_enabled)
                                skin_lod_setup(&g_skin_lod, render.device, &scene,
                                               skin_lod_fade_seconds(&render.caps));
                            if (anim_blend_ready) {
                                /* The blend state pointed into the old scene's
                                 * clips — re-init against the restored rig. */
                                anim_blend_state_init(&anim_blend, scene.joint_count);
                                anim_layer_play(&anim_blend, 0, 0u, 1.0f, true);
                                blend_clips = scene.anim_clips;
                                blend_clip_count = scene.anim_clip_count;
                                if (scene.anim_clip_count == 0)
                                    anim_blend_ready = false;
                            }
                            LOG_INFO("Render scene restored (meshes/materials/textures/rig)");
                        } else {
                            LOG_WARN("BSCN restore failed; render scene unchanged");
                        }
                    }
                    if (netrep_enabled) {
                        Entity ge = world_create_entity(world);
                        CTransform *gt = world_add_component(world, ge, COMP_TRANSFORM);
                        CMeshRef *gm = world_add_component(world, ge, COMP_MESH_REF);
                        if (gt && gm) {
                            gm->mesh_index = 0;
                            gt->pos[0] = 0.0f; gt->pos[1] = 5.0f; gt->pos[2] = 0.0f;
                            netrep_ghost_target[0] = 0.0f;
                            netrep_ghost_target[1] = 5.0f;
                            netrep_ghost_target[2] = 0.0f;
                            netrep_ghost = ge;
                            netrep_ghost_valid = true;
                        }
                    }
                } else {
                    LOG_WARN("BSCN load failed or file not found");
                }
                /* R615: asset_scene_free covers scene_serial_free's stores
                 * plus any GPU resources a failed restore left behind; on the
                 * success path bscn_scene was zeroed by the move, so this is
                 * a no-op there. */
                asset_scene_free(&asset, &bscn_scene);
                if (tmp_world) world_destroy(tmp_world);
            }
            if (bscn_ok) {
            /* R382: recreate bodies for dangling physics_id (restart / shrunk count). */
            {
                ComponentType fx_types[] = { COMP_TRANSFORM, COMP_RIGID_BODY };
                Query *fq = world_query(world, fx_types, 2);
                if (fq) {
                    for (u32 qi = 0; qi < fq->match_count; qi++) {
                        Archetype *a = fq->matching[qi];
                        Chunk *c = a->chunks;
                        while (c) {
                            u32 *ents = (u32 *)((u8 *)c + a->entity_offset);
                            for (u32 ci = 0; ci < c->count; ci++) {
                                Entity re = world->entities[ents[ci]];
                                CRigidBody *rr = world_get_component(world, re, COMP_RIGID_BODY);
                                CTransform *rt = world_get_component(world, re, COMP_TRANSFORM);
                                if (!rr || !rt) continue;
                                if (physics_body_resolve(physics, rr->physics_id))
                                    continue;
                                PhysicsBodyHandle nid = physics_body_create(physics,
                                    vec3(rt->pos[0], rt->pos[1], rt->pos[2]),
                                    vec3(0.5f, 0.5f, 0.5f), 1.0f, false,
                                    (u32)engine.frame_count);
                                if (physics_body_handle_is_valid(nid)) rr->physics_id = nid;
                            }
                            c = c->next;
                        }
                    }
                    query_done(fq);
                }
            }
            /* Build live physics_id set after BSCN (stack-sized; demo cap 256). */
            bool body_live[256];
            PhysicsBodyHandle body_before[256] = {0};
            PhysicsBodyHandle body_restored[256] = {0};
            memset(body_live, 0, sizeof(body_live));
            {
                ComponentType rv_types[] = { COMP_RIGID_BODY };
                Query *rq = world_query(world, rv_types, 1);
                if (rq) {
                    for (u32 qi = 0; qi < rq->match_count; qi++) {
                        Archetype *a = rq->matching[qi];
                        Chunk *c = a->chunks;
                        while (c) {
                            u32 *ents = (u32 *)((u8 *)c + a->entity_offset);
                            for (u32 ci = 0; ci < c->count; ci++) {
                                Entity re = world->entities[ents[ci]];
                                CRigidBody *rr = world_get_component(world, re, COMP_RIGID_BODY);
                                if (rr && physics_body_resolve(physics, rr->physics_id) &&
                                    rr->physics_id.index < 256u) {
                                    body_live[rr->physics_id.index] = true;
                                    body_before[rr->physics_id.index] = rr->physics_id;
                                }
                            }
                            c = c->next;
                        }
                    }
                    query_done(rq);
                }
            }
            /* Restore companion runtime state. */
            {
                SceneStateCtx lctx = {
                    .camera = &camera,
                    .sun_azimuth = &sun_azimuth,
                    .sun_elevation = &sun_elevation,
                    .exposure = &tonemap.exposure,
                    .render_scale = &render_scale,
                    .render_scale_idx = &render_scale_idx,
                    .render_scale_options = render_scale_options,
                    .physics = physics,
                    .frame_count = (u32)engine.frame_count,
                    .body_live = body_live,
                    .body_restored = body_restored,
                    .water_y = &water.water_y,
                    .water_enabled = &water.enabled,
                    .water_pipeline_valid = rhi_handle_valid(water.pipeline),
                };
                if (!scene_state_load("scene_state.bin", &lctx))
                    LOG_WARN("Scene state: failed to load scene_state.bin (companion ignored)");
            }
            /* R379: commit scene handles; fallback rebinds only current parked tombstones. */
            {
                ComponentType rv_types[] = { COMP_TRANSFORM, COMP_RIGID_BODY };
                Query *rq = world_query(world, rv_types, 2);
                if (rq) {
                    for (u32 qi = 0; qi < rq->match_count; qi++) {
                        Archetype *a = rq->matching[qi];
                        Chunk *c = a->chunks;
                        while (c) {
                            u32 *ents = (u32 *)((u8 *)c + a->entity_offset);
                            for (u32 ci = 0; ci < c->count; ci++) {
                                Entity re = world->entities[ents[ci]];
                                CRigidBody *rr = world_get_component(world, re, COMP_RIGID_BODY);
                                CTransform *rt = world_get_component(world, re, COMP_TRANSFORM);
                                if (!rr || !rt || !physics_body_handle_is_valid(rr->physics_id) ||
                                    rr->physics_id.index >= physics->count)
                                    continue;
                                u32 slot = rr->physics_id.index;
                                if (slot < 256u && scene_state_commit_body_handle(
                                        &rr->physics_id, body_before[slot], body_restored[slot]))
                                    continue;
                                RigidBody *rb = &physics->bodies[slot];
                                if (!physics_body_is_parked(rb) || rb->generation == 0u ||
                                    rr->physics_id.generation != rb->generation) continue;
                                PhysicsBodyHandle restore = {slot, rb->generation};
                                /* Fallback when no V2 state: keep mass, default dynamic. */
                                PhysicsBodyHandle revived = physics_body_revive(physics, restore,
                                    rb->mass, false, (u32)engine.frame_count);
                                if (!physics_body_handle_is_valid(revived)) continue;
                                rr->physics_id = revived;
                                rb->position = vec3(rt->pos[0], rt->pos[1], rt->pos[2]);
                                rb->velocity = vec3(0, 0, 0);
                                physics->bvh_dirty = true;
                            }
                            c = c->next;
                        }
                    }
                    query_done(rq);
                }
            }
            if (lua_ready)
                lua_script_bind_host(&lua_script, world, physics,
                                     platform_input(engine.platform));
            } /* bscn_ok */
        }

        profiler_push("physics");
        /* R445: elevator platform — re-scripted every frame before the step:
         * gravity zeroed, velocity = 1.5*sin(1.2t) on Y. The R437 platform
         * carrying reads the support body's velocity, so a character standing
         * on the platform rides it up and down. */
        RigidBody *eb = physics_body_resolve(physics, showcase_elevator_body);
        if (eb) {
            eb->acceleration = vec3(0, 0, 0);
            eb->velocity = vec3(0, 1.5f * sinf((f32)total_time * 1.2f), 0);
        }
        /* R694: fixed-step physics. It used to step once per frame with the
         * raw frame time, so frame-pacing jitter (vsync presents alternating
         * 3 ms / 25-45 ms on D3D12 and GL here) went straight into the motion
         * -- and the per-step 0.98 velocity damping made the fall speed itself
         * frame-rate dependent. Now the frame time feeds an accumulator that
         * is drained in PHYS_FIXED_DT steps (capped, remainder dropped on a
         * hitch); sys_sync_transform_from_physics draws the interpolated pose.
         * Collision counters are summed over the sub-steps so the screen-shake
         * / sfx bookkeeping below still sees one frame's worth. */
        {
            static f32 phys_accum = 0.0f;
            f32 frame_dt = slow_motion ? (f32)engine.delta_time * 0.25f : (f32)engine.delta_time;
            phys_accum += frame_dt;
            u32 nsteps = (u32)(phys_accum / PHYS_FIXED_DT);
            if (nsteps > PHYS_MAX_SUBSTEPS) {
                nsteps = PHYS_MAX_SUBSTEPS;
                phys_accum = (f32)nsteps * PHYS_FIXED_DT;
            }
            if (nsteps > 0u && physics->count > g_phys_prev_cap) {
                u32 cap = physics->capacity > physics->count ? physics->capacity : physics->count;
                Vec3 *np = (Vec3 *)realloc(g_phys_prev_pos, (usize)cap * sizeof(Vec3));
                if (np) { g_phys_prev_pos = np; g_phys_prev_cap = cap; }
            }
            u32 col_sum = 0u;
            for (u32 si = 0; si < nsteps; si++) {
                if (si + 1u == nsteps && g_phys_prev_pos && physics->count <= g_phys_prev_cap) {
                    for (u32 bi = 0; bi < physics->count; bi++)
                        g_phys_prev_pos[bi] = physics->bodies[bi].position;
                    g_phys_prev_count = physics->count;
                }
                physics_step(physics, PHYS_FIXED_DT);
                col_sum += physics->collision_count;
            }
            if (nsteps > 0u) physics->collision_count = col_sum;
            phys_accum -= (f32)nsteps * PHYS_FIXED_DT;
            if (phys_accum < 0.0f) phys_accum = 0.0f;
            g_phys_alpha = phys_accum / PHYS_FIXED_DT;
            if (g_phys_alpha > 1.0f) g_phys_alpha = 1.0f;
        }
        if (sfx_cooldown > 0.0f) sfx_cooldown -= (f32)engine.delta_time;
        if (physics->collision_count > prev_collision_count) {
            u32 new_cols = physics->collision_count - prev_collision_count;
            screen_shake += 0.15f * (f32)new_cols;
            if (screen_shake > 1.5f) screen_shake = 1.5f;
            if (new_cols > collision_peak) collision_peak = new_cols;
            collision_flash = 1.0f;
            last_collision_pos = physics->last_collision_pos;
            last_collision_frame = (u32)engine.frame_count;
            /* R445: sfx bus one-shot — a short blip per collision burst,
             * finally giving the R435 "sfx" bus a real source. Volume scales
             * with the burst's mean impact speed (total_collision_speed
             * accumulates v^2 per contact). Throttled to 10 Hz and
             * single-slot: a still-playing blip finishes; its slot goes back
             * to the free list once it ends (audio sources are NOT
             * auto-recycled, so skipping this leaks all 32 slots). */
            if (audio && sfx_clip_ready && sfx_cooldown <= 0.0f) {
                if (sfx_handle != 0 && audio_source_at_end(audio, sfx_handle)) {
                    audio_stop(audio, sfx_handle);
                    sfx_handle = 0;
                }
                if (sfx_handle == 0) {
                    f32 dv2 = physics->total_collision_speed - sfx_prev_col_speed;
                    f32 v_avg = dv2 > 0.0f ? sqrtf(dv2 / (f32)new_cols) : 0.0f;
                    f32 sfx_volume = 0.3f + v_avg * 0.07f;
                    if (sfx_volume > 1.0f) sfx_volume = 1.0f;
                    sfx_handle = audio_play(audio, sfx_clip_path, sfx_volume, false);
                    if (sfx_handle != 0) {
                        audio_source_set_bus(audio, sfx_handle, audio_sfx_bus);
                        sfx_play_count++;
                    }
                }
                sfx_cooldown = 0.1f;
            }
        }
        sfx_prev_col_speed = physics->total_collision_speed;
        prev_collision_count = physics->collision_count;
        if (collision_flash > 0.0f) collision_flash -= (f32)engine.delta_time * 3.0f;

        /* R445: periodic sfx/blend observability for headless runs. */
        if (engine.frame_count % 60 == 0)
            LOG_DEBUG("sfx played %u (cooldown %.2f)  anim blend w=%.2f",
                      sfx_play_count, sfx_cooldown, anim_blend_weight);

        if (tornado_mode) {
            for (u32 ti = 0; ti < physics->count; ti++) {
                if (physics->bodies[ti].is_static) continue;
                Vec3 bp = physics->bodies[ti].position;
                f32 dx = bp.e[0], dz = bp.e[2];
                f32 d2 = dx*dx + dz*dz;
                if (d2 < 0.0001f) continue;  /* R51: compare dist² instead of dist */
                f32 inv_dist = fast_rsqrt(d2);
                f32 dist = d2 * inv_dist;
                f32 strength = 15.0f / (1.0f + dist * 0.3f);
                f32 idt = inv_dist * strength * (f32)engine.delta_time;
                physics->bodies[ti].velocity.e[0] += (-dz) * idt;
                physics->bodies[ti].velocity.e[2] += ( dx) * idt;
                physics->bodies[ti].velocity.e[1] += 2.0f * (f32)engine.delta_time;
            }
        }

        InputState *inp = platform_input(engine.platform);
        Vec3 move_input = vec3(0, 0, 0);
        /* R367: Shift+WASD is tool chords — character move only without Shift. */
        if (!input_key_down(inp, 289)) {
            if (input_key_down(inp, 97))  move_input.e[0] -= 1;
            if (input_key_down(inp, 100)) move_input.e[0] += 1;
            if (input_key_down(inp, 119)) move_input.e[2] -= 1;
            if (input_key_down(inp, 115)) move_input.e[2] += 1;
        }
        /* R364/R367: jump when free; Shift+Space is ALL STOP, selected Space is impulse. */
        character_update(&character, physics, (f32)engine.delta_time, move_input,
                          input_key_pressed(inp, 32) && selected_entity_id == 0 &&
                          !input_key_down(inp, 289));
        profiler_pop();

        profiler_pop();

        profiler_push("ecs_query");
        {
            /* Task-parallel ECS system: physics -> transform sync (Round 6). */
            ComponentType sync_types[] = { COMP_TRANSFORM, COMP_RIGID_BODY };
            ecs_parallel_for(world, tasks, sync_types, 2,
                             sys_sync_transform_from_physics, physics);
        }
        if (velocity_damping) {
            for (u32 bi = 1; bi < physics->count; bi++) {
                if (!physics->bodies[bi].is_static) {
                    physics->bodies[bi].velocity.e[0] *= 0.95f;
                    physics->bodies[bi].velocity.e[1] *= 0.95f;
                    physics->bodies[bi].velocity.e[2] *= 0.95f;
                }
            }
        }
        profiler_pop();

        Mat4 view = camera_view(&camera);
        if (third_person) {
            /* Third-person: move effective eye back by fwd*tp.
             * R438: canonical column-major view V = [R | t], translation is
             * in e[3][i] (row 3). New translation = t + R*fwd*tp; R*fwd is
             * the view-space offset, so add (R row i)·fwd*tp to e[3][i]. */
            f32 tp = third_person_dist;
            f32 dx = cam_fwd.e[0], dy = cam_fwd.e[1], dz = cam_fwd.e[2];
            /* R*cam_fwd: row i of R dotted with cam_fwd (row i = e[0..2][i]) */
            view.e[3][0] += (view.e[0][0]*dx + view.e[1][0]*dy + view.e[2][0]*dz) * tp;
            view.e[3][1] += (view.e[0][1]*dx + view.e[1][1]*dy + view.e[2][1]*dz) * tp;
            view.e[3][2] += (view.e[0][2]*dx + view.e[1][2]*dy + view.e[2][2]*dz) * tp;
        } else if (top_down_view) {
            /* top_down replaces view entirely; not combinable with third_person */
            view = mat4_lookat(
                vec3(camera.position.e[0], camera.position.e[1] + 30.0f, camera.position.e[2]),
                camera.position,
                vec3(0.0f, 0.0f, -1.0f)
            );
        }
        Mat4 proj = camera_projection(&camera);
        /* R446: jitter-free projection twin. TAA resolve accumulates the Halton
         * jitter into an (approximately) unjittered image, so temporal passes
         * that consume POST-TAA content (motion blur, TSR upscale) must
         * reproject with the unjittered VP pair — feeding them the jittered
         * pair double-compensates: the history fetch shifts by
         * (jitter_prev - jitter_curr) every frame, alternating up to ±1
         * texel, and the 0.85/0.90 history blends amplify that into
         * full-screen shimmer (measured mean|Δ| 1.15 -> 0.57 when the TSR
         * history mix was bypassed). Screen shake stays in both: it is real
         * image motion that TAA does not remove. */
        Mat4 proj_unjit = proj;

        {
            /* R48: Precomputed Halton(2,3) jitter offsets for 16 TAA samples.
             * Eliminates 2 per-frame loops with variable iteration count. */
            static const f32 halton_jitter[16][2] = {
                {  0.000000f, -0.333333f}, { -0.500000f,  0.333333f},
                {  0.500000f, -0.777778f}, { -0.750000f, -0.111111f},
                {  0.250000f,  0.555556f}, { -0.250000f, -0.555556f},
                {  0.750000f,  0.111111f}, { -0.875000f,  0.777778f},
                {  0.125000f, -0.925926f}, { -0.375000f, -0.259259f},
                {  0.625000f,  0.407407f}, { -0.625000f, -0.703704f},
                {  0.375000f, -0.037037f}, { -0.125000f,  0.629630f},
                {  0.875000f, -0.481481f}, { -0.937500f,  0.185185f}
            };
            u32 idx = taa_frame % 16;
            /* R428: the scene renders into the rw x rh offscreen target
             * (render_scale 0.5 default), so jitter must be normalized by
             * rw/rh, not the window w/h — using w/h doubled the amplitude,
             * and a minimized window (w==0) injected inf/NaN into proj.
             * Guard against zero regardless. */
            if (rw > 0 && rh > 0) {
                /* R446: BREAK_JITTER=0 kill-switch for temporal-artifact
                 * diagnosis (jitter feeds TAA *and* TSR history chains). */
                const char *je = getenv("BREAK_JITTER");
                if (!je || atoi(je)) {
                    proj.e[2][0] += halton_jitter[idx][0] / (f32)rw;
                    proj.e[2][1] += halton_jitter[idx][1] / (f32)rh;
                }
            }
        }
        if (screen_shake > 0.001f) {
            /* R57-fix: Hash-based pseudo-random shake — avoids 2× sinf/cosf per frame.
             * Previous quadratic approx was wrong for large angles; hash gives good
             * randomness without any trig. Shake only affects proj.e[2][0..1] by ≤0.015. */
            u32 fc = (u32)engine.frame_count;
            u32 shake_hash = fc * 1103515245u + 12345u;          /* LCG hash */
            f32 shx = (f32)(shake_hash & 0xFFFF) * (1.0f / 65536.0f) - 0.5f;  /* [-0.5, 0.5] */
            f32 shy = (f32)((shake_hash >> 16) & 0xFFFF) * (1.0f / 65536.0f) - 0.5f;
            proj.e[2][0] += (shx * 0.02f) * screen_shake;
            proj.e[2][1] += (shy * 0.02f) * screen_shake;
            /* R446: shake is real image motion — keep it in the jitter-free
             * twin too (only the Halton TAA jitter is excluded). */
            proj_unjit.e[2][0] += (shx * 0.02f) * screen_shake;
            proj_unjit.e[2][1] += (shy * 0.02f) * screen_shake;
            screen_shake *= 0.92f;
        } else {
            screen_shake = 0.0f;
        }
        Mat4 curr_view_proj = mat4_mul_proj_view(proj, view);
        Mat4 curr_view_proj_unjit = mat4_mul_proj_view(proj_unjit, view);
        Frustum frame_frustum = frustum_from_vp(&curr_view_proj);
        /* Pre-compute inverse projection once for skybox + all post-effects.
         * R47+R53-fix: Analytical inv(proj) includes TAA jitter / screen shake.
         * Only 3 divisions + 6 muls vs generic mat4_inverse (~120 muls + 1 div). */
        Mat4 frame_inv_proj = mat4_inv_perspective(proj);
        /* R446: analytic inverse of the jitter-free twin — same code path as
         * frame_inv_proj, and more accurate than a generic mat4_inverse at
         * far depth (near/far 1e4). */
        Mat4 frame_inv_proj_unjit = mat4_inv_perspective(proj_unjit);

        bool underwater = water.enabled && camera.position.e[1] < water.water_y;
        debug_ui_begin(&ui);
        debug_ui_set_fps(&ui, (f32)engine.fps,
                         (f32)(engine.delta_time * 1000.0));
        fps_history[fps_history_idx % 64] = (f32)engine.delta_time * 1000.0f;
        fps_history_idx++;

        /* Compute dynamic-body CoM once per frame — used for both drift accumulation
         * (after the ui.visible gate) and display (inside the gate). */
        Vec3 frame_com = vec3(0,0,0);
        f32 frame_com_mass = 0.0f;
        if (physics->count > 1) {
            for (u32 bi = 1; bi < physics->count; bi++) {
                if (physics->bodies[bi].is_static) continue;
                frame_com.e[0] += physics->bodies[bi].mass * physics->bodies[bi].position.e[0];
                frame_com.e[1] += physics->bodies[bi].mass * physics->bodies[bi].position.e[1];
                frame_com.e[2] += physics->bodies[bi].mass * physics->bodies[bi].position.e[2];
                frame_com_mass += physics->bodies[bi].mass;
            }
            if (frame_com_mass > 0.01f)
                frame_com = vec3_scale(frame_com, 1.0f / frame_com_mass);
        }

        if (ui.visible) {
            debug_ui_text(&ui, "FPS: %.0f (%.2f ms)  Pos: (%.1f,%.1f,%.1f)  Speed: %.0f  Sun: %.1f/%.1f (%.0f°/%.0f°)  VSync: %s%s", engine.fps, engine.delta_time * 1000.0, camera.position.e[0], camera.position.e[1], camera.position.e[2], camera.move_speed, sun_azimuth, sun_elevation, sun_azimuth * 57.2958f, sun_elevation * 57.2958f, vsync_on ? "on" : "off", tod_cycle ? "  [TOD]" : "");
            /* R445: character ground state for the physics showcase — the
             * elevator platform carrying (R437 ground_body) is observable here
             * while standing on it. UINT32_MAX body = unsupported. */
            debug_ui_text(&ui, "grounded: %d (body %u)", character.grounded ? 1 : 0, character.ground_body);
            {
                f32 tod_hours = fmodf(sun_azimuth / (2.0f * 3.14159265f) * 24.0f + 12.0f, 24.0f);
                /* R428: fmodf keeps the sign of its dividend, so a negative
                 * sun_azimuth yields tod_hours < 0 and (u32)tod_hours is UB.
                 * Clamp in float to [0,24) before converting. */
                tod_hours = fminf(fmaxf(tod_hours, 0.0f), 23.9999f);
                u32 hh = (u32)tod_hours;
                u32 mm = (u32)((tod_hours - (f32)hh) * 60.0f);
                static const char *daynight[] = {"Night", "Dawn", "Morning", "Noon", "Afternoon", "Dusk", "Evening", "Night"};
                u32 dn = hh < 4 ? 7 : hh < 6 ? 1 : hh < 10 ? 2 : hh < 14 ? 3 : hh < 17 ? 4 : hh < 19 ? 5 : hh < 21 ? 6 : 7;
                debug_ui_text(&ui, "Time: %02u:%02u (%s)", hh, mm, daynight[dn]);
            }
            {
                static f32 fps_min = 9999.0f, fps_max = 0.0f;
                if (engine.frame_count > 30) {
                    f32 cur_fps = (f32)engine.fps;
                    if (cur_fps < fps_min) fps_min = cur_fps;
                    if (cur_fps > fps_max) fps_max = cur_fps;
                    if (fps_max > fps_min) debug_ui_text(&ui, "FPS range: %.0f - %.0f  %s", fps_min, fps_max, (fps_max - fps_min) > fps_min * 0.2f ? "[UNSTABLE]" : "[stable]");
                }
            }
            {
                debug_ui_text(&ui, "Terrain height: %.2f  Above: %.2f", cam_terrain_h, camera.position.e[1] - cam_terrain_h);
            }
            {
                f32 fwd_x = cam_fwd.e[0], fwd_y = cam_fwd.e[1], fwd_z = cam_fwd.e[2];
                f32 rx = camera.position.e[0], ry = camera.position.e[1], rz = camera.position.e[2];
                f32 step_sz = 0.5f;
                bool hit = false;
                f32 hit_h = 0.0f;
                for (i32 ri = 0; ri < 200; ri++) {
                    rx += fwd_x * step_sz; ry += fwd_y * step_sz; rz += fwd_z * step_sz;
                    if (rx < 0 || rz < 0 || rx >= (f32)terrain.grid_size * terrain.scale || rz >= (f32)terrain.grid_size * terrain.scale) break;
                    f32 ray_height = terrain_get_height(&terrain, rx, rz);
                    if (ry <= ray_height) { hit = true; hit_h = ray_height; break; }
                }
                if (hit) {
                    f32 rd2 = (rx - camera.position.e[0])*(rx - camera.position.e[0]) + (rz - camera.position.e[2])*(rz - camera.position.e[2]);
                    f32 rd = rd2 > 1e-12f ? rd2 * fast_rsqrt(rd2) : 0.0f;
                    debug_ui_text(&ui, "Look-at terrain: (%.1f,%.1f,%.1f) dist=%.1f", rx, hit_h, rz, rd);
                }
            }
        {
            static const char bars[] = " .:;+=xX#";
            char graph[68] = "Frame: [";
            u32 gi;
            for (gi = 0; gi < 56; gi++) {
                u32 hidx = (fps_history_idx + gi) % 64;
                f32 ms = fps_history[hidx];
                u32 lvl = ms > 33.3f ? 8 : ms > 16.7f ? (u32)(ms / 4.2f) : (u32)(ms / 2.1f);
                if (lvl > 8) lvl = 8;
                graph[8 + gi] = bars[lvl];
            }
            graph[8 + gi] = ']';
            graph[8 + gi + 1] = '\0';
            f32 avg_ms = 0.0f;
            for (u32 ai = 0; ai < 64; ai++) avg_ms += fps_history[ai];
            avg_ms /= 64.0f;
            debug_ui_text(&ui, "%s avg=%.1fms", graph, avg_ms);
        }
        if (bench_frames > 0)
            debug_ui_text(&ui, ">>> BENCHMARK: %d frames remaining <<<", bench_frames);
        if (bench_result_show > 0) {
            f64 bavg = bench_start / 120.0 * 1000.0;
            debug_ui_text(&ui, "BENCHMARK RESULT: %.2f ms avg (%.0f FPS bare)", bavg, 1000.0 / bavg);
        }
        debug_ui_text(&ui, "Render: %ux%u -> %ux%u (%.0f%%)", rw, rh, w, h, render_scale * 100.0f);
        debug_ui_text(&ui, "Shadow cascades: [%.2f, %.2f, %.2f, %.2f, %.2f]", render.cascade_splits[0], render.cascade_splits[1], render.cascade_splits[2], render.cascade_splits[3], render.cascade_splits[4]);
        debug_ui_text(&ui, "Entities: %u  Physics: %u/%u  Collisions: %u  Draws: %u  Tris: %u  Culled: %u%s%s",
                      world->entity_count - 1, physics->count, physics->capacity, physics->collision_count, draw_calls, tri_count, culled_count,
                      wireframe_mode ? "  [WIREFRAME]" : "",
                      !gravity_enabled ? "  [ZERO-G]" : velocity_damping ? "  [DAMPING]" : "",
                      physics_mode == 3 ? "  [CUSTOM-G]" : "");
        {
            Vec3 eff_grav = physics_mode == 0 ? vec3(0, -9.81f, 0) : physics_mode == 3 ? custom_gravity : vec3(0,0,0);
            debug_ui_text(&ui, "Gravity: (%.1f,%.1f,%.1f) mode=%u", eff_grav.e[0], eff_grav.e[1], eff_grav.e[2], physics_mode);
        }
        {
            /* Throttle physics debug stats to every 10 frames (7+ O(n) loops incl. one O(n²)).
             * R446: the debug_ui_text calls used to live inside the throttle
             * gate, so this whole block vanished 9 frames out of 10 and every
             * UI line below it jumped up/down each frame — the reported "debug
             * text flicker". Sticky section: recompute + re-emit only on
             * throttle frames, replay the cached lines in between. Same value
             * cadence as before, but a stable layout. */
            static u32 phys_stats_frame = 0;
            bool phys_refresh = engine.frame_count - phys_stats_frame >= 10 || phys_stats_frame == 0;
            if (phys_refresh) phys_stats_frame = (u32)engine.frame_count;
            debug_ui_sticky_begin(&ui, phys_refresh);
            if (phys_refresh) {
            f32 max_speed = 0.0f;
            u32 fastest_id = 0;
            static f32 speed_record = 0.0f;
            static f32 prev_total_ke = 0.0f;
            static f32 prev_total_energy = 0.0f;
            f32 max_accel = 0.0f;
            f32 max_vy_up = 0.0f, max_vy_down = 0.0f;
            u32 vy_b[4] = {0, 0, 0, 0};
            f32 max_ke = 0.0f;
            u32 max_ke_id = 0;
            f32 total_ke = 0.0f;
            f32 total_mass = 0.0f;
            f32 total_pe = 0.0f;
            f32 speed_sum = 0.0f;
            Vec3 vel_sum = vec3(0, 0, 0);
            f32 mass_speed_sum = 0.0f;
            f32 speed_sq_sum = 0.0f;
            f32 vx2 = 0.0f, vy2 = 0.0f, vz2 = 0.0f;
            u32 moving = 0;
            u32 static_count = 0;
            u32 falling_count = 0;
            u32 grounded_count = 0;
            u32 resting_count = 0;
            f32 rest_ke = 0.0f;
            f32 rest_mass = 0.0f;
            f32 max_displacement = 0.0f;
            u32 max_disp_id = 0;
            f32 avg_displacement = 0.0f;
            u32 hottest_body = 0;
            u32 hottest_cols = 0;
            u32 sb[4] = {0, 0, 0, 0};
            u32 kb[4] = {0, 0, 0, 0};
            u32 pb[4] = {0, 0, 0, 0};
            u32 agl_b[4] = {0, 0, 0, 0};
            f32 farthest_dist = 0.0f;
            u32 farthest_id = 0;
            f32 nearest_dist = 1e9f;
            u32 nearest_id = 0;
            u32 in_front = 0;
            f32 min_agl = 1e9f;
            u32 min_agl_id = 0;
            f32 avg_agl = 0.0f;
            u32 agl_count = 0;
            u32 dyn_count = 0;
            f32 age_sum = 0.0f;
            u32 age_young = 0, age_mid = 0, age_old = 0, age_ancient = 0;
            f32 min_y = 1e9f, max_y = -1e9f;
            for (u32 bi = 1; bi < physics->count; bi++) {
                if (physics->bodies[bi].is_static) { static_count++; continue; }
                f32 s = vec3_len(physics->bodies[bi].velocity);
                if (s > max_speed) { max_speed = s; fastest_id = bi; }
                if (s > speed_record) speed_record = s;
                f32 a = vec3_len(physics->bodies[bi].acceleration);
                if (a > max_accel) max_accel = a;
                if (physics->bodies[bi].velocity.e[1] > max_vy_up) max_vy_up = physics->bodies[bi].velocity.e[1];
                if (physics->bodies[bi].velocity.e[1] < max_vy_down) max_vy_down = physics->bodies[bi].velocity.e[1];
                f32 vy = physics->bodies[bi].velocity.e[1];
                if (vy < -5.0f) vy_b[0]++; else if (vy < 0.0f) vy_b[1]++; else if (vy < 5.0f) vy_b[2]++; else vy_b[3]++;
                f32 ke = 0.5f * physics->bodies[bi].mass * s * s;
                total_ke += ke;
                if (ke < 1.0f) kb[0]++; else if (ke < 10.0f) kb[1]++; else if (ke < 50.0f) kb[2]++; else kb[3]++;
                if (0.5f * physics->bodies[bi].mass * s * s > max_ke) { max_ke = 0.5f * physics->bodies[bi].mass * s * s; max_ke_id = bi; }
                f32 pe_body = physics->bodies[bi].mass * 9.81f * physics->bodies[bi].position.e[1];
                total_pe += pe_body;
                if (pe_body < 0.0f) pb[0]++; else if (pe_body < 10.0f) pb[1]++; else if (pe_body < 100.0f) pb[2]++; else pb[3]++;
                total_mass += physics->bodies[bi].mass;
                if (s > 0.1f) { speed_sum += s; moving++; vel_sum = vec3_add(vel_sum, physics->bodies[bi].velocity); }
                mass_speed_sum += physics->bodies[bi].mass * s;
                speed_sq_sum += s * s;
                vx2 += physics->bodies[bi].velocity.e[0] * physics->bodies[bi].velocity.e[0];
                vy2 += physics->bodies[bi].velocity.e[1] * physics->bodies[bi].velocity.e[1];
                vz2 += physics->bodies[bi].velocity.e[2] * physics->bodies[bi].velocity.e[2];
                if (physics->bodies[bi].velocity.e[1] < -1.0f) falling_count++;
                dyn_count++;
                age_sum += (f32)(engine.frame_count - physics->bodies[bi].spawn_frame) * (f32)engine.delta_time;
                f32 age_s = (f32)(engine.frame_count - physics->bodies[bi].spawn_frame) * (f32)engine.delta_time;
                if (age_s < 5.0f) age_young++; else if (age_s < 20.0f) age_mid++; else if (age_s < 60.0f) age_old++; else age_ancient++;
                if (physics->bodies[bi].position.e[1] < min_y) min_y = physics->bodies[bi].position.e[1];
                if (physics->bodies[bi].position.e[1] > max_y) max_y = physics->bodies[bi].position.e[1];
                if (s < 1.0f) sb[0]++; else if (s < 5.0f) sb[1]++; else if (s < 15.0f) sb[2]++; else sb[3]++;
                f32 cd = vec3_len(vec3_sub(physics->bodies[bi].position, camera.position));
                if (cd > farthest_dist) { farthest_dist = cd; farthest_id = bi; }
                if (cd < nearest_dist) { nearest_dist = cd; nearest_id = bi; }
                Vec3 to_body = vec3_sub(physics->bodies[bi].position, camera.position);
                if (vec3_dot(to_body, cam_fwd) > 0.0f) in_front++;
                f32 agl = physics->bodies[bi].position.e[1] - terrain_get_height(&terrain, physics->bodies[bi].position.e[0], physics->bodies[bi].position.e[2]);
                if (agl < min_agl) { min_agl = agl; min_agl_id = bi; }
                avg_agl += agl;
                agl_count++;
                if (agl < 0.5f) grounded_count++;
                if (agl < 1.0f) agl_b[0]++; else if (agl < 5.0f) agl_b[1]++; else if (agl < 15.0f) agl_b[2]++; else agl_b[3]++;
                if (physics->bodies[bi].rest_frames > 60) { resting_count++; rest_ke += 0.5f * physics->bodies[bi].mass * s * s; rest_mass += physics->bodies[bi].mass; }
                f32 disp = vec3_len(vec3_sub(physics->bodies[bi].position, physics->bodies[bi].spawn_pos));
                if (disp > max_displacement) { max_displacement = disp; max_disp_id = bi; }
                avg_displacement += disp;
                if (physics->bodies[bi].collision_count > hottest_cols) { hottest_cols = physics->bodies[bi].collision_count; hottest_body = bi; }
            }
                if (max_speed > 0.1f) debug_ui_text(&ui, "Speed: fastest #%u at %.1f m/s  record: %.1f  max accel: %.1f m/s²  vy: +%.1f/%.1f  vy hist: fast↓%u slow↓%u slow↑%u fast↑%u", fastest_id, max_speed, speed_record, max_accel, max_vy_up, max_vy_down, vy_b[0], vy_b[1], vy_b[2], vy_b[3]);
            if (total_ke > 0.01f || total_pe > 0.01f) {
                f32 pe_ref = total_pe - total_mass * 9.81f * min_y;
                f32 pe_ke = total_ke > 0.1f ? pe_ref / total_ke : 0.0f;
                const char *balance = pe_ke > 3.0f ? "PE-heavy" : pe_ke < 0.33f ? "KE-heavy" : "balanced";
                f32 total_energy = total_ke + pe_ref;
                const char *etrend = fabsf(total_energy - prev_total_energy) < 1.0f ? "→" : total_energy > prev_total_energy ? "↑" : "↓";
                debug_ui_text(&ui, "Energy: KE=%.1f PE=%.1f (ref: %.1f) Total=%.1fJ %s  PE/KE=%.1f [%s]  max KE: #%u (%.1fJ)  avg: %.2f J/body  %s", total_ke, pe_ref, min_y, total_energy, etrend, pe_ke, balance, max_ke_id, max_ke, total_ke / (f32)(physics->count - 1 - static_count), total_ke > prev_total_ke + 0.5f ? "↑" : total_ke < prev_total_ke - 0.5f ? "↓" : "→");
                prev_total_ke = total_ke;
                prev_total_energy = total_energy;
            }
            if (total_mass > 0.01f) debug_ui_text(&ui, "System mass: %.1f kg", total_mass);
            if (moving > 0) {
                debug_ui_text(&ui, "Avg speed: %.1f m/s  mass-wtd: %.1f m/s  v/a: %.1f (%u/%u moving)", speed_sum / (f32)moving, total_mass > 0.01f ? mass_speed_sum / total_mass : 0.0f, max_accel > 0.01f ? (speed_sum / (f32)moving) / max_accel : 0.0f, moving, physics->count - 1);
                Vec3 avg_vel = vec3_scale(vel_sum, 1.0f / (f32)moving);
                f32 bearing = atan2f(avg_vel.e[0], avg_vel.e[2]) * 57.2958f;
                if (bearing < 0) bearing += 360.0f;
                const char *compass = (bearing < 22.5f || bearing >= 337.5f) ? "N" : bearing < 67.5f ? "NE" : bearing < 112.5f ? "E" : bearing < 157.5f ? "SE" : bearing < 202.5f ? "S" : bearing < 247.5f ? "SW" : bearing < 292.5f ? "W" : "NW";
                debug_ui_text(&ui, "Avg direction: %.0f° (%s)", bearing, compass);
            }
            if (physics->count > 2) {
                f32 avg_spd = speed_sum / (f32)(physics->count - 1 - static_count);
                f32 spd_var = speed_sq_sum / (f32)(physics->count - 1 - static_count) - avg_spd * avg_spd;
                debug_ui_text(&ui, "Speed: <1m/s:%u <5:%u <15:%u 15+:%u  σ=%.1f", sb[0], sb[1], sb[2], sb[3], sqrtf(spd_var > 0 ? spd_var : 0));
                debug_ui_text(&ui, "KE: <1J:%u <10:%u <50:%u 50+:%u", kb[0], kb[1], kb[2], kb[3]);
                debug_ui_text(&ui, "PE: <0:%u <10:%u <100:%u 100+:%u", pb[0], pb[1], pb[2], pb[3]);
                const char *dominant = vx2 >= vy2 && vx2 >= vz2 ? "X" : vy2 >= vz2 ? "Y" : "Z";
                debug_ui_text(&ui, "Velocity axis: X=%.0f Y=%.0f Z=%.0f  dominant: %s  flow: (%.2f,%.2f,%.2f)", vx2, vy2, vz2, dominant, vel_sum.e[0], vel_sum.e[1], vel_sum.e[2]);
            }
            if (static_count > 0) debug_ui_text(&ui, "Static: %u  Dynamic: %u  Falling: %u  Grounded: %u  Resting: %u (KE=%.2fJ)", static_count, physics->count - 1 - static_count, falling_count, grounded_count, resting_count, rest_ke);
            if (dyn_count > 0) debug_ui_text(&ui, "Entity age: avg %.1f s  histogram: <5s:%u <20s:%u <60s:%u 60+s:%u  height: [%.1f, %.1f]", age_sum / (f32)dyn_count, age_young, age_mid, age_old, age_ancient, min_y, max_y);
            if (dyn_count > 1) {
                f32 heights[64];
                u32 nh = 0;
                for (u32 bi = 1; bi < physics->count && nh < 64; bi++) {
                    if (!physics->bodies[bi].is_static) heights[nh++] = physics->bodies[bi].position.e[1];
                }
                qsort(heights, nh, sizeof(f32), cmp_f32);
                debug_ui_text(&ui, "Height median: %.1f (p25=%.1f p75=%.1f)", heights[nh/2], heights[nh/4], heights[nh*3/4]);
                f32 hmean = 0.0f;
                for (u32 i = 0; i < nh; i++) hmean += heights[i];
                hmean /= (f32)nh;
                f32 hvar = 0.0f;
                for (u32 i = 0; i < nh; i++) { f32 d = heights[i] - hmean; hvar += d * d; }
                f32 hstd = sqrtf(hvar / (f32)nh);
                u32 outliers = 0;
                for (u32 i = 0; i < nh; i++) if (fabsf(heights[i] - hmean) > 2.0f * hstd) outliers++;
                if (outliers > 0) debug_ui_text(&ui, "Height outliers: %u (z>2, std=%.1f)", outliers, hstd);
                f32 speeds[64];
                u32 ns = 0;
                for (u32 bi = 1; bi < physics->count && ns < 64; bi++) {
                    if (!physics->bodies[bi].is_static) speeds[ns++] = vec3_len(physics->bodies[bi].velocity);
                }
                qsort(speeds, ns, sizeof(f32), cmp_f32);
                if (ns > 1) {
                    f32 s_mean = 0.0f;
                    for (u32 si = 0; si < ns; si++) s_mean += speeds[si];
                    s_mean /= (f32)ns;
                    f32 s_var = 0.0f;
                    for (u32 si = 0; si < ns; si++) { f32 d = speeds[si] - s_mean; s_var += d * d; }
                    f32 s_std = sqrtf(s_var / (f32)ns);
                    f32 cv = s_mean > 0.01f ? s_std / s_mean : 0.0f;
                    debug_ui_text(&ui, "Speed p50=%.1f p90=%.1f p99=%.1f m/s  spread=%.1f  CV=%.2f", speeds[ns/2], speeds[ns*9/10], speeds[ns-1], speeds[ns-1] - speeds[0], cv);
                }
            }
            if (farthest_dist > 1.0f) {
                debug_ui_text(&ui, "Nearest: #%u at %.1f m  Farthest: #%u at %.1f m  In front: %u  fwd density: %.2f/m", nearest_id, nearest_dist, farthest_id, farthest_dist, in_front, farthest_dist > 1.0f ? (f32)in_front / farthest_dist : 0.0f);
                if (nearest_dist < 1e8f) {
                    Vec3 tn = vec3_sub(physics->bodies[nearest_id].position, camera.position);
                    f32 nb = atan2f(tn.e[0], tn.e[2]) * 57.2958f;
                    if (nb < 0) nb += 360.0f;
                    const char *nc = (nb < 22.5f || nb >= 337.5f) ? "N" : nb < 67.5f ? "NE" : nb < 112.5f ? "E" : nb < 157.5f ? "SE" : nb < 202.5f ? "S" : nb < 247.5f ? "SW" : nb < 292.5f ? "W" : "NW";
                    debug_ui_text(&ui, "Nearest bearing: %.0f° (%s)", nb, nc);
                }
            }
            if (min_agl < 1e8f) debug_ui_text(&ui, "Lowest AGL: #%u at %.2f m  avg AGL: %.1f", min_agl_id, min_agl, agl_count > 0 ? avg_agl / (f32)agl_count : 0.0f);
            if (max_displacement > 0.5f) debug_ui_text(&ui, "Displacement: max #%u at %.1f m  avg %.1f m from spawn", max_disp_id, max_displacement, dyn_count > 0 ? avg_displacement / (f32)dyn_count : 0.0f);
            if (hottest_cols > 0) debug_ui_text(&ui, "Collision hot body: #%u (%u collisions  %.1f/s)", hottest_body, hottest_cols, hottest_cols / total_time);
            if (physics->hot_pair_count > 2) debug_ui_text(&ui, "Hot pair: #%u-#%u (%u combined)", physics->hot_pair_a, physics->hot_pair_b, physics->hot_pair_count);
            if (physics->count > 2) {
                u32 cluster_id[64];
                u32 nclusters = 0;
                for (u32 i = 0; i < 64; i++) cluster_id[i] = i;
                for (u32 ai = 1; ai < physics->count && ai < 64; ai++) {
                    for (u32 bi2 = ai + 1; bi2 < physics->count && bi2 < 64; bi2++) {
                        Vec3 dv = vec3_sub(physics->bodies[ai].position, physics->bodies[bi2].position);
                        f32 d2 = dv.e[0]*dv.e[0] + dv.e[1]*dv.e[1] + dv.e[2]*dv.e[2];
                        if (d2 < 25.0f) {
                            u32 ca = cluster_id[ai], cb = cluster_id[bi2];
                            while (cluster_id[ca] != ca) ca = cluster_id[ca];
                            while (cluster_id[cb] != cb) cb = cluster_id[cb];
                            if (ca != cb) cluster_id[ca > cb ? ca : cb] = ca < cb ? ca : cb;
                        }
                    }
                }
                for (u32 i = 1; i < physics->count && i < 64; i++) {
                    u32 root = i;
                    while (cluster_id[root] != root) root = cluster_id[root];
                    if (root == i) nclusters++;
                }
                if (nclusters > 0) debug_ui_text(&ui, "Entity clusters: %u (5m radius)", nclusters);
            }
            if (physics->count > 1) {
                Vec3 bmin = physics->bodies[1].position, bmax = physics->bodies[1].position;
                for (u32 bi = 2; bi < physics->count; bi++) {
                    if (physics->bodies[bi].position.e[0] < bmin.e[0]) bmin.e[0] = physics->bodies[bi].position.e[0];
                    if (physics->bodies[bi].position.e[1] < bmin.e[1]) bmin.e[1] = physics->bodies[bi].position.e[1];
                    if (physics->bodies[bi].position.e[2] < bmin.e[2]) bmin.e[2] = physics->bodies[bi].position.e[2];
                    if (physics->bodies[bi].position.e[0] > bmax.e[0]) bmax.e[0] = physics->bodies[bi].position.e[0];
                    if (physics->bodies[bi].position.e[1] > bmax.e[1]) bmax.e[1] = physics->bodies[bi].position.e[1];
                    if (physics->bodies[bi].position.e[2] > bmax.e[2]) bmax.e[2] = physics->bodies[bi].position.e[2];
                }
                f32 span = vec3_len(vec3_sub(bmax, bmin));
                Vec3 bsz = vec3_sub(bmax, bmin);
                f32 bounds_volume = bsz.e[0] * bsz.e[1] * bsz.e[2];
                f32 density = bounds_volume > 1.0f ? (f32)(physics->count - 1) / bounds_volume : 0.0f;
                debug_ui_text(&ui, "Bodies span: %.1f  density: %.4f/m³  bounds: (%.0f,%.0f,%.0f)-(%.0f,%.0f,%.0f)", span, density, bmin.e[0], bmin.e[1], bmin.e[2], bmax.e[0], bmax.e[1], bmax.e[2]);
            }
            if (physics->count > 2) {
                f32 closest_dist = 1e9f;
                u32 ca = 0, cb = 0;
                f32 nn_sum = 0.0f;
                u32 nn_count = 0;
                for (u32 ai = 1; ai < physics->count; ai++) {
                    f32 nn_min = 1e9f;
                    for (u32 bi2 = 1; bi2 < physics->count; bi2++) {
                        if (bi2 == ai) continue;
                        f32 d = vec3_len(vec3_sub(physics->bodies[ai].position, physics->bodies[bi2].position));
                        if (d < closest_dist) { closest_dist = d; ca = ai; cb = bi2; }
                        if (d < nn_min) nn_min = d;
                    }
                    if (!physics->bodies[ai].is_static && nn_min < 1e8f) { nn_sum += nn_min; nn_count++; }
                }
                if (closest_dist < 1e8f) {
                    f32 rel_v = vec3_len(vec3_sub(physics->bodies[ca].velocity, physics->bodies[cb].velocity));
                    Vec3 mid = vec3_scale(vec3_add(physics->bodies[ca].position, physics->bodies[cb].position), 0.5f);
                    f32 mid_h = terrain_get_height(&terrain, mid.e[0], mid.e[2]);
                    debug_ui_text(&ui, "Closest pair: %u-%u dist=%.1f  rel.v=%.1f m/s  terrain=%.1f  avg NN: %.1f m", ca, cb, closest_dist, rel_v, mid_h, nn_count > 0 ? nn_sum / (f32)nn_count : 0.0f);
                }
            }
            if (physics->count > 1) {
                f32 tmass = 0.0f;
                Vec3 com = vec3(0,0,0);
                for (u32 bi = 0; bi < physics->count; bi++) {
                    f32 m = physics->bodies[bi].mass;
                    com.e[0] += physics->bodies[bi].position.e[0] * m;
                    com.e[1] += physics->bodies[bi].position.e[1] * m;
                    com.e[2] += physics->bodies[bi].position.e[2] * m;
                    tmass += m;
                }
                if (tmass > 0.0f) {
                    com = vec3_scale(com, 1.0f / tmass);
                    debug_ui_text(&ui, "Center of mass: (%.1f,%.1f,%.1f)", com.e[0], com.e[1], com.e[2]);
                }
                Vec3 momentum = vec3(0,0,0);
                Vec3 ang_mom = vec3(0,0,0);
                for (u32 bi = 0; bi < physics->count; bi++) {
                    if (physics->bodies[bi].is_static) continue;
                    Vec3 p = vec3_scale(physics->bodies[bi].velocity, physics->bodies[bi].mass);
                    momentum.e[0] += p.e[0];
                    momentum.e[1] += p.e[1];
                    momentum.e[2] += p.e[2];
                    Vec3 r = physics->bodies[bi].position;
                    Vec3 rxp = vec3_cross(r, p);
                    ang_mom.e[0] += rxp.e[0];
                    ang_mom.e[1] += rxp.e[1];
                    ang_mom.e[2] += rxp.e[2];
                }
            f32 mom_mag = vec3_len(momentum);
            static f32 mom_record = 0.0f;
            static f32 prev_mom_mag = 0.0f;
            static Vec3 prev_momentum = {{0,0,0}};
            if (mom_mag > mom_record) mom_record = mom_mag;
            if (mom_mag > 0.01f) {
                f32 mb = atan2f(momentum.e[0], momentum.e[2]) * 57.2958f;
                if (mb < 0) mb += 360.0f;
                const char *mc = (mb < 22.5f || mb >= 337.5f) ? "N" : mb < 67.5f ? "NE" : mb < 112.5f ? "E" : mb < 157.5f ? "SE" : mb < 202.5f ? "S" : mb < 247.5f ? "SW" : mb < 292.5f ? "W" : "NW";
                f32 mom_drift = fabsf(mom_mag - prev_mom_mag);
                f32 mom_dot = mom_mag > 0.01f && prev_mom_mag > 0.01f ? vec3_dot(momentum, prev_momentum) / (mom_mag * prev_mom_mag) : 0.0f;
                if (mom_dot > 1.0f) { mom_dot = 1.0f; }
                if (mom_dot < -1.0f) { mom_dot = -1.0f; }
                debug_ui_text(&ui, "Momentum: (%.1f,%.1f,%.1f) |p|=%.1f  record: %.1f  drift: %.2f/s  persist: %.2f  dir: %.0f° (%s)", momentum.e[0], momentum.e[1], momentum.e[2], mom_mag, mom_record, engine.delta_time > 0.0001f ? mom_drift / (f32)engine.delta_time : 0.0f, mom_dot, mb, mc);
                prev_mom_mag = mom_mag;
                prev_momentum = momentum;
            }
            f32 ang = vec3_len(ang_mom);
            if (ang > 0.1f) debug_ui_text(&ui, "Angular momentum: (%.1f,%.1f,%.1f) |L|=%.1f", ang_mom.e[0], ang_mom.e[1], ang_mom.e[2], ang);
            }
            if (collision_peak > 0) {
                f32 energy_per_col = physics->collision_count > 0 ? physics->total_impulse_applied / (f32)physics->collision_count * (total_mass > 0.01f ? mass_speed_sum / total_mass : 1.0f) * 0.5f : 0.0f;
                debug_ui_text(&ui, "Collision peak: %u (total: %u  rate: %.1f/s  ~%.1fJ/col  avg impact v: %.1f m/s)%s", collision_peak, physics->collision_count, physics->collision_count / total_time, energy_per_col, physics->collision_count > 0 ? sqrtf(physics->total_collision_speed / (f32)physics->collision_count) : 0.0f, collision_flash > 0.0f ? "  !" : "");
            }
            if (collision_flash > 0.0f) {
                f32 cdist = vec3_len(vec3_sub(last_collision_pos, camera.position));
                debug_ui_text(&ui, "Last collision: (%.1f,%.1f,%.1f) %u frames ago  dist=%.1f", last_collision_pos.e[0], last_collision_pos.e[1], last_collision_pos.e[2], engine.frame_count - last_collision_frame, cdist);
            }
            if (physics->collision_center_count > 0) {
                f32 cc_inv = 1.0f / (f32)physics->collision_center_count;
                debug_ui_text(&ui, "Collision center: (%.1f,%.1f,%.1f) from %u collisions", physics->collision_center.e[0] * cc_inv, physics->collision_center.e[1] * cc_inv, physics->collision_center.e[2] * cc_inv, physics->collision_center_count);
            }
            if (physics->respawn_count > 0) {
                f32 imp_per_col = physics->collision_count > 0 ? physics->total_impulse_applied / (f32)physics->collision_count : 0.0f;
                static f32 prev_ipc = 0.0f;
                const char *ipc_trend = fabsf(imp_per_col - prev_ipc) < 0.05f ? "→" : imp_per_col > prev_ipc ? "↑" : "↓";
                debug_ui_text(&ui, "Respawns: %u  Impulse: %.0f Ns (avg %.1f/col %s  %.1f Ns/s)", physics->respawn_count, physics->total_impulse_applied, imp_per_col, ipc_trend, physics->total_impulse_applied / total_time);
                prev_ipc = imp_per_col;
            }
            debug_ui_text(&ui, "Mem: ~%zu KB (entities %zu + physics %zu)",
                (world->entity_count * (sizeof(CTransform)+sizeof(CMeshRef)+sizeof(CRigidBody)) + physics->count * sizeof(RigidBody)) / 1024,
                world->entity_count * (sizeof(CTransform)+sizeof(CMeshRef)+sizeof(CRigidBody)),
                physics->count * sizeof(RigidBody));
                f32 spawn_rate = total_time > 1.0f ? (f32)(physics->count - 1) / (f32)total_time : 0.0f;
                f32 time_to_cap = spawn_rate > 0.01f ? ((f32)physics->capacity - (f32)physics->count) / spawn_rate : -1.0f;
                if (time_to_cap > 0.0f && time_to_cap < 3600.0f) {
                    debug_ui_text(&ui, "Session: frame %u  uptime %.0fs  spawn: %.2f/s  cap %u in %.0fs", (u32)engine.frame_count, total_time, spawn_rate, physics->capacity, time_to_cap);
                } else {
                    debug_ui_text(&ui, "Session: frame %u  uptime %.0fs  spawn: %.2f/s", (u32)engine.frame_count, total_time, spawn_rate);
                }
            if (physics->count > 1) {
                u32 dyn = physics->count - 1 - static_count;
                if (dyn > 0) {
                    debug_ui_text(&ui, "Activity: %u moving / %u resting / %u falling / %u grounded (%u total)  rest mass: %.0f/%.0f (%.0f%%)", moving, resting_count, falling_count, grounded_count, dyn, rest_mass, total_mass, total_mass > 0.01f ? rest_mass / total_mass * 100.0f : 0.0f);
                    debug_ui_text(&ui, "AGL: <1m:%u <5m:%u <15m:%u 15m+:%u", agl_b[0], agl_b[1], agl_b[2], agl_b[3]);
                }
                if (frame_com_mass > 0.01f && total_time > 1.0f) {
                        f32 com_depth = water.water_y - frame_com.e[1];
                        debug_ui_text(&ui, "CoM: (%.1f,%.1f,%.1f) drift: %.1f m (%.2f m/s)%s", frame_com.e[0], frame_com.e[1], frame_com.e[2], com_drift, com_drift / total_time, com_depth > 0 ? " [UNDERWATER]" : "");
                    }
            }
            } /* end physics debug stats throttle */
            debug_ui_sticky_end(&ui);
        }
        if (debug_viz_mode > 0) {
            const char *viz_names[] = { "off", "depth", "normals", "AO", "cascades" };
            debug_ui_text(&ui, "Debug viz: %s", viz_names[debug_viz_mode]);
        }
        if (inspector_mode > 0) {
            static const char *insp_names[] = {
                "off", "scene_color", "scene_depth", "ssao_raw", "ssao_blur",
                "taa_out", "fxaa_out", "dof_out", "bloom", "godrays", "sharpen_out"
            };
            debug_ui_text(&ui, "Inspector (F3): %s", insp_names[inspector_mode]);
        }
        {
            const char *tm_names[] = { "ACES", "AgX", "Khronos" };
            debug_ui_text(&ui, "Tonemap: %s | Exp: %.1f%s", tm_names[tonemap.mode],
                          tonemap.exposure, tonemap.auto_exposure ? " (auto)" : "");
            debug_ui_text(&ui, "Color%s: sat %.2f con %.2f tmp %.2f tnt %.2f  ShadowBias: %.4f",
                cg_enabled ? "" : " OFF", cg_saturation, cg_contrast, cg_temperature, cg_tint, shadow_bias);
            {
                const char *qp_names[] = { "low", "med", "high" };
                debug_ui_text(&ui, "AA: %s%s  FXAA: %s (%.4f)", taa_enabled ? "TAA " : "", fxaa_enabled ? "FXAA" : "", qp_names[fxaa_preset], fxaa_sys.threshold);
            }
            debug_ui_text(&ui, "Bloom: %.1f", postfx.bloom_strength);
            debug_ui_text(&ui, "SSAO: radius %.1f", ssao.radius);
            debug_ui_text(&ui, "God rays: %.2f", god_rays_intensity);
            debug_ui_text(&ui, "TAA: %s", taa_enabled ? "on" : "off");
            debug_ui_text(&ui, "Motion blur: %s", mb_enabled ? "on" : "off");
            debug_ui_text(&ui, "DOF:%s SSR:%s SSGI:%s",
                dof_enabled ? "on" : "off", ssr_enabled ? "on" : "off", ssgi_enabled ? "on" : "off");
            debug_ui_text(&ui, "Vol:%s CS:%s LF:%s SSS:%s Sharp:%s Lens:%s",
                vol_enabled ? "on" : "off", cs_enabled ? "on" : "off",
                lf_enabled ? "on" : "off", sss_enabled ? "on" : "off",
                sharpen_enabled ? "on" : "off", lensfx_enabled ? "on" : "off");
            if (lensfx_enabled) debug_ui_text(&ui, "  CA:%.3f Vig:%.2f", lens_ca, lens_vignette);
            {
                const char *pnames[] = { "full", "balanced", "performance", "minimal" };
            debug_ui_text(&ui, "Preset: %s (Home)", pnames[effect_preset]);
                }
            if (terrain_follow) debug_ui_text(&ui, "Terrain follow: ON (eye=ground+1.7m)");
            if (third_person) debug_ui_text(&ui, "Camera: third-person (dist=%.1f)", third_person_dist);
            { f32 cagl = camera.position.e[1] - cam_terrain_h;
              /* Throttle 4× terrain gradient lookups to every 10 frames (debug UI only). */
              static f32 cached_cslope = 0.0f, cached_chdx = 0.0f, cached_chdz = 0.0f;
              static u32 slope_frame = 0;
              if (engine.frame_count - slope_frame >= 10 || slope_frame == 0) {
                  slope_frame = (u32)engine.frame_count;
                  cached_chdx = terrain_get_height(&terrain, camera.position.e[0] + 0.5f, camera.position.e[2]) - terrain_get_height(&terrain, camera.position.e[0] - 0.5f, camera.position.e[2]);
                  cached_chdz = terrain_get_height(&terrain, camera.position.e[0], camera.position.e[2] + 0.5f) - terrain_get_height(&terrain, camera.position.e[0], camera.position.e[2] - 0.5f);
                  { f32 d2 = cached_chdx*cached_chdx + cached_chdz*cached_chdz; cached_cslope = d2 > 1e-12f ? d2 * fast_rsqrt(d2) : 0.0f; }
              }
              f32 ch = cam_terrain_h;
              const char *biome = ch < terrain_havg - terrain_hstd ? "valley" : ch < terrain_havg + terrain_hstd ? "plains" : ch < terrain_hmax - terrain_hstd ? "hills" : "peak";
              f32 grad_bearing = atan2f(cached_chdx, cached_chdz) * 57.2958f;
              if (grad_bearing < 0) grad_bearing += 360.0f;
              const char *gdir = (grad_bearing < 22.5f || grad_bearing >= 337.5f) ? "N" : grad_bearing < 67.5f ? "NE" : grad_bearing < 112.5f ? "E" : grad_bearing < 157.5f ? "SE" : grad_bearing < 202.5f ? "S" : grad_bearing < 247.5f ? "SW" : grad_bearing < 292.5f ? "W" : "NW";
              debug_ui_text(&ui, "Camera: yaw=%.1f° pitch=%.1f° fov=%.0f°  AGL=%.1f  slope=%.1f° ↓%s  [%s h=%.1f]", camera.yaw * 57.2958f, camera.pitch * 57.2958f, camera.fov * 57.2958f, cagl, atanf(cached_cslope) * 57.2958f, gdir, biome, ch);
               { static f32 prev_yaw=0,prev_pitch=0; f32 yr=(camera.yaw-prev_yaw)/(f32)engine.delta_time*57.2958f; f32 pr=(camera.pitch-prev_pitch)/(f32)engine.delta_time*57.2958f; debug_ui_text(&ui, "Angular v: yaw=%.0f°/s pitch=%.0f°/s", yr, pr); prev_yaw=camera.yaw; prev_pitch=camera.pitch; }
            }
             { debug_ui_text(&ui, "Forward: (%.2f,%.2f,%.2f)  Mouse: (%.0f,%.0f)  Traveled: %.0f m  Speed: %.1f m/s", cam_fwd.e[0], cam_fwd.e[1], cam_fwd.e[2], inp->mouse_x, inp->mouse_y, camera_distance_traveled, engine.delta_time > 0.0001f ? camera_frame_dist / (f32)engine.delta_time : 0.0f); }
             { static const char *tn[] = {"Rolling Hills", "Volcano", "Waves", "Ridged", "Craters"}; u32 ttris = (terrain.grid_size - 1) * (terrain.grid_size - 1) * 2; const char *tclass = terrain_hstd < 1.0f ? "flat" : terrain_hstd < 3.0f ? "hilly" : terrain_hstd < 6.0f ? "mountainous" : "extreme"; f32 mod_rate = total_time > 1.0f ? (f32)terrain.modify_count / (f32)total_time : 0.0f; f32 mod_eff = terrain.modify_count > 0 ? terrain.total_delta / (f32)terrain.modify_count : 0.0f; debug_ui_text(&ui, "Terrain: %s (%s) %ux%u (%u tris) mods:%u (%.1f/s) delta:%.0f (avg %.1f/mod) h:[%.1f,%.1f] avg=%.1f std=%.2f (%+.3f)  brush=%.0f", tn[terrain_preset], tclass, terrain.grid_size, terrain.grid_size, ttris, terrain.modify_count, mod_rate, terrain.total_delta, mod_eff, terrain_hmin, terrain_hmax, terrain_havg, terrain_hstd, terrain_hstd_delta, brush_radius); }
            if (terrain.modify_count > 0) { u32 mq=0; for(u32 qi=1;qi<4;qi++) if(terrain.edit_quadrant[qi]>terrain.edit_quadrant[mq]) mq=qi; debug_ui_text(&ui, "Edit heatmap: NW:%u NE:%u SW:%u SE:%u  hottest:%s", terrain.edit_quadrant[0],terrain.edit_quadrant[1],terrain.edit_quadrant[2],terrain.edit_quadrant[3], mq==0?"NW":mq==1?"NE":mq==2?"SW":"SE"); }
            if (underwater) debug_ui_text(&ui, "[UNDERWATER] depth: %.1f m", water.water_y - camera.position.e[1]);
            if (water.enabled) debug_ui_text(&ui, "Water: y=%.1f %s coverage: %.1f%%  vol: %.0f m³  depth: avg=%.2f max=%.2f  centroid: (%.1f,%.1f)  shoreline: %u edges", water.water_y, underwater ? "(below)" : "", terrain_water_pct, terrain_water_vol, terrain_water_depth_avg, terrain_water_depth_max, terrain_water_cx, terrain_water_cz, terrain_shoreline);
            if (recording_path) debug_ui_text(&ui, "[REC] Path: %u/%d frames", path_count, CAM_PATH_CAPACITY);
            if (playing_path) debug_ui_text(&ui, "[PLAY] Path: %u/%u", path_idx, path_count);
            if (particle_trail) debug_ui_text(&ui, "[TRAIL] Particles follow entity");
            if (anim_blend_ready) {
                if (blend_procedural)
                    /* R445: read-only observability for the default-on
                     * procedural blend + the sfx bus load. */
                    debug_ui_text(&ui, "AnimBlend: arm A<->B w=%.2f (default on)  sfx played=%u",
                                  anim_blend_weight, sfx_play_count);
                else
                    debug_ui_text(&ui, "AnimBlend: clip %u/%u (Ctrl crossfade)",
                                  anim_blend_clip_idx, scene.anim_clip_count);
            }
            if (anim_ik_ready)
                debug_ui_text(&ui, blend_procedural
                              ? "AnimIK: chain 1-2-3 (procedural arm, default on)"
                              : "AnimIK: chain 0-1-2 (BREAK_ANIM_IK=1)");
            if (netrep_enabled)
                debug_ui_text(&ui, "NetRep: sent=%u recv=%u stale=%u retry=%u reord=%u dup=%u hb=%u/%u echo=%u rtt=%.1f rt=%.1fms last=%u snaps%s",
                              netrep_sent, netrep_recv, netrep_stale, netrep_retries, netrep_reordered,
                              netrep_reord_dup, netrep_hb_sent, netrep_hb_recv, netrep_hb_echo,
                              netrep_hb_rtt_ms, netrep_hb_rt_ms,
                              netrep_last_count,
                              netrep_ghost_valid ? (netrep_apply ? " ghost:on" : " ghost:off") : "");
            if (netrep_enabled && netrep_ghost_valid && netrep_apply) {
                CTransform *gt = world_get_component(world, netrep_ghost, COMP_TRANSFORM);
                if (gt)
                    debug_ui_text(&ui, "  ghost pos=(%.1f, %.1f, %.1f)",
                                  gt->pos[0], gt->pos[1], gt->pos[2]);
            }
            if (netrep_enabled) {
                u32 pc = net_replicator_peer_count(&net_rep);
                if (net_rep.peer_evicted > 0u)
                    debug_ui_text(&ui, "  peers=%u evicted=%u ttl=%ums",
                                  pc, net_rep.peer_evicted, net_rep.peer_evict_ms);
                for (u32 pi = 0; pi < pc && pi < 4u; pi++) {
                    const NetRepPeerStats *ps = net_replicator_peer_at(&net_rep, pi);
                    if (!ps) continue;
                    debug_ui_text(&ui, "  peer %s:%u rtt=%.1f rt=%.1f hb=%u/%u",
                                  ps->addr.host, ps->addr.port,
                                  ps->last_rtt_ms, ps->roundtrip_ms,
                                  ps->hb_recv, ps->hb_rt_recv);
                }
            }
            debug_ui_text(&ui, "Particles: %.0f/s alive %u/%u%s",
                          particles.emit_rate,
                          particles.last_alive_count, PARTICLES_MAX,
                          particles.cull_ready ? " GPUcull" : "");
            if (tornado_mode) debug_ui_text(&ui, "[TORNADO] Tangential force active");
            if (gravity_well) debug_ui_text(&ui, "[GRAVITY WELL] Attracting to camera (F5 toggle)");
            if (slow_motion) debug_ui_text(&ui, "[SLOW-MO] Physics 0.25x");
            if (physics_mode == 3) debug_ui_text(&ui, "Gravity: (%.1f,%.1f,%.1f) (arrows/PgUp/PgDn)", custom_gravity.e[0], custom_gravity.e[1], custom_gravity.e[2]);
            if (brush_mode == 1) debug_ui_text(&ui, "[FLATTEN] Brush mode: smooth");
            if (brush_mode == 2) debug_ui_text(&ui, "[ERODE] Brush mode: thermal erosion");
            if (brush_mode == 3) debug_ui_text(&ui, "[NOISE] Brush mode: noise stamp");
            if (cam_height_lock) debug_ui_text(&ui, "[LOCK-Y] Camera height: %.1f", cam_locked_y);
            if (selected_entity_count > 0) {
                debug_ui_text(&ui, "Selected: %u/%u (Enter cycle)", selected_entity_idx, selected_entity_count);
                Entity se = world->entities[selected_entity_id];
                CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                CMeshRef *sm_comp = world_get_component(world, se, COMP_MESH_REF);
                CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                debug_ui_text(&ui, "  comps: %s%s%s", st ? "[Transform]" : "", sm_comp ? "[Mesh]" : "", sr ? "[Physics]" : "");
                if (st) {
                    debug_ui_text(&ui, "  pos=(%.1f, %.1f, %.1f)", st->pos[0], st->pos[1], st->pos[2]);
                    /* Throttle entity terrain lookups (5× terrain_get_height) to every 10 frames. */
                    static f32 eth = 0.0f, eslope = 0.0f;
                    static u32 eth_frame = 0;
                    if (engine.frame_count - eth_frame >= 10 || eth_frame == 0) {
                        eth_frame = (u32)engine.frame_count;
                        eth = terrain_get_height(&terrain, st->pos[0], st->pos[2]);
                        f32 sdx = terrain_get_height(&terrain, st->pos[0] + 0.5f, st->pos[2]) - terrain_get_height(&terrain, st->pos[0] - 0.5f, st->pos[2]);
                        f32 sdz = terrain_get_height(&terrain, st->pos[0], st->pos[2] + 0.5f) - terrain_get_height(&terrain, st->pos[0], st->pos[2] - 0.5f);
                        { f32 d2 = sdx * sdx + sdz * sdz; eslope = d2 > 1e-12f ? d2 * fast_rsqrt(d2) : 0.0f; }
                    }
                    debug_ui_text(&ui, "  ground=%.2f  agl=%.2f", eth, st->pos[1] - eth);
                    debug_ui_text(&ui, "  slope=%.2f (%.1f°)", eslope, atanf(eslope) * 57.2958f);
                    Vec3 delta = vec3_sub(vec3(st->pos[0],st->pos[1],st->pos[2]), prev_entity_pos);
                    f32 dx = vec3_len(delta);
                    if (dx > 0.01f) debug_ui_text(&ui, "  delta=(%.2f,%.2f,%.2f)", delta.e[0], delta.e[1], delta.e[2]);
                    prev_entity_pos = vec3(st->pos[0], st->pos[1], st->pos[2]);
                    Vec3 diff = vec3_sub(camera.position, vec3(st->pos[0], st->pos[1], st->pos[2]));
                    f32 dist = vec3_len(diff);
                    debug_ui_text(&ui, "  dist=%.1f", dist);
                }
                if (sr && physics_body_resolve(physics, sr->physics_id)) {
                    Vec3 v = physics_body_resolve(physics, sr->physics_id)->velocity;
                    f32 spd = vec3_len(v);
                    debug_ui_text(&ui, "  vel=(%.1f, %.1f, %.1f) speed=%.1f  KE=%.1fJ", v.e[0], v.e[1], v.e[2], spd, 0.5f * physics_body_resolve(physics, sr->physics_id)->mass * spd * spd);
                    if (spd > 0.1f) {
                        char arrow = '>';
                        f32 ax = fabsf(v.e[0]), az = fabsf(v.e[2]);
                        if (az > ax) arrow = v.e[2] > 0 ? 'v' : '^';
                        else arrow = v.e[0] > 0 ? '>' : '<';
                        if (fabsf(v.e[1]) > ax && fabsf(v.e[1]) > az) arrow = v.e[1] > 0 ? 'U' : 'D';
                        debug_ui_text(&ui, "  dir=[%c] hat=(%.2f,%.2f,%.2f)", arrow, v.e[0]/spd, v.e[1]/spd, v.e[2]/spd);
                        debug_ui_text(&ui, "  pred=(%.1f,%.1f,%.1f) in 1s", st->pos[0]+v.e[0], st->pos[1]+v.e[1], st->pos[2]+v.e[2]);
                    }
                    RigidBody *pb = physics_body_resolve(physics, sr->physics_id);
                    debug_ui_text(&ui, "  size=(%.1f,%.1f,%.1f) r=%.2f mass=%.1f rest=%.1f%s", pb->half_extent.e[0], pb->half_extent.e[1], pb->half_extent.e[2], vec3_len(pb->half_extent), pb->mass, pb->restitution, pb->is_static ? " [STATIC]" : "");
                }
            }
        }

        const ProfilerFrame *pf = profiler_last_frame();
        if (pf) {
            debug_ui_text(&ui, "--- Profiler ---");
            debug_ui_text(&ui, "Frame: %.2f ms", (f64)(pf->frame_end_us - pf->frame_start_us) / 1000.0);
            for (u32 ri = 0; ri < pf->region_count; ri++) {
                debug_ui_text(&ui, "  %s: %.2f ms", pf->regions[ri].name, (f64)pf->regions[ri].elapsed_us / 1000.0);
            }
            f64 gpu_shadow = rhi_gpu_timer_elapsed_ms(gpu_shadow_timer);
            f64 gpu_forward = rhi_gpu_timer_elapsed_ms(gpu_forward_timer);
            f64 gpu_scene = rhi_gpu_timer_elapsed_ms(gpu_scene_timer);
            f64 gpu_postfx = rhi_gpu_timer_elapsed_ms(gpu_postfx_timer);
            debug_ui_text(&ui, "--- GPU ---");
            debug_ui_text(&ui, "  shadow: %.2f ms", gpu_shadow);
            debug_ui_text(&ui, "  forward: %.2f ms", gpu_forward);
            debug_ui_text(&ui, "  scene: %.2f ms", gpu_scene);
            debug_ui_text(&ui, "  postfx: %.2f ms", gpu_postfx);
            debug_ui_text(&ui, "  total: %.2f ms", gpu_scene + gpu_postfx);
            if (occ_cull_enabled && occ_sys.enabled) {
                debug_ui_text(&ui, "--- Occlusion ---");
                debug_ui_text(&ui, "  vis=%u/%u frame_culled=%u",
                              occlusion_cull_visible_count(&occ_sys),
                              occ_sys.object_count, culled_count);
            }
            if (unified_cull_enabled && gpucull_sys.unified_ready) {
                const char *tag = "";
                if (unified_forward_enabled && unified_deferred_enabled) tag = "+fwd+def";
                else if (unified_forward_enabled) tag = "+forward";
                else if (unified_deferred_enabled) tag = "+deferred";
                if (unified_shadow_enabled) {
                    if (tag[0]) debug_ui_text(&ui, "UnifiedCull: on (1-pass%s +shadow-compact)", tag);
                    else debug_ui_text(&ui, "UnifiedCull: on (1-pass +shadow-compact)");
                } else {
                    debug_ui_text(&ui, "UnifiedCull: on (1-pass cull+compact%s)", tag);
                }
            }
            if (draw_bench_enabled && mega_buf.valid) {
                f32 ratio = draw_bench_mega > 0u ?
                    (f32)draw_bench_legacy_est / (f32)draw_bench_mega : 0.0f;
                f64 avg_u = draw_bench_gpu_uni_frames > 0u ?
                    draw_bench_gpu_uni_sum / (f64)draw_bench_gpu_uni_frames : 0.0;
                f64 avg_l = draw_bench_gpu_leg_frames > 0u ?
                    draw_bench_gpu_leg_sum / (f64)draw_bench_gpu_leg_frames : 0.0;
                debug_ui_text(&ui, "DrawBench: mega=%u legacy~%u ratio=%.1fx gpu_u=%.2fms(%u) gpu_l=%.2fms(%u)",
                              draw_bench_mega, draw_bench_legacy_est, ratio,
                              avg_u, draw_bench_gpu_uni_frames,
                              avg_l, draw_bench_gpu_leg_frames);
            }
            if (mega_lod_on(&mega_buf)) {
                const MegaLod *ul = mega_buf.lod;
                debug_ui_text(&ui, "LOD: nodes L0/L1/L2 %u/%u/%u  tris %u/%u/%u  fading %u  vis tris %u (LOD0 %u)  sel %.3fms",
                              ul->level_nodes[0], ul->level_nodes[1], ul->level_nodes[2],
                              ul->level_tris[0], ul->level_tris[1], ul->level_tris[2], ul->fading,
                              ul->vis_tris, ul->vis_tris_lod0, ul->select_ms);
            }
            if (g_ecs_lod.active) {
                debug_ui_text(&ui, "ECS LOD: inst L0/L1/L2 %u/%u/%u  fading %u  vis tris %u (LOD0 %u)  draws %u  sel %.3fms",
                              g_ecs_lod.level_inst[0], g_ecs_lod.level_inst[1], g_ecs_lod.level_inst[2],
                              g_ecs_lod.fading, g_ecs_lod.vis_tris, g_ecs_lod.vis_tris_lod0, g_ecs_lod.draws,
                              g_ecs_lod.select_ms);
            }
            if (g_skin_lod.active) {
                debug_ui_text(&ui, "Skin LOD: meshes L0/L1/L2 %u/%u/%u  fading %u  tris %u (LOD0 %u)  sel %.3fms",
                              g_skin_lod.level_meshes[0], g_skin_lod.level_meshes[1], g_skin_lod.level_meshes[2],
                              g_skin_lod.fading, g_skin_lod.vis_tris, g_skin_lod.vis_tris_lod0,
                              g_skin_lod.select_ms);
            }
            if (combined_aa.use_combined || combined_color.use_combined) {
                debug_ui_text(&ui, "--- CombinedPost ---");
                debug_ui_text(&ui, "  TAA+FXAA=%s Tonemap+CG=%s",
                              combined_aa.use_combined ? "on" : "off",
                              combined_color.use_combined ? "on" : "off");
            }
            if (mip_stream_idx >= 0) {
                debug_ui_text(&ui, "--- MipStream ---");
                debug_ui_text(&ui,
                    "  level=%u resident=%zuKB loads=%u uploads=%u evict=%u",
                    mipmap_stream_resident_level(&mip_stream, mip_stream_idx),
                    mipmap_stream_resident_bytes(&mip_stream) / 1024,
                    mipmap_stream_load_requests(&mip_stream),
                    mipmap_stream_uploads(&mip_stream),
                    mipmap_stream_evictions(&mip_stream));
            }
            if (audio_stream_id >= 0) {
                f32 atten = audio_stream_attenuation(&audio_stream_mgr,
                                                     audio_stream_id, camera.position);
                debug_ui_text(&ui, "--- AudioStream ---");
                debug_ui_text(&ui, "  3D tone gain=%.2f t=%.1fs",
                              atten,
                              audio_stream_cursor_seconds(&audio_stream_mgr, audio_stream_id));
            }
            {
                static f64 ft_hist[60];
                static i32 ft_idx;
                const ProfilerFrame *pf2 = profiler_last_frame();
                if (pf2) {
                    f64 ft = (f64)(pf2->frame_end_us - pf2->frame_start_us) / 1000.0;
                    ft_hist[ft_idx % 60] = ft;
                    ft_idx++;
                }
                if (ft_idx > 0) {
                    f64 max_ms = 33.33;
                    for (i32 hi = 0; hi < (ft_idx < 60 ? ft_idx : 60); hi++)
                        if (ft_hist[hi] > max_ms) max_ms = ft_hist[hi];
                    char line[64];
                    for (i32 row = 0; row < 4; row++) {
                        f64 thresh_lo = max_ms * (f64)(3 - row) / 4.0;
                        f64 thresh_hi = max_ms * (f64)(4 - row) / 4.0;
                        line[0] = '|';
                        i32 count = ft_idx < 60 ? ft_idx : 60;
                        for (i32 ci = 0; ci < count && ci < 42; ci++) {
                            i32 si = (ft_idx - count + ci) % 60;
                            f64 v = ft_hist[si];
                            if (v >= thresh_hi) line[ci + 1] = '#';
                            else if (v >= thresh_lo) line[ci + 1] = '=';
                            else line[ci + 1] = ' ';
                        }
                        line[count < 42 ? count + 1 : 43] = '|';
                        line[count < 42 ? count + 2 : 44] = '\0';
                        debug_ui_text(&ui, "%s", line);
                    }
                    debug_ui_text(&ui, "  0ms -------- %5.1fms -------- 33ms", max_ms);
                }
            }
        }

        if (show_help && ui.visible) {
            debug_ui_text(&ui, "=== CONTROLS (U to toggle) ===");
            debug_ui_text(&ui, "F1:Scale  F2:DebugViz  F3:Inspector  F:Wireframe  KP4:AA  V:VSync  T:Filter  G/Alt+Enter:Fullscreen  Alt+T:TitleBar");
            debug_ui_text(&ui, "L/J/I/K:Sun  O:TimeCycle  Z/X:ShadowBias  .:TimePreset  ;:TerrainPreset");
            debug_ui_text(&ui, "WASD:Move  Shift+A/W/S/D:Brush/Teleport/Amb/Mass  Scroll:FOV  9:Gravity  0:WaterColor");
            debug_ui_text(&ui, "Shift+9/0:CamSpeed  B:Save  N:Load  C:Background  Home:Presets  Pause:ResetAll  M:Bench");
            debug_ui_text(&ui, "KP0:Burst  Y/H:Terrain(3:BrushSize)  KP3:Layout  /:Fog  \\:FogFar  Q:TerrainFollow  NumLock:Water");
            debug_ui_text(&ui, "Enter/KPEnter:Select  ]:Duplicate  Del:Delete  Arrows:Move  PgUp/PgDn:MoveY  Space:Jump/Impulse");
            debug_ui_text(&ui, "Shift+Space:AllStop  Ins:GPUCull  End:Indirect  KP1:Tornado  KP2:Trail  E:Spawn  F5:GravWell");
            debug_ui_text(&ui, "[:3rdPerson  ,:CamPath  Backspace:Swap  1:Explosion  2:Magnet  3:Brush  4:Throw  5-8:Phys");
            debug_ui_text(&ui, "KP5-9:Temp/Tint/CG  KP.:LensCycle  Menu:SSGI  ScrollLock:DOF  CapsLock:AutoExp  Ctrl:AnimCrossfade");
            debug_ui_text(&ui, "Shift+B:ExportJSON  Shift+-/=:WaterY  +/-:Exposure  `:ImUI  Shift+`:FPS  KP*/÷/−/+:SSS/LF/Sharpen/CS");
        }

        {
            static const char hm[] = " .:oO@#";
            char line[12];
            u32 gs = terrain.grid_size;
            for (u32 mz = 0; mz < 8; mz++) {
                for (u32 mx = 0; mx < 8; mx++) {
                    u32 gx = (mx * (gs - 1)) / 7;
                    u32 gz = (mz * (gs - 1)) / 7;
                    f32 sample_height = terrain.heightmap ? terrain.heightmap[gz * gs + gx] : 0.0f;
                    /* R428: heightmap values can be negative (crater presets) —
                     * float->u32 of a negative is UB. Clamp in float first. */
                    f32 hv = fminf(fmaxf(sample_height / terrain.height_scale * 6.0f, 0.0f), 6.0f);
                    u32 lvl = (u32)hv;
                    line[mx] = hm[lvl];
                }
                line[8] = '\0';
                debug_ui_text(&ui, "%s", line);
            }
        }

        } /* end if(ui.visible) */

        /* Accumulate com_drift using the CoM computed before the gate. */
        if (physics->count > 1 && frame_com_mass > 0.01f) {
            com_drift += vec3_len(vec3_sub(frame_com, prev_com));
            prev_com = frame_com;
        }

        debug_ui_end(&ui);

        if (particle_trail && selected_entity_count > 0 && selected_entity_id > 0) {
            /* R372: must use live generation — Entity{id,0} always misses world_get_component. */
            Entity te = world->entities[selected_entity_id];
            CTransform *xt = world_get_component(world, te, COMP_TRANSFORM);
            if (xt) {
                particles.emit_pos[0] = xt->pos[0];
                particles.emit_pos[1] = xt->pos[1];
                particles.emit_pos[2] = xt->pos[2];
            }
        }

        profiler_push("render");

        /* Capture render transforms once before any geometry pass. The dense
         * node index is stable for the loaded scene; generation 1 is reset by
         * destroying/reinitializing this history when the scene changes. */
        profiler_push("transforms");
        scene_compute_world_transforms(&scene);
        motion_history_begin_frame(&node_motion_history);
        motion_history_begin_frame(&entity_motion_history);
        for (u32 ni = 0; ni < scene.node_count; ni++)
            motion_history_set_current(&node_motion_history, ni, 1u,
                                       &scene.nodes[ni].world_transform);
        profiler_pop();

        RHISampler active_sampler = nearest_filter && rhi_handle_valid(render.nearest_sampler) ? render.nearest_sampler : render.sampler;

        /* R86-4: Cache sun_color/ambient_col — only recompute when sun_elevation
         * or ambient_mult changes. Previously recomputed every frame. */
        static f32 cached_sun_t = -1.0f;
        static f32 cached_amb_mult = -1.0f;
        static Vec3 cached_sun_color = {0};
        static Vec3 cached_ambient_col = {0};

        f32 sun_t = fmaxf(0.0f, fminf(sun_elevation / 1.0f, 1.0f));
        if (sun_elevation != cached_sun_el || sun_azimuth != cached_sun_az) {
            cached_sun_el = sun_elevation;
            cached_sun_az = sun_azimuth;
            cached_sun_dir = vec3_normalize(vec3(
                cosf(sun_elevation) * sinf(sun_azimuth),
                -sinf(sun_elevation),
                cosf(sun_elevation) * cosf(sun_azimuth)
            ));
        }
        if (sun_t != cached_sun_t || ambient_mult != cached_amb_mult) {
            cached_sun_t = sun_t;
            cached_amb_mult = ambient_mult;
            cached_sun_color = vec3(
                0.8f + 0.2f * sun_t,
                0.4f + 0.55f * sun_t,
                0.2f + 0.7f * sun_t
            );
            f32 amb_t = fmaxf(0.15f, sun_t * 0.35f);
            cached_ambient_col = vec3(amb_t * 0.9f * ambient_mult, amb_t * 0.9f * ambient_mult, amb_t * ambient_mult);
        }
        Vec3 sun_dir_vec = cached_sun_dir;
        Vec3 sun_color = cached_sun_color;
        Vec3 ambient_col = cached_ambient_col;

        /* R559: a rebake is sliced into 42 one-dispatch frames (sky 6,
         * irradiance 6, prefilter 30). This adds a bounded background cost
         * only while active and avoids exhausting Vulkan's FIFO swapchain.
         * The previous convolution maps remain bound until the replacement
         * pair is complete, so PBR never samples a partially baked map. */
        if (!ibl_static && render.ibl.ready) {
            static u32 ibl_recapture_accum = 0u;
            if (render.ibl.rebake_active) {
                ibl_rebake_step(&render.ibl, render.device);
                /* This frame was consumed by the standalone compute dispatch. */
                continue;
            }
            ibl_recapture_accum++;
            if (ibl_recapture_accum >= ibl_recapture_interval) {
                ibl_recapture_accum = 0u;
                f32 sky_sun_dir[3] = {
                    -sun_dir_vec.e[0], -sun_dir_vec.e[1], -sun_dir_vec.e[2]
                };
                if (ibl_rebake_begin(&render.ibl, render.device,
                                     sky_sun_dir, &sun_color.e[0])) {
                    ibl_rebake_step(&render.ibl, render.device);
                    /* As above, do not also record a scene frame this iteration. */
                    continue;
                }
            }
        }

        PlatformWsiSurface wsi_snapshot;
        if (platform_wsi_surface_query(engine.platform, &wsi_snapshot) &&
            !platform_wsi_frame_allowed(&wsi_snapshot)) {
            platform_poll(engine.platform);
            continue; /* SUSPENDED/LOST/DESTROYING：跳过本帧渲染 */
        }
        /* R671: frame_begin waits for the frame slot's fence, so on a
         * GPU-bound frame this zone is the GPU time the CPU waited for. */
        profiler_push("frame_begin");
        RHICmdBuffer *cmd = rhi_frame_begin(render.device);
        profiler_pop();
        if (!cmd) {
            /* R578: device lost (or fatal frame error) — exit gracefully
             * instead of spinning NULL frames on a dead device. */
            LOG_ERROR("frame_begin returned NULL (device lost?) — exiting demo loop");
            break;
        }
        draw_calls = 0;
        culled_count = 0;
        tri_count = 0; /* R445: matches the old loop-local redeclaration cadence */

        /* Runtime LOD: pick every mega node's camera + shadow level once,
         * before any pass, and publish the per-cmd masks for unified_cull. */
        if (mega_lod_on(&mega_buf)) {
            /* Output height, not the (TSR-scaled) render height: the error
             * budget is in displayed pixels. */
            mega_lod_select(&mega_buf, camera.position, camera.fov, (f32)h, &frame_frustum);
            mega_lod_upload_fade_commands(&mega_buf, cmd);
            if (gpucull_sys.unified_ready) {
                gpucull_upload_selection(&gpucull_sys, GPUCULL_SELECT_CAMERA,
                                         mega_buf.lod->selected, mega_buf.draw_cmd_count);
                gpucull_upload_selection(&gpucull_sys, GPUCULL_SELECT_SHADOW,
                                         mega_buf.lod->shadow_selected, mega_buf.draw_cmd_count);
            }
            if (mega_lod_trace_node >= 0 && (u32)mega_lod_trace_node < mega_buf.lod->node_count) {
                u32 tb = (u32)mega_lod_trace_node;
                const NodeSphere *tns = &mega_buf.node_spheres[mega_buf.lod->node_scene[tb]];
                f32 tdx = tns->cx - camera.position.e[0], tdy = tns->cy - camera.position.e[1],
                    tdz = tns->cz - camera.position.e[2];
                LOG_INFO("LOD_TRACE frame=%u node=%u dist=%.2f level=%u shadow=%u transitions=%u sel_ms=%.4f vis_tris=%u/%u",
                         (unsigned)engine.frame_count, tb, sqrtf(tdx*tdx + tdy*tdy + tdz*tdz),
                         mega_buf.lod->node_level[tb], mega_buf.lod->node_shadow_level[tb],
                         mega_buf.lod->transitions, mega_buf.lod->select_ms,
                         mega_buf.lod->vis_tris, mega_buf.lod->vis_tris_lod0);
            }
        }

        profiler_push("particles+csm");
        particles_compute(&particles, cmd, (f32)engine.delta_time);

        /* CSM: compute cascade VP matrices and render depth passes */
        /* R358: skip when atlas FBO missing — GL bind used to glClear the wrong target. */
        if (rhi_handle_valid(render.depth_pipeline) && rhi_handle_valid(render.shadow_map.fbo)) {
            rhi_gpu_timer_begin(gpu_shadow_timer);
            Vec3 light_dir = sun_dir_vec;

            /* R438: cascade light view construction (incl. R247 zenith
             * fallback basis) extracted to renderer/csm.h so tests reuse the
             * exact production code path. */

            /* Bind the 2048x2048 shadow atlas once (clears the whole texture),
             * then render each of the 4 cascades into its own 1024x1024 quadrant
             * via a non-flipped quadrant viewport. This replaces the previous
             * 4 separate shadow maps / passes and lets every shader sample all
             * cascades from a single bound texture. */
            u32 atlas_half = render.shadow_map.width / 2u;
            rhi_cmd_bind_shadow_map(cmd, &render.shadow_map);

            /* R73-1: Pre-pack legacy GPU cull objects — object data is cascade-independent.
             * R82-1: Skip when unified cull is active — object data already uploaded
             * via gpucull_upload_objects_unified at init, legacy pack output never consumed. */
            bool legacy_gpucull_packed = false;
            if (mega_buf.valid && gpu_indirect_enabled && !mega_lod_on(&mega_buf) &&
                gpucull_enabled && gpucull_sys.ready && !unified_cull_enabled) {
                u32 vc_pre = mega_buf.draw_cmd_count;
                if (vc_pre <= GPUCULL_MAX_OBJECTS) {
                    u32 obj_idx = 0;
                    for (u32 ni = 0; ni < scene.node_count && ni < 16384 && obj_idx < vc_pre; ni++) {
                        if (mega_buf.node_spheres[ni].r < 0.0f) continue;
                        g_cull_positions[obj_idx*3+0] = mega_buf.node_spheres[ni].cx;
                        g_cull_positions[obj_idx*3+1] = mega_buf.node_spheres[ni].cy;
                        g_cull_positions[obj_idx*3+2] = mega_buf.node_spheres[ni].cz;
                        g_cull_radii[obj_idx] = mega_buf.node_spheres[ni].r;
                        obj_idx++;
                    }
                    gpucull_update_objects(&gpucull_sys, g_cull_positions, g_cull_radii, vc_pre);
                    legacy_gpucull_packed = true;
                }
            }

            for (int c = 0; c < 4; c++) {
                f32 zn = render.cascade_splits[c];
                f32 zf = render.cascade_splits[c + 1];
                f32 mid = (zn + zf) * 0.5f;

                Vec3 center = vec3_add(camera.position, vec3_scale(cam_fwd, mid));

                f32 extent = zf - zn;
                /* R438: canonical column-major light view from the shared
                 * csm.h helper (same construction as before, layout fixed). */
                Mat4 lview = shadow_cascade_lview(center, light_dir, extent);
                /* R434: texel snapping — quantize the cascade center to the
                 * per-cascade shadow quadrant texel grid (atlas_half x atlas_half)
                 * so camera motion no longer causes sub-texel shadow shimmer. */
                shadow_snap_lview_to_texel(&lview, extent, atlas_half);
                Mat4 lproj = mat4_ortho(-extent, extent, -extent, extent, 0.1f, extent * 2.0f);
                render.cascade_vp[c] = mat4_mul_ortho_diag(lproj, lview);

                /* Quadrant layout: cascade c -> (c&1, c>>1). Must match the
                 * atlas remap in the shadow-sampling shaders. */
                u32 qx = (u32)(c & 1) * atlas_half;
                u32 qy = (u32)(c >> 1) * atlas_half;
                rhi_cmd_set_shadow_viewport(cmd, qx, qy, atlas_half, atlas_half);
                rhi_cmd_bind_pipeline(cmd, render.depth_pipeline);

                if (render.depth_loc_model >= 0) rhi_cmd_set_uniform_mat4(cmd, render.depth_loc_model, &frame_identity.e[0][0]);
                if (render.depth_loc_lvp >= 0) rhi_cmd_set_uniform_mat4(cmd, render.depth_loc_lvp, &render.cascade_vp[c].e[0][0]);

                if (!model_view && rhi_handle_valid(terrain.vbo)) {
                    rhi_cmd_bind_vertex_buffer(cmd, terrain.vbo, 0);
                    rhi_cmd_bind_index_buffer(cmd, terrain.ibo, 0, true);
                    rhi_cmd_draw_indexed(cmd, terrain.index_count, 1);
                    draw_calls++; tri_count += terrain.index_count / 3;
                }

                if (mega_buf.valid && gpu_indirect_enabled) {
                    /* Indirect draw: batch all scene meshes in one GPU call.
                     * Mega-buffer has pre-baked world transforms so u_model=identity. */
                    rhi_cmd_bind_vertex_buffer(cmd, mega_buf.vbo, 0);
                    rhi_cmd_bind_index_buffer(cmd, mega_buf.ibo, 0, true);

                    /* R170: Shadow uses GPU compact only — never camera Hi-Z or
                     * shared vis_flags staging (wrong VP / cross-view pollution). */
                    u32 vis_count = mega_buf.draw_cmd_count;
                    /* R691: CSM cascades take the R688 direct path too. Each
                     * GPU cull ran fill + dispatch + barrier inside the shadow
                     * pass; on VK every one of those ends and re-opens the
                     * render pass (VK CSM was ~2x D3D12). */
                    if (mega_use_direct_shadow(&mega_buf)) {
                        draw_calls += mega_draw_direct_culled(&mega_buf, cmd,
                                                              &render.cascade_vp[c]);
                    } else if (mega_use_unified_shadow(&mega_buf) &&
                        mega_unified_cull_draw(&gpucull_sys, render.device, cmd,
                                                  &render.cascade_vp[c].e[0][0], vis_count, NULL,
                                                  render.depth_pipeline, GPUCULL_SELECT_SHADOW)) {
                        draw_calls++;
                        draw_bench_add(1u, draw_bench_enabled ? mega_count_visible_draws(&mega_buf, NULL) : 0u);
                        draw_bench_mark_unified();
                    } else {
                    if (legacy_gpucull_packed) {
                        /* Legacy: flags + compact (two compute passes). Object data pre-packed. */
                        gpucull_dispatch_flags(&gpucull_sys, cmd, &render.cascade_vp[c].e[0][0],
                                               indirect_draw_visibility_slot(&indirect_sys, render.device));
                    } else {
                        /* CPU frustum culling per cascade */
                        Frustum shadow_frustum = frustum_from_vp(&render.cascade_vp[c]);
                        u32 obj_idx = 0;
                        if (mega_lod_on(&mega_buf)) {
                            /* Runtime LOD: flags are per cmd (node x level). */
                            for (u32 ci = 0; ci < vis_count; ci++) {
                                const NodeSphere *ns = &mega_buf.node_spheres[mega_buf.cmd_node_index[ci]];
                                Vec3 ctr = {{ ns->cx, ns->cy, ns->cz }};
                                g_vis_flags[ci] = (mega_buf.lod->shadow_selected[ci] && ns->r >= 0.0f &&
                                                   frustum_test_sphere(&shadow_frustum, ctr, ns->r)) ? 1u : 0u;
                            }
                            obj_idx = vis_count;
                        }
                        for (u32 ni = 0; ni < scene.node_count && ni < 16384 && obj_idx < vis_count; ni++) {
                            if (mega_buf.node_spheres[ni].r < 0.0f) continue;
                            Vec3 ctr = {{ mega_buf.node_spheres[ni].cx,
                                          mega_buf.node_spheres[ni].cy,
                                          mega_buf.node_spheres[ni].cz }};
                            g_vis_flags[obj_idx] = frustum_test_sphere(&shadow_frustum, ctr, mega_buf.node_spheres[ni].r) ? 1u : 0u;
                            obj_idx++;
                        }
                        /* R433: node_count > 16384 (or invalid spheres) leaves
                         * obj_idx < vis_count; zero the tail so it doesn't keep
                         * stale flags from the previous cascade. */
                        for (u32 ti = obj_idx; ti < vis_count; ti++) g_vis_flags[ti] = 0u;
                        indirect_draw_upload_visibility_cmd(&indirect_sys, render.device, cmd, g_vis_flags, vis_count);
                    }
                    indirect_draw_compact(&indirect_sys, render.device, cmd);
                    /* R233-B: compact compute clobbers GL graphics program. */
                    rhi_cmd_bind_pipeline(cmd, render.depth_pipeline);
                    indirect_draw_execute(&indirect_sys, render.device);
                    draw_calls++;
                    draw_bench_add(1u, draw_bench_enabled ? mega_count_visible_draws(&mega_buf, NULL) : 0u);
                    draw_bench_mark_legacy();
                    }
                    tri_count += mega_lod_on(&mega_buf) ? mega_buf.lod->shadow_tris
                                                        : mega_buf.total_index_count / 3;
                } else {
                for (u32 ni = 0; ni < scene.node_count; ni++) {
                    SceneNode *node = &scene.nodes[ni];
                    if (!node->has_mesh) continue;
                    if (node->mesh_index >= scene.mesh_count) continue;
                    Mesh *m = &scene.meshes[node->mesh_index];
                    if (render.depth_loc_model >= 0) rhi_cmd_set_uniform_mat4(cmd, render.depth_loc_model, &node->world_transform.e[0][0]);
                    rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                    rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                    rhi_cmd_draw_indexed(cmd, m->index_count, 1);
                    draw_calls++; tri_count += m->index_count / 3;
                }
                }
            }

            rhi_cmd_unbind_shadow_map(cmd, w, h);
            rhi_gpu_timer_end(gpu_shadow_timer);
        }

        /* ---- Point-light cubemap shadow depth pass ----
         * Renders 6 depth faces per active shadow-casting point light.
         * Runs in both forward and deferred paths (deferred uses cubemaps
         * for lighting-pass shadow sampling). */
        {
            /* Build contiguous position/radius arrays from LightSystem. */
            u32 pl_count = lights.point_count;
            if (pl_count > 0u && pt_shadows.ready) {
                static Vec3 pl_pos[LIGHT_MAX_POINT];
                static f32  pl_rad[LIGHT_MAX_POINT];
                for (u32 pi = 0; pi < pl_count; pi++) {
                    pl_pos[pi].e[0] = lights.point_lights[pi].pos[0];
                    pl_pos[pi].e[1] = lights.point_lights[pi].pos[1];
                    pl_pos[pi].e[2] = lights.point_lights[pi].pos[2];
                    pl_rad[pi]      = lights.point_lights[pi].radius;
                }
                point_shadow_update(&pt_shadows, pl_pos, pl_rad, pl_count, camera.position);

                /* Render depth cubemap for each active shadow-casting light. */
                for (u32 pli = 0; pli < pt_shadows.active_count; pli++) {
                    for (u32 pface = 0; pface < POINT_SHADOW_FACES; pface++) {
                        point_shadow_render_begin(&pt_shadows, cmd, pli, pface);

                        /* Render scene geometry into depth cubemap face. */
                        if (!model_view && rhi_handle_valid(terrain.vbo)) {
                            /* R81-4: u_model=identity already set by point_shadow_render_begin. */
                            rhi_cmd_bind_vertex_buffer(cmd, terrain.vbo, 0);
                            rhi_cmd_bind_index_buffer(cmd, terrain.ibo, 0, true);
                            rhi_cmd_draw_indexed(cmd, terrain.index_count, 1);
                        }

                        if (mega_buf.valid && gpu_indirect_enabled) {
                            /* Indirect draw: mega-buffer has world-space verts, u_model=identity */
                            rhi_cmd_bind_vertex_buffer(cmd, mega_buf.vbo, 0);
                            rhi_cmd_bind_index_buffer(cmd, mega_buf.ibo, 0, true);

                            /* R170: Point-shadow faces — GPU compact, no camera Hi-Z. */
                            u32 vis_count = mega_buf.draw_cmd_count;
                            u32 face_idx = pli * POINT_SHADOW_FACES + pface;
                            if (mega_use_direct_shadow(&mega_buf)) {
                                u32 nd = mega_draw_direct_culled(&mega_buf, cmd,
                                                                 &pt_shadows.light_vp[face_idx]);
                                draw_calls += nd;
                            } else if (mega_use_unified_shadow(&mega_buf) &&
                                mega_unified_cull_draw(&gpucull_sys, render.device, cmd,
                                                          &pt_shadows.light_vp[face_idx].e[0][0],
                                                          vis_count, NULL,
                                                          pt_shadows.depth_pipeline,
                                                          GPUCULL_SELECT_SHADOW)) {
                                draw_calls++;
                                draw_bench_add(1u, draw_bench_enabled ? mega_count_visible_draws(&mega_buf, NULL) : 0u);
                                draw_bench_mark_unified();
                            } else {
                                Frustum pface_frustum = frustum_from_vp(&pt_shadows.light_vp[face_idx]);
                                u32 obj_idx = 0;
                                if (mega_lod_on(&mega_buf)) {
                                    /* Runtime LOD: flags are per cmd (node x level). */
                                    for (u32 ci = 0; ci < vis_count; ci++) {
                                        const NodeSphere *ns = &mega_buf.node_spheres[mega_buf.cmd_node_index[ci]];
                                        Vec3 ctr = {{ ns->cx, ns->cy, ns->cz }};
                                        g_vis_flags[ci] = (mega_buf.lod->shadow_selected[ci] && ns->r >= 0.0f &&
                                                           frustum_test_sphere(&pface_frustum, ctr, ns->r)) ? 1u : 0u;
                                    }
                                    obj_idx = vis_count;
                                }
                                for (u32 ni = 0; ni < scene.node_count && ni < 16384 && obj_idx < vis_count; ni++) {
                                    if (mega_buf.node_spheres[ni].r < 0.0f) continue;
                                    Vec3 ctr = {{ mega_buf.node_spheres[ni].cx,
                                                  mega_buf.node_spheres[ni].cy,
                                                  mega_buf.node_spheres[ni].cz }};
                                    g_vis_flags[obj_idx] = frustum_test_sphere(&pface_frustum, ctr, mega_buf.node_spheres[ni].r) ? 1u : 0u;
                                    obj_idx++;
                                }
                                indirect_draw_upload_visibility_cmd(&indirect_sys, render.device, cmd, g_vis_flags, vis_count);
                                indirect_draw_compact(&indirect_sys, render.device, cmd);
                                /* R233-B: restore point-shadow depth program after compact. */
                                rhi_cmd_bind_pipeline(cmd, pt_shadows.depth_pipeline);
                                indirect_draw_execute(&indirect_sys, render.device);
                                draw_calls++;
                                draw_bench_add(1u, draw_bench_enabled ? mega_count_visible_draws(&mega_buf, g_vis_flags) : 0u);
                                draw_bench_mark_legacy();
                            }
                        } else {
                        for (u32 sni = 0; sni < scene.node_count; sni++) {
                            SceneNode *snode = &scene.nodes[sni];
                            if (!snode->has_mesh) continue;
                            if (snode->mesh_index >= scene.mesh_count) continue;
                            Mesh *sm = &scene.meshes[snode->mesh_index];
                            if (pt_shadows.loc_model >= 0)
                                rhi_cmd_set_uniform_mat4(cmd, pt_shadows.loc_model,
                                                         &snode->world_transform.e[0][0]);
                            rhi_cmd_bind_vertex_buffer(cmd, sm->vertex_buf, 0);
                            if (sm->index_count > 0 && rhi_handle_valid(sm->index_buf)) {
                                rhi_cmd_bind_index_buffer(cmd, sm->index_buf, 0, true);
                                rhi_cmd_draw_indexed(cmd, sm->index_count, 1);
                            } else {
                                rhi_cmd_draw(cmd, 3, 1);
                            }
                        }
                        }

                    }
                }
                /* R78-3: Unbind cubemap FBO once after all faces — previously called
                 * point_shadow_render_end after each face, causing redundant
                 * glBindFramebuffer(0) → glBindFramebuffer(fbo) + viewport toggling
                 * per face (~96 redundant GL calls/frame with 4 lights × 6 faces). */
                point_shadow_render_end(&pt_shadows, cmd, w, h);
            }
        }

        profiler_pop();
        profiler_push("scene");
        rhi_gpu_timer_begin(gpu_scene_timer);
        rhi_gpu_timer_begin(gpu_forward_timer);

        /* R82-4: Occlusion node map built at init (scene data is static). */

        /* Cache point shadow gather once per frame (consumed by bind_material, deferred, terrain) */
        g_psc.count = point_shadow_gather(&pt_shadows, g_psc.tex, g_psc.far_planes);

        /* R273 (CORRECTNESS): populate the light system every frame for BOTH
         * render paths. This block used to live inside the forward-only guard
         * below, so after toggling to DEFERRED (F-key path switch) the forward
         * scene pass — and with it light_system_clear/add_dir/add_point — never
         * ran again: deferred_lighting_pass then culled/uploaded a STALE snapshot
         * (32 orbit point lights frozen at their last forward-frame positions +
         * a frozen sun direction), so deferred lighting no longer matched the
         * scene. Hoisted here so it runs regardless of path. Placed AFTER the
         * pt_shadows gather above so that gather still observes the PREVIOUS
         * frame's lights (R75-1 semantics preserved); nothing between here and
         * the forward/deferred passes reads `lights`, so forward output is
         * unchanged.
         * R644: gated on the light system having a consumer, not on the
         * clustered forward pipeline alone. D3D12 has no clustered pipeline
         * (no pbr_clustered sidecar), so the deferred path lit the scene with
         * an EMPTY light system: no sun, no point lights -- a black frame. */
        if (rhi_handle_valid(render.clustered_pipeline) || render.deferred.initialized) {
            light_system_clear(&lights);
            light_system_add_dir(&lights, sun_dir_vec.e[0], sun_dir_vec.e[1], sun_dir_vec.e[2], sun_color.e[0], sun_color.e[1], sun_color.e[2]);
            /* R59-fix: Incremental orbit rotation — 0 trig calls per frame.
             * Uses Taylor-approx cos/sin for small dθ = 0.5*dt ≈ 0.008 rad.
             * Renormalize every 256 frames to prevent cumulative drift.
             * Reset on total_time rollback (scene reset). */
            {
                static f32 orb_cos = 1.0f, orb_sin = 0.0f;
                static u32 orb_frames = 0;
                static f64 orb_prev_time = 0.0;
                if (total_time < orb_prev_time) { orb_cos = 1.0f; orb_sin = 0.0f; orb_frames = 0; }
                orb_prev_time = total_time;
                f32 orb_dth = 0.5f * (f32)engine.delta_time;
                if (orb_dth > 0.1f) {
                    /* dt spike — fall back to exact trig */
                    f32 phase = (f32)total_time * 0.5f;
                    orb_cos = cosf(phase); orb_sin = sinf(phase); orb_frames = 0;
                } else {
                f32 d2 = orb_dth * orb_dth;
                f32 od_c = 1.0f - d2 * 0.5f;  /* cos(x) ≈ 1 - x²/2 */
                f32 od_s = orb_dth * (1.0f - d2 / 6.0f); /* sin(x) ≈ x - x³/6 */
                f32 nc = orb_cos * od_c - orb_sin * od_s;
                f32 ns = orb_sin * od_c + orb_cos * od_s;
                orb_cos = nc; orb_sin = ns;
                orb_frames++;
                if ((orb_frames & 255) == 0) { /* periodic reset to exact trig — eliminates angle drift */
                    f32 phase = (f32)total_time * 0.5f;
                    orb_cos = cosf(phase); orb_sin = sinf(phase);
                }
                } /* end else (normal dt) */
                f32 cp = orb_cos, sp = orb_sin;
                for (u32 i = 0; i < 32; i++) {
                    f32 x = orbit_cos[i] * cp - orbit_sin[i] * sp;
                    f32 z = orbit_cos[i] * sp + orbit_sin[i] * cp;
                    light_system_add_point(&lights, x, 2.0f, z, 6.0f, orbit_r[i], orbit_g[i], orbit_b[i]);
                }
            }
            /* R75-1: forward path skips clustered cull/upload/bind (the clustered
             * terrain draw was depth-culled away in R74-2, so no forward draw
             * consumes the light grid). Deferred DOES cull/upload below.
             * R589: ...unless BREAK_FORWARD_CLUSTERED puts the light grid back
             * on the forward menu — then the prep runs right after this block. */
        }

        /* R589: clustered forward light prep (mirrors the deferred block at the
         * lighting pass): shadow indices + cascade VPs + camera depth range,
         * then GPU cluster cull (fallback CPU cull + upload). Legal mid-frame
         * on VK only since R588 (vk_wait_frames no longer waits on the
         * recording frame's own fence for the CPU-path grid staging upload). */
        if (fwd_clustered) {
            light_system_set_point_shadow_indices(&lights, &pt_shadows);
            light_system_set_cascade_vp(&lights, render.cascade_vp);
            light_system_set_depth_range(&lights, camera.near_plane, camera.far_plane);
            if (lights.gpu_cull) {
                light_system_upload_lights(&lights);
                light_system_cull_gpu(&lights, cmd, &curr_view_proj.e[0][0], rw, rh);
            } else {
                light_system_cull(&lights, &view, &proj, rw, rh);
                light_system_upload(&lights);
            }
        }

        if (rhi_handle_valid(render.skinned_pipeline)) {
            if (anim_blend_ready && blend_clip_count > 0u) {
                /* R445: procedural arm — slow sinusoidal crossfade. Layer 0
                 * (clip A) stays at weight 1 as the base; layer 1 (clip B)
                 * sweeps 0..1. OVERRIDE layers lerp from the previous
                 * layer's output, so this ordering blends A->B without the
                 * bind-pose bleed a w/(1-w) pair would cause (lerping toward
                 * the zero-translation bind pose would compress the chain). */
                if (blend_procedural) {
                    anim_blend_weight = 0.5f + 0.5f * sinf((f32)total_time * 0.3f);
                    anim_layer_set_weight(&anim_blend, 0, 1.0f);
                    anim_layer_set_weight(&anim_blend, 1, anim_blend_weight);
                }
                anim_blend_evaluate(&anim_blend, (f32)engine.delta_time,
                                    blend_clips, blend_clip_count);
                if (anim_ik_ready && render.skeleton.joint_count >= 3u) {
                    static Mat4 ik_world[SKELETON_MAX_JOINTS];
                    skeleton_compute_world_transforms(&render.skeleton,
                        anim_blend.local_positions, anim_blend.local_rotations,
                        anim_blend.local_scales, ik_world);
                    /* R58-fix: Incremental rotation cache — 0 trig calls per frame.
                     * dθ = 0.7*dt ≈ 0.011 rad; Taylor approx sufficient.
                     * Renormalize every 256 frames to prevent cumulative drift.
                     * Reset on total_time rollback (scene reset). */
                    static f32 ik_cos = 1.0f, ik_sin = 0.0f;
                    static u32 ik_frames = 0;
                    static f64 ik_prev_time = 0.0;
                    if (total_time < ik_prev_time) { ik_cos = 1.0f; ik_sin = 0.0f; ik_frames = 0; }
                    ik_prev_time = total_time;
                    f32 ik_dth = 0.7f * (f32)engine.delta_time;
                    if (ik_dth > 0.1f) {
                        /* dt spike — fall back to exact trig */
                        f32 phase = (f32)total_time * 0.7f;
                        ik_cos = cosf(phase); ik_sin = sinf(phase); ik_frames = 0;
                    } else {
                    f32 id2 = ik_dth * ik_dth;
                    f32 ik_cd = 1.0f - id2 * 0.5f;         /* cos(x) ≈ 1 - x²/2 */
                    f32 ik_sd = ik_dth * (1.0f - id2 / 6.0f); /* sin(x) ≈ x - x³/6 */
                    f32 nc = ik_cos * ik_cd - ik_sin * ik_sd;
                    f32 ns = ik_sin * ik_cd + ik_cos * ik_sd;
                    ik_cos = nc; ik_sin = ns;
                    ik_frames++;
                    if ((ik_frames & 255) == 0) { /* periodic reset to exact trig — eliminates angle drift */
                        f32 phase = (f32)total_time * 0.7f;
                        ik_cos = cosf(phase); ik_sin = sinf(phase);
                    }
                    } /* end else (normal dt) */
                    Vec3 ik_target, ik_pole;
                    if (blend_procedural) {
                        /* R445: slow ellipse in front of the arm (base
                         * (3.5,1.4,-3), chain 1-2-3 rooted at y=2.4 with a
                         * 2m reach — the target stays well inside it), so
                         * the tip visibly tracks a moving point. */
                        ik_target = (Vec3){{
                            3.5f + ik_sin * 0.7f,
                            3.0f + ik_cos * 0.2f,
                            -2.3f + ik_cos * 0.7f
                        }};
                        ik_pole = (Vec3){{3.5f, 2.2f, 0.0f}};
                        anim_ik_set_target(&anim_ik, 0, 1u, 2u, 3u, ik_target, ik_pole);
                    } else {
                        ik_target = (Vec3){{
                            camera.position.e[0] + ik_sin * 2.0f,
                            camera.position.e[1] + 1.2f,
                            camera.position.e[2] + ik_cos * 2.0f - 2.5f
                        }};
                        ik_pole = (Vec3){{
                            camera.position.e[0],
                            camera.position.e[1] + 2.0f,
                            camera.position.e[2]
                        }};
                        anim_ik_set_target(&anim_ik, 0, 0u, 1u, 2u, ik_target, ik_pole);
                    }
                    anim_ik_solve(&anim_ik, anim_blend.local_positions,
                                   anim_blend.local_rotations, ik_world,
                                   anim_blend.bone_count);
                }
                skeleton_apply_local_trs(&render.skeleton,
                    anim_blend.local_positions, anim_blend.local_rotations,
                    anim_blend.local_scales);
            } else {
                render.anim_clip.time += (f32)engine.delta_time;
                if (render.anim_clip.time >= render.anim_clip.duration) {
                    render.anim_clip.time -= render.anim_clip.duration;
                }
                skeleton_evaluate(&render.skeleton, &render.anim_clip, (f32)engine.delta_time);
            }
            /* R76-4: Skip skeleton upload, pipeline bind, and uniform sets when
             * no skinned rendering will occur (no skinned meshes and no fallback VBO). */
            if (scene.skinned_mesh_count > 0 || rhi_handle_valid(render.skinned_vbo)) {
            skeleton_upload(&render.skeleton);
            }
            if (g_skin_lod.active)
                skin_lod_select(&g_skin_lod, &scene, render.skeleton.current_pose,
                                render.skeleton.joint_count, camera.position, camera.fov, (f32)h);
        }

        /* ---- Forward path guard: skip entire forward scene pass when deferred is active ---- */
        if (render.render_path == RENDER_PATH_FORWARD) {
        /* R358: do not clear/draw into the previous target when forward MRT is dead. */
        if (!rhi_handle_valid(forward_scene.fb)) {
            LOG_ERROR("Scene FBO invalid; skipping forward pass");
        } else {
        bind_forward_temporal(&render, cmd, &prev_view_proj, &frame_identity);
        rhi_mrt_fbo_bind(cmd, &forward_scene);
        rhi_cmd_clear_color(cmd, underwater ? 0.0f : bg_r, underwater ? 0.05f : bg_g, underwater ? 0.15f : bg_b, 1.0f);
        rhi_cmd_clear_color_attachment(cmd, 1u, 0.0f, 0.0f, 0.0f, 0.0f);
        /* R231-B: clear_color is color-only; GL previously wiped depth here too. */
        rhi_cmd_clear_depth(cmd);

        /* R446: pass the TO-SUN direction (-light dir). sun_dir_vec is the
         * light travel direction (y = -sin(el), downward); the sky shader
         * treats u_sun_dir as the sun's position in the sky, so the sun disc,
         * halo and Mie forward peak were mirrored below the horizon and never
         * visible. The disc is the bloom chain's primary HDR target. */
        skybox_render(&skybox, cmd, &view.e[0][0], &frame_inv_proj.e[0][0], -sun_dir_vec.e[0], -sun_dir_vec.e[1], -sun_dir_vec.e[2], sun_color.e[0], sun_color.e[1], sun_color.e[2]);


        /* R74-2: terrain_render draws terrain with hardcoded lighting + water interaction
         * effects (shoreline foam, underwater caustics/darkening via u_water_y/u_time).
         * It runs unconditionally — the clustered terrain draw below was always
         * depth-culled (same geometry, same depth, LESS test) and is now skipped. */
        if (!model_view)
        terrain_render(&terrain, cmd, &view.e[0][0], &proj.e[0][0], &camera.position.e[0],
                       render.terrain_tex, active_sampler,
                       render.shadow_map.depth_tex, &render.cascade_vp[0].e[0][0], shadow_bias,
                       water.water_y, (f32)total_time, fog_enabled ? 0.3f : 0.0f);

        water_update(&water, (f32)engine.delta_time);
        if (!model_view)
            water_render(&water, cmd, &view.e[0][0], &proj.e[0][0], &camera.position.e[0],
                         render.shadow_map.depth_tex, &render.cascade_vp[0].e[0][0], shadow_bias);

        /* R273: light population (clear + add_dir + 32× orbit add_point) moved
         * above the forward/deferred split so DEFERRED gets fresh lights too.
         * It used to be forward-only here. */

        particles_cull(&particles, cmd);
        particles_render(&particles, cmd, &view.e[0][0], &proj.e[0][0],
                         &prev_view_proj.e[0][0], rw, rh);


        if (rhi_handle_valid(render.skinned_pipeline)) {

            /* R591: clustered mode swaps the skinned draws to the
             * clustered-skinned variant (joint SSBO + shared clustered
             * frag); blinn skinned uniform writes are skipped — the frame
             * emitter covers view/frame state. */
            const bool sk_clustered = fwd_clustered &&
                                      rhi_handle_valid(render.clustered_skin_pipeline);
            if (sk_clustered) {
                Vec3 fog_sk = vec3(bg_r, bg_g, bg_b);
                forward_clustered_bind_frame(cmd, &render,
                                             render.clustered_skin_pipeline, &render.csk,
                                             &lights, &view, &proj, &prev_view_proj,
                                             &camera.position, &ambient_col,
                                             camera.near_plane, camera.far_plane,
                                             fog_enabled, fog_near, fog_far,
                                             &fog_sk, underwater, rw, rh, shadow_bias);
                /* Joints ride the vertex SSBO (R591) — bound ONCE here (the
                 * R590 UPDATE_AFTER_BIND lesson: never re-update a consumed
                 * descriptor set between draws). */
                rhi_cmd_bind_storage_buffer(cmd, skeleton_joint_slot(&render.skeleton),
                                            render.caps.shader_sidecar_paths ? 16u : 0u);
            } else {
            rhi_cmd_bind_pipeline(cmd, wireframe_mode && rhi_handle_valid(render.wire_skinned_pipeline) ? render.wire_skinned_pipeline : render.skinned_pipeline);
            rhi_cmd_set_uniform_mat4(cmd, render.sk_loc_view, &view.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, render.sk_loc_proj, &proj.e[0][0]);
            /* R634: on a sidecar backend the four lighting uniforms come from
             * the temporal CBV rather than from here -- see
             * skinned_mrt_hlsl.vert. Skipping them rather than leaving the
             * writes is deliberate: on D3D12 they resolve to -1 and would be
             * silent no-ops, which is the dropped-write shape R600 exists to
             * eliminate. */
            if (!render.caps.shader_sidecar_paths) {
                rhi_cmd_set_uniform_vec3(cmd, render.sk_loc_light_dir, sun_dir_vec.e[0], sun_dir_vec.e[1], sun_dir_vec.e[2]);
                rhi_cmd_set_uniform_vec3(cmd, render.sk_loc_light_color, sun_color.e[0], sun_color.e[1], sun_color.e[2]);
                rhi_cmd_set_uniform_vec3(cmd, render.sk_loc_ambient, ambient_col.e[0], ambient_col.e[1], ambient_col.e[2]);
                rhi_cmd_set_uniform_vec3(cmd, render.sk_loc_camera_pos,
                    camera.position.e[0], camera.position.e[1], camera.position.e[2]);
            } else {
                forward_temporal_ubo_write_lit(render.device,
                    render.forward_temporal_ubo, &camera.position,
                    &prev_view_proj, &sun_dir_vec, &sun_color, &ambient_col);
                rhi_cmd_bind_uniform_buffer(cmd, render.forward_temporal_ubo,
                    (u32)render.temporal_ubo_binding);
            }
            }

            if (scene.skinned_mesh_count > 0) {
                for (u32 si = 0; si < scene.skinned_mesh_count; si++) {
                    SkinnedMesh *sm = &scene.skinned_meshes[si];
                    Material *mat = (sm->material_idx < scene.material_count) ? &scene.materials[sm->material_idx] : NULL;
                    if (sk_clustered) {
                        clustered_bind_material(cmd, &render, &render.csk, mat, &scene);
                    } else {
                    bind_material(cmd, &render, mat, &scene);
                    rhi_cmd_bind_texel_buffers(cmd, skeleton_joint_slot(&render.skeleton), skeleton_joint_slot(&render.skeleton));
                    }
                    rhi_cmd_bind_vertex_buffer(cmd, sm->vertex_buf, 0);
                    u32 sk_tris = 1u;
                    if (sm->index_count > 0 && rhi_handle_valid(sm->index_buf)) {
                        sk_tris = skin_lod_draw(cmd, &g_skin_lod, scene.skinned_mesh_count, si, sm);
                    } else {
                        rhi_cmd_draw(cmd, 3, 1);
                    }
                    draw_calls++; tri_count += sk_tris;
                }
            } else if (rhi_handle_valid(render.skinned_vbo) && render.skeleton.joint_count >= 4u) {
                /* R445: the procedural arm geometry references joints 0-3 —
                 * skip it if a glTF with fewer joints overrode the skeleton
                 * (joint index 3 would read past the uploaded pose set). */
                if (sk_clustered) {
                    clustered_bind_material(cmd, &render, &render.csk, NULL, &scene);
                } else {
                bind_material(cmd, &render, NULL, &scene);
                rhi_cmd_bind_texel_buffers(cmd, skeleton_joint_slot(&render.skeleton), skeleton_joint_slot(&render.skeleton));
                }
                rhi_cmd_bind_vertex_buffer(cmd, render.skinned_vbo, 0);
                rhi_cmd_bind_index_buffer(cmd, render.skinned_ibo, 0, true);
                rhi_cmd_draw_indexed(cmd, render.skinned_index_count, 1);
                draw_calls++; tri_count += render.skinned_index_count / 3;
        }
        }

        rhi_cmd_bind_pipeline(cmd, active_pipeline);
        rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &view.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &proj.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, sun_dir_vec.e[0], sun_dir_vec.e[1], sun_dir_vec.e[2]);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, sun_color.e[0], sun_color.e[1], sun_color.e[2]);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, ambient_col.e[0], ambient_col.e[1], ambient_col.e[2]);
        /* R600: blinn_phong reads the camera from its ForwardTemporal block,
         * not from the push/loose uniform, so this path must publish and bind
         * forward_temporal_ubo every frame. R606: at the index the active
         * shader declares for it — 0 in GLSL, register b1 on D3D12. */
        forward_temporal_ubo_write(render.device, render.forward_temporal_ubo,
                                   &camera.position, &prev_view_proj);
        rhi_cmd_bind_uniform_buffer(cmd, render.forward_temporal_ubo,
                                    render.temporal_ubo_binding);

        Frustum frustum = frame_frustum;

        /* R438: hoisted above the instanced/per-entity split — entity and
         * static glTF scene draws are no longer mutually exclusive; drew_any
         * now only gates the identity-mesh fallback below. */
        bool drew_any = false;
        if (scene.mesh_count > 0 && rhi_handle_valid(render.instanced_pipeline) &&
            !force_per_entity /* R596 */) {
            ComponentType mesh_query_types[] = { COMP_TRANSFORM, COMP_MESH_REF };
            Query *mq = world_query_cached(world, mesh_query_types, 2);
            u32 instance_count = 0;
            /* Runtime ECS LOD: per-instance camera level, picked while gathering. */
            const bool ecs_lod = g_ecs_lod.active && g_ecs_lod.mesh_count == scene.mesh_count;
            u64 ecs_lod_t0 = 0u;
            f32 ecs_lod_pf = 0.0f;
            f64 ecs_lod_now = 0.0;
            if (ecs_lod) {
                ecs_lod_t0 = time_microseconds();
                ecs_lod_pf = lod_screen_proj_factor(camera.fov, (f32)h);
                ecs_lod_now = (f64)ecs_lod_t0 / 1e6;
                memset(g_ecs_lod.level_inst, 0, sizeof(g_ecs_lod.level_inst));
                g_ecs_lod.vis_tris = g_ecs_lod.vis_tris_lod0 = 0u;
                g_ecs_lod.transitions = g_ecs_lod.draws = g_ecs_lod.fading = 0u;
            }

            if (mq && mq->match_count > 0) {
                for (u32 mi = 0; mi < mq->match_count; mi++) {
                    Archetype *a = mq->matching[mi];
                    /* Find COMP_TRANSFORM column index in archetype key */
                    u32 transform_col = UINT32_MAX, meshref_col = UINT32_MAX;
                    for (u32 ki = 0; ki < a->key.count; ki++) {
                        if (a->key.ids[ki] == COMP_TRANSFORM) transform_col = ki;
                        if (a->key.ids[ki] == COMP_MESH_REF)  meshref_col = ki;
                    }
                    if (transform_col == UINT32_MAX) continue;
                    u32 t_offset = a->offsets[transform_col];
                    u32 m_offset = (meshref_col != UINT32_MAX) ? a->offsets[meshref_col] : 0;
                    Chunk *c = a->chunks;
                    while (c) {
                        for (u32 ci = 0; ci < c->count; ci++) {
                            CTransform *et = (CTransform *)((u8 *)c + t_offset + ci * sizeof(CTransform));
                            Vec3 epos = {{ et->pos[0], et->pos[1], et->pos[2] }};
                            if (!frustum_test_sphere(&frustum, epos, 1.0f)) continue;
                            if (instance_count < INSTANCE_DATA_CAP) {
                                /* Direct-write translation matrix (avoids mat4_identity + mat4_translation overhead). */
                                f32 *md = instance_data + instance_count * 32;
                                md[0]=1; md[1]=0; md[2]=0; md[3]=0;
                                md[4]=0; md[5]=1; md[6]=0; md[7]=0;
                                md[8]=0; md[9]=0; md[10]=1; md[11]=0;
                                md[12]=et->pos[0]; md[13]=et->pos[1]; md[14]=et->pos[2]; md[15]=1;
                                Entity entity = world->entities[((u32 *)((u8 *)c + a->entity_offset))[ci]];
                                Mat4 current_model = mat4_identity();
                                current_model.e[3][0] = et->pos[0];
                                current_model.e[3][1] = et->pos[1];
                                current_model.e[3][2] = et->pos[2];
                                Mat4 previous_model = current_model;
                                motion_history_set_current(&entity_motion_history, entity.index,
                                                           entity.generation, &current_model);
                                motion_history_get_pair(&entity_motion_history, entity.index,
                                                        entity.generation, &previous_model, NULL);
                                memcpy(md + 16, &previous_model, sizeof(previous_model));
                                /* R445: remember the entity's mesh for the
                                 * per-mesh grouped draw below. */
                                if (meshref_col != UINT32_MAX) {
                                    CMeshRef *em = (CMeshRef *)((u8 *)c + m_offset + ci * sizeof(CMeshRef));
                                    inst_mesh_idx[instance_count] =
                                        (em->mesh_index < scene.mesh_count) ? em->mesh_index : 0;
                                } else {
                                    inst_mesh_idx[instance_count] = 0;
                                }
                                if (ecs_lod) {
                                    u32 fade_k;
                                    u8 fade_co;
                                    g_ecs_lod.inst_level[instance_count] =
                                        ecs_lod_pick(&g_ecs_lod, inst_mesh_idx[instance_count],
                                                     entity, et->pos, camera.position, ecs_lod_pf,
                                                     ecs_lod_now, &fade_k, &fade_co);
                                    /* R703a: a fading instance is drawn twice --
                                     * finer level with dither +k, coarser with -k.
                                     * The value rides the previous model's

                                     * column-0 w (md[19], always 0 for the
                                     * translation-only model). */
                                    if (fade_k < LOD_FADE_STEPS) {
                                        if (instance_count + 1u < INSTANCE_DATA_CAP) {
                                            md[19] = lod_fade_dither_value(fade_k, true);
                                            f32 *md2 = md + 32;
                                            memcpy(md2, md, 128);
                                            md2[19] = lod_fade_dither_value(fade_k, false);
                                            inst_mesh_idx[instance_count + 1u] = inst_mesh_idx[instance_count];
                                            g_ecs_lod.inst_level[instance_count + 1u] = fade_co;
                                            instance_count++;
                                        }
                                    }
                                }
                                instance_count++;
                            }
                        }
                        c = c->next;
                    }
                }
            }
            /* cached query — no query_done() needed */
            if (ecs_lod) {
                g_ecs_lod.select_ms = (f64)(time_microseconds() - ecs_lod_t0) / 1000.0;
                g_ecs_lod.frames++;
                g_ecs_lod.select_ms_sum += g_ecs_lod.select_ms;
                g_ecs_lod.vis_tris_sum += g_ecs_lod.vis_tris;
                g_ecs_lod.vis_tris_lod0_sum += g_ecs_lod.vis_tris_lod0;
                g_ecs_lod.transitions_sum += g_ecs_lod.transitions;
                g_ecs_lod.fading_sum += g_ecs_lod.fading;
            }

            {
                InputState *input_state = platform_input(engine.platform);
                /* R364/R365: cam speed = Shift+9/0. Wayland yields '(' / ')' for that chord. */
                if (input_key_down(input_state, 289) &&
                    (input_key_pressed(input_state, 57) || input_key_pressed(input_state, (i32)'('))) {
                    camera.move_speed = fminf(camera.move_speed + 1.0f, 20.0f);
                    LOG_INFO("Camera speed: %.1f", camera.move_speed);
                }
                if (input_key_down(input_state, 289) &&
                    (input_key_pressed(input_state, 48) || input_key_pressed(input_state, (i32)')'))) {
                    camera.move_speed = fmaxf(camera.move_speed - 1.0f, 0.5f);
                    LOG_INFO("Camera speed: %.1f", camera.move_speed);
                }
                if (input_key_down(input_state, (i32)'l')) {
                    sun_azimuth += 1.5f * (f32)engine.delta_time;
                }
                if (input_key_down(input_state, (i32)'j')) {
                    sun_azimuth -= 1.5f * (f32)engine.delta_time;
                }
                if (input_key_down(input_state, (i32)'i')) {
                    sun_elevation = fminf(sun_elevation + 1.0f * (f32)engine.delta_time, 1.55f);
                }
                if (input_key_down(input_state, (i32)'k')) {
                    sun_elevation = fmaxf(sun_elevation - 1.0f * (f32)engine.delta_time, 0.05f);
                }
                if (input_key_pressed(input_state, (i32)'o')) {
                    tod_cycle = !tod_cycle;
                    LOG_INFO("Time-of-day cycle: %s", tod_cycle ? "ON" : "OFF");
                }
                if (tod_cycle) {
                    sun_azimuth += tod_speed * (f32)engine.delta_time;
                    sun_elevation = 0.4f + 0.55f * sinf(sun_azimuth * 0.5f);
                    if (sun_elevation < 0.05f) sun_elevation = 0.05f;
                }
                if (input_key_pressed(input_state, (i32)'f')) {
                    wireframe_mode = !wireframe_mode;
                    LOG_INFO("Wireframe: %s", wireframe_mode ? "ON" : "OFF");
                }
                if (input_key_pressed(input_state, (i32)'p')) {
                    /* R358: DEFERRED without initialized MRT skips forward AND deferred → blank. */
                    if (render.render_path == RENDER_PATH_FORWARD) {
                        if (!render.deferred.initialized) {
                            LOG_WARN("Deferred path unavailable (init/resize failed)");
                        } else {
                            render.render_path = RENDER_PATH_DEFERRED;
                        }
                    } else {
                        render.render_path = RENDER_PATH_FORWARD;
                    }
                    LOG_INFO("Render path: %s",
                             render.render_path == RENDER_PATH_DEFERRED ? "DEFERRED" : "FORWARD");
                }
                /* R363: AA was on 'h' (also terrain dig). Moved to KP_4 (309). */
                if (input_key_pressed(input_state, 309)) {
                    static i32 aa_mode = 3;
                    aa_mode = (aa_mode + 1) % 4;
                    fxaa_enabled = (aa_mode == 1 || aa_mode == 3);
                    taa_enabled = (aa_mode == 2 || aa_mode == 3);
                    const char *aa_names[] = { "off", "FXAA", "TAA", "FXAA+TAA" };
                    LOG_INFO("AA: %s", aa_names[aa_mode]);
                }
                if (input_key_pressed(inp, (i32)'v')) {
                    vsync_on = !vsync_on;
                    apply_frame_pacing(&engine, render.device, vsync_on, fps_limits[fps_limit_idx]);
                    LOG_INFO("VSync: %s (limiter %s)", vsync_on ? "on" : "off",
                             vsync_on ? "off — vsync paces" :
                             engine.target_fps == 0.0f ? "unlimited" : "engaged");
                }
                if (input_key_down(inp, INPUT_KEY_ALT) && input_key_pressed(inp, (i32)'t')) {
                    title_bar_toggle(engine.platform, engine.frame_count);
                } else if (input_key_pressed(inp, (i32)'t')) {
                    nearest_filter = !nearest_filter;
                    LOG_INFO("Tex filter: %s", nearest_filter ? "nearest" : "linear");
                }
                if (input_key_pressed(inp, (i32)'c')) {
                    bg_preset = (bg_preset + 1) % 6;
                    f32 bgs[][3] = { {0.05f,0.05f,0.1f}, {0.0f,0.0f,0.0f}, {0.15f,0.15f,0.15f}, {0.4f,0.6f,0.8f}, {0.02f,0.02f,0.05f}, {0.8f,0.85f,0.9f} };
                    bg_r = bgs[bg_preset][0]; bg_g = bgs[bg_preset][1]; bg_b = bgs[bg_preset][2];
                    const char *bg_names[] = { "dark blue", "black", "gray", "sky blue", "deep space", "overcast" };
                    LOG_INFO("Background: %s", bg_names[bg_preset]);
                }
                if (input_key_pressed(inp, (i32)'.')) {
                    time_preset = (time_preset + 1) % 4;
                    switch (time_preset) {
                        case 0: sun_elevation = 0.93f; sun_azimuth = 1.03f; bg_r=0.05f; bg_g=0.05f; bg_b=0.1f; break;
                        case 1: sun_elevation = 0.15f; sun_azimuth = 3.14f; bg_r=0.5f;  bg_g=0.25f; bg_b=0.1f;  break;
                        case 2: sun_elevation = 0.05f; sun_azimuth = 4.71f; bg_r=0.01f; bg_g=0.01f; bg_b=0.03f; break;
                        case 3: sun_elevation = 0.1f;  sun_azimuth = 0.5f;  bg_r=0.4f;  bg_g=0.3f;  bg_b=0.15f; break;
                    }
                    static const char *td[] = {"Noon", "Sunset", "Midnight", "Dawn"};
                    LOG_INFO("Time preset: %s", td[time_preset]);
                }
                if (input_key_pressed(inp, (i32)'z')) {
                    shadow_bias = fmaxf(shadow_bias - 0.001f, 0.0f);
                    LOG_INFO("Shadow bias: %.4f", shadow_bias);
                }
                if (input_key_pressed(inp, (i32)'x')) {
                    shadow_bias = fminf(shadow_bias + 0.001f, 0.05f);
                    LOG_INFO("Shadow bias: %.4f", shadow_bias);
                }
                if (input_key_pressed(inp, (i32)'e')) {
                    if (!entity_spawn_allowed(world)) {
                        LOG_INFO("Entity cap reached (%u/%u)",
                                 world->entity_count - world->free_stack_top, ENTITY_SPAWN_CAP);
                    } else {
                    Vec3 ecam_fwd = vec3(cam_cp * cam_sy, cam_sp, -cam_cp * cam_cy);
                    /* R439: right vector follows the right-handed view basis
                     * (was (-cy,0,-sy) under the left-handed one). */
                    Vec3 ecam_right = vec3(cam_cy, 0, cam_sy);
                    for (i32 ei = 0; ei < 3; ei++) {
                        if (!entity_spawn_allowed(world)) break;
                        Vec3 offset = vec3_scale(ecam_right, (f32)(ei - 1) * 1.5f);
                        Vec3 spawn_pos = vec3_add(vec3_add(camera.position, vec3_scale(ecam_fwd, 2.0f)), offset);
                        Vec3 half_ext = vec3(0.5f, 0.5f, 0.5f);
                        /* R376: create may reuse Del-parked slots even when count==capacity. */
                        PhysicsBodyHandle new_body = physics_body_create(physics, spawn_pos, half_ext, 1.0f, false, (u32)engine.frame_count);
                        if (!physics_body_handle_is_valid(new_body)) {
                            LOG_INFO("Physics body cap reached (%u)", physics->capacity);
                            break;
                        }
                        Entity se = world_create_entity(world);
                        if (se.index == 0) {
                            physics_body_park(physics, new_body);
                            break;
                        }
                        Vec3 impulse = vec3_scale(ecam_fwd, 15.0f);
                        impulse.e[1] += 5.0f;
                        physics_body_apply_impulse(physics, new_body, impulse);
                        CTransform *st = world_add_component(world, se, COMP_TRANSFORM);
                        if (st) { st->pos[0] = spawn_pos.e[0]; st->pos[1] = spawn_pos.e[1]; st->pos[2] = spawn_pos.e[2]; }
                        CRigidBody *srb = world_add_component(world, se, COMP_RIGID_BODY);
                        if (srb) srb->physics_id = new_body;
                        CMeshRef *smr = world_add_component(world, se, COMP_MESH_REF);
                        if (smr) smr->mesh_index = 0;
                    }
                    LOG_INFO("Spawned 3 entities (%u/%u bodies, %u/%u entities)", physics->count, physics->capacity, world->entity_count, ENTITY_SPAWN_CAP);
                    }
                }
                if (input_key_pressed(inp, (i32)'g') ||
                    (input_key_down(inp, INPUT_KEY_ALT) && input_key_pressed(inp, 257))) {
                    window_mode_switch(&wm_stats, engine.platform, engine.frame_count);
                }
                if (input_key_pressed(inp, (i32)'\'')) {
                    static const f32 rates[] = {200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 0.0f};
                    static const char *rnames[] = {"low", "medium", "high", "ultra", "insane", "OFF"};
                    particle_preset = (particle_preset + 1) % 6;
                    particles.emit_rate = rates[particle_preset];
                    LOG_INFO("Particle rate: %s (%.0f/s)", rnames[particle_preset], rates[particle_preset]);
                }
                if (input_key_pressed(inp, (i32)'q')) {
                    static u32 qm = 0;
                    qm = (qm + 1) % 3;
                    terrain_follow = (qm == 1);
                    cam_height_lock = (qm == 2);
                    if (cam_height_lock) cam_locked_y = camera.position.e[1];
                    static const char *qm_names[] = {"free", "terrain follow", "height lock"};
                    LOG_INFO("Camera Y: %s", qm_names[qm]);
                }
                if (input_key_pressed(inp, (i32)'[')) {
                    static u32 cam_mode = 0;
                    cam_mode = (cam_mode + 1) % 3;
                    third_person = (cam_mode == 1);
                    top_down_view = (cam_mode == 2);
                    static const char *cm[] = {"first-person", "third-person", "top-down"};
                    LOG_INFO("Camera: %s", cm[cam_mode]);
                }
                if (input_key_pressed(inp, (i32)'1')) {
                    Vec3 epicenter = camera.position;
                    particles.emit_pos[0] = epicenter.e[0];
                    particles.emit_pos[1] = epicenter.e[1];
                    particles.emit_pos[2] = epicenter.e[2];
                    particles.emit_rate = 5000.0f;
                    screen_shake = 2.0f;
                    for (u32 bi = 1; bi < physics->count; bi++) {
                        Vec3 dir = vec3_sub(physics->bodies[bi].position, epicenter);
                        f32 dist = vec3_len(dir);
                        if (dist < 0.01f) dist = 0.01f;
                        f32 force = fmaxf(0.0f, 20.0f - dist * 2.0f);
                        Vec3 imp = vec3_scale(vec3_scale(dir, 1.0f/dist), force);
                        imp.e[1] += force * 0.5f;
                        physics_body_apply_impulse(physics, (PhysicsBodyHandle){bi, physics->bodies[bi].generation}, imp);
                    }
                    LOG_INFO("EXPLOSION at (%.1f,%.1f,%.1f)", epicenter.e[0], epicenter.e[1], epicenter.e[2]);
                }
                if (input_key_pressed(inp, (i32)'2')) {
                    Vec3 cam_pos = camera.position;
                    for (u32 bi = 1; bi < physics->count; bi++) {
                        if (physics->bodies[bi].is_static) continue;
                        Vec3 dir = vec3_sub(cam_pos, physics->bodies[bi].position);
                        f32 dist = vec3_len(dir);
                        if (dist < 0.01f) dist = 0.01f;
                        f32 force = 10.0f / (1.0f + dist * 0.5f);
                        physics_body_apply_impulse(physics, (PhysicsBodyHandle){bi, physics->bodies[bi].generation}, vec3_scale(vec3_scale(dir, 1.0f/dist), force));
                    }
                    LOG_INFO("MAGNET: pulling %u bodies", physics->count > 1 ? physics->count - 1 : 0);
                }
                if (input_key_pressed(inp, (i32)'3')) {
                    static const f32 radii[] = {1.0f, 3.0f, 6.0f, 10.0f, 20.0f};
                    static const char *rn[] = {"tiny","small","medium","large","huge"};
                    static u32 ri = 1;
                    ri = (ri + 1) % 5;
                     brush_radius = radii[ri];
                     LOG_INFO("Brush: %s (%.0f)%s", rn[ri], brush_radius, brush_flatten ? " FLAT" : "");
                 }
                 /* R364: bare WASD moves — brush/ambient/teleport/mass need Shift. */
                 if (input_key_down(inp, 289) && input_key_pressed(inp, (i32)'a')) {
                     brush_mode = (brush_mode + 1) % 4;
                     brush_flatten = (brush_mode == 1);
                     static const char *bm[] = {"raise/lower", "flatten", "erode", "noise stamp"};
                     LOG_INFO("Brush mode: %s", bm[brush_mode]);
                 }
                if (input_key_pressed(inp, 260)) {
                    if (selected_entity_count > 0 && selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (st) {
                            Vec3 old_cam = camera.position;
                            camera.position.e[0] = st->pos[0];
                            camera.position.e[1] = st->pos[1] + 2.0f;
                            camera.position.e[2] = st->pos[2];
                            st->pos[0] = old_cam.e[0];
                            st->pos[1] = old_cam.e[1];
                            st->pos[2] = old_cam.e[2];
                            if (sr && physics_body_resolve(physics, sr->physics_id)) {
                                RigidBody *sb = physics_body_resolve(physics, sr->physics_id);
                                sb->position = old_cam;
                                sb->velocity = vec3(0, 0, 0);
                                /* R375: resting dynamic also skips BVH refit — not only static. */
                                sb->rest_frames = 0;
                                physics->bvh_dirty = true;
                            }
                            LOG_INFO("SWAPPED positions with entity %u", selected_entity_id);
                        }
                    }
                }
                if (input_key_down(inp, 289) && input_key_pressed(inp, (i32)'d')) {
                    if (selected_entity_count > 0 && selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            static const f32 masses[] = {0.5f, 1.0f, 5.0f, 20.0f, 100.0f};
                            static const char *mn[] = {"light","normal","heavy","very heavy","immovable"};
                            static u32 mi = 1;
                            mi = (mi + 1) % 5;
                            RigidBody *mb = physics_body_resolve(physics, sr->physics_id);
                            mb->mass = masses[mi];
                            /* R373: impulse uses inv_mass — keep in sync with create path. */
                            mb->inv_mass = (mb->is_static || mb->mass <= 0.0f) ? 0.0f : (1.0f / mb->mass);
                            LOG_INFO("Mass: %s (%.1f)", mn[mi], masses[mi]);
                        }
                    }
                }
                if (input_key_down(inp, 289) && input_key_pressed(inp, (i32)'s')) {
                    static const f32 am[] = {0.3f, 0.5f, 1.0f, 2.0f, 4.0f};
                    static const char *an[] = {"dark","dim","normal","bright","overlit"};
                    static u32 ai = 2;
                    ai = (ai + 1) % 5;
                    ambient_mult = am[ai];
                    LOG_INFO("Ambient: %s (%.1fx)", an[ai], ambient_mult);
                }
                if (input_key_down(inp, 289) && input_key_pressed(inp, (i32)'w')) {
                    if (selected_entity_count > 0 && selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (st) {
                            st->pos[0] = camera.position.e[0];
                            st->pos[1] = camera.position.e[1];
                            st->pos[2] = camera.position.e[2];
                        }
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            RigidBody *tb = physics_body_resolve(physics, sr->physics_id);
                            tb->position = camera.position;
                            tb->velocity = vec3(0, 0, 0);
                            /* R375: resting dynamic also skips BVH refit — not only static. */
                            tb->rest_frames = 0;
                            physics->bvh_dirty = true;
                        }
                        LOG_INFO("Entity %u teleported to camera", selected_entity_id);
                    }
                }
                if (input_key_pressed(inp, (i32)'4')) {
                    if (selected_entity_count > 0 && selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            physics_body_apply_impulse(physics, sr->physics_id, vec3_scale(cam_fwd, 15.0f));
                            LOG_INFO("THREW entity %u forward", selected_entity_id);
                        }
                    }
                }
                if (input_key_pressed(inp, (i32)'5')) {
                    static const f32 rests[] = {0.0f, 0.3f, 0.6f, 0.9f, 1.0f};
                    static const char *rn[] = {"no bounce","low","medium","high","super bouncy"};
                    static u32 ri = 1;
                    ri = (ri + 1) % 5;
                    for (u32 bi = 0; bi < physics->count; bi++) {
                        if (!physics->bodies[bi].is_static) physics->bodies[bi].restitution = rests[ri];
                    }
                    LOG_INFO("Restitution: %s (%.1f)", rn[ri], rests[ri]);
                }
                if (input_key_pressed(inp, (i32)'6')) {
                    if (selected_entity_count > 0 && selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            RigidBody *fb = physics_body_resolve(physics, sr->physics_id);
                            fb->is_static = !fb->is_static;
                            /* R373: resolve_contact uses inv_mass; static BVH skips refit. */
                            if (fb->is_static) {
                                fb->inv_mass = 0.0f;
                                fb->velocity = vec3(0, 0, 0);
                            } else {
                                fb->inv_mass = (fb->mass <= 0.0f) ? 0.0f : (1.0f / fb->mass);
                                fb->velocity = vec3(0, 0, 0);
                            }
                            physics->bvh_dirty = true;
                            LOG_INFO("Entity %u: %s", selected_entity_id, fb->is_static ? "FROZEN" : "UNFROZEN");
                        }
                    }
                }
                if (input_key_pressed(inp, (i32)'7')) {
                    if (selected_entity_count > 0 && selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            static const f32 sizes[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
                            static const char *sn[] = {"tiny","small","normal","large","huge"};
                            static u32 si = 1;
                            si = (si + 1) % 5;
                            RigidBody *sb = physics_body_resolve(physics, sr->physics_id);
                            sb->half_extent = vec3(sizes[si], sizes[si], sizes[si]);
                            /* R373: resting bodies skip BVH refit — force rebuild on size change. */
                            sb->rest_frames = 0;
                            physics->bvh_dirty = true;
                            LOG_INFO("Entity %u scale: %s (%.1f)", selected_entity_id, sn[si], sizes[si]);
                        }
                    }
                }
                if (input_key_pressed(inp, (i32)'8')) {
                    slow_motion = !slow_motion;
                    LOG_INFO("Slow-mo: %s", slow_motion ? "ON (0.25x)" : "OFF");
                }
                if (input_key_pressed(inp, (i32)'0') && !input_key_down(inp, 289)) {
                    static const Vec3 wcolors[] = {{.e={0.1f,0.3f,0.5f}},{.e={0.0f,0.15f,0.3f}},{.e={0.05f,0.4f,0.3f}},{.e={0.3f,0.2f,0.1f}},{.e={0.15f,0.15f,0.25f}}};
                    static const char *wcn[] = {"ocean blue","deep sea","tropical","murky","twilight"};
                    water_color_preset = (water_color_preset + 1) % 5;
                    water.color = wcolors[water_color_preset];
                    LOG_INFO("Water color: %s", wcn[water_color_preset]);
                }
                if (input_key_pressed(inp, (i32)',')) {
                    /* R363/R370: record→stop arms playback (manual or CAM_PATH_CAPACITY); , plays. */
                    if (recording_path) {
                        recording_path = false;
                        path_offer_playback = (path_count > 0);
                        LOG_INFO("Path recording STOPPED (%u frames). Press , to playback.", path_count);
                    } else if (playing_path) {
                        playing_path = false; path_idx = 0;
                        path_offer_playback = false;
                        LOG_INFO("Path playback STOPPED");
                    } else if (path_offer_playback && path_count > 0) {
                        playing_path = true; path_idx = 0;
                        path_offer_playback = false;
                        LOG_INFO("Path playback STARTED (%u frames)", path_count);
                    } else {
                        recording_path = true; path_count = 0;
                        path_offer_playback = false;
                        LOG_INFO("Path recording STARTED (max %d frames)", CAM_PATH_CAPACITY);
                    }
                }
                if (input_key_pressed(inp, (i32)'/')) {
                    fog_enabled = !fog_enabled;
                    LOG_INFO("Distance fog: %s (near=%.0f far=%.0f)", fog_enabled ? "ON" : "OFF", fog_near, fog_far);
                }
                if (fog_enabled) {
                    if (input_key_pressed(inp, (i32)'\\')) { fog_far = fminf(fog_far + 5.0f, 200.0f); LOG_INFO("Fog far: %.0f", fog_far); }
                }
                /* R364: FPS moved to Shift+` (handled with ImUI toggle above). */
                /* R363: layout was on 'k' (sun elevation); moved to KP_3 (308). */
                if (input_key_pressed(inp, 308)) {
                    layout_mode = (layout_mode + 1) % 4;
                    static const char *layout_names[] = { "grid", "circle", "spiral", "wave" };
                    ComponentType lq_types[] = { COMP_TRANSFORM };
                    Query *lq = world_query(world, lq_types, 1);
                    u32 li = 0;
                    if (lq) {
                        for (u32 lmi = 0; lmi < lq->match_count; lmi++) {
                            Archetype *la = lq->matching[lmi];
                            Chunk *lc = la->chunks;
                            while (lc) {
                                u32 *lents = (u32 *)((u8 *)lc + la->entity_offset);
                                for (u32 lci = 0; lci < lc->count; lci++) {
                                    Entity le = world->entities[lents[lci]];
                                    CTransform *lt = world_get_component(world, le, COMP_TRANSFORM);
                                    if (!lt) continue;
                                    f32 t = (f32)li / 10.0f;
                                    switch (layout_mode) {
                                    case 0:
                                        lt->pos[0] = (f32)(li % 5) * 2.0f - 4.0f;
                                        lt->pos[1] = 8.0f + (f32)(li / 5) * 3.0f;
                                        lt->pos[2] = 0.0f;
                                        break;
                                    case 1:
                                        lt->pos[0] = cosf(t * 6.2832f) * 6.0f;
                                        lt->pos[1] = 5.0f;
                                        lt->pos[2] = sinf(t * 6.2832f) * 6.0f;
                                        break;
                                    case 2:
                                        lt->pos[0] = cosf(t * 12.566f) * (1.0f + t * 5.0f);
                                        lt->pos[1] = 2.0f + t * 8.0f;
                                        lt->pos[2] = sinf(t * 12.566f) * (1.0f + t * 5.0f);
                                        break;
                                    case 3:
                                        lt->pos[0] = (f32)(li % 5) * 2.0f - 4.0f;
                                        lt->pos[1] = 5.0f + sinf((f32)li * 0.8f) * 3.0f;
                                        lt->pos[2] = (f32)(li / 5) * 2.0f - 1.0f;
                                        break;
                                    }
                                    /* R372: sync via physics_id — old path only wrote bodies 1..10. */
                                    CRigidBody *lr = world_get_component(world, le, COMP_RIGID_BODY);
                                    if (lr && physics_body_resolve(physics, lr->physics_id)) {
                                        RigidBody *lb = physics_body_resolve(physics, lr->physics_id);
                                        lb->position = vec3(lt->pos[0], lt->pos[1], lt->pos[2]);
                                        lb->velocity = vec3(0, 0, 0);
                                        lb->rest_frames = 0;
                                    }
                                    li++;
                                }
                                lc = lc->next;
                            }
                        }
                    }
                    query_done(lq);
                    /* R374: static/resting bodies skip BVH refit — force rebuild after layout. */
                    if (li > 0) physics->bvh_dirty = true;
                    LOG_INFO("Layout: %s (%u entities)", layout_names[layout_mode], li);
                }
                /* R364/R368: Shift+Space = ALL STOP (even with selection); else entity impulse; else jump. */
                if (input_key_pressed(inp, 32)) {
                    if (input_key_down(inp, 289)) {
                        u32 stopped = 0;
                        for (u32 bi = 1; bi < physics->count; bi++) {
                            if (!physics->bodies[bi].is_static && vec3_len(physics->bodies[bi].velocity) > 0.1f) {
                                physics->bodies[bi].velocity = vec3(0, 0, 0);
                                stopped++;
                            }
                        }
                        if (stopped > 0) LOG_INFO("ALL STOP: %u bodies", stopped);
                    } else if (selected_entity_id > 0) {
                        Entity se = world->entities[selected_entity_id];
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            Vec3 v = physics_body_resolve(physics, sr->physics_id)->velocity;
                            f32 spd = vec3_len(v);
                            if (spd > 2.0f) {
                                physics_body_resolve(physics, sr->physics_id)->velocity = vec3(0, 0, 0);
                                LOG_INFO("Entity %u STOPPED (was %.1f m/s)", selected_entity_id, spd);
                            } else {
                                physics_body_apply_impulse(physics, sr->physics_id, vec3(0, 8.0f, 0));
                            }
                        }
                    }
                }
                if (input_key_pressed(inp, (i32)'m') && bench_frames == 0) {
                    bench_saved.taa = taa_enabled; bench_saved.fxaa = fxaa_enabled;
                    bench_saved.mb = mb_enabled; bench_saved.dof = dof_enabled;
                    bench_saved.ssr = ssr_enabled; bench_saved.ssgi = ssgi_enabled;
                    bench_saved.cs = cs_enabled; bench_saved.vol = vol_enabled;
                    bench_saved.lf = lf_enabled; bench_saved.bloom = (postfx.bloom_strength > 0.0f);
                    bench_saved.gr = (god_rays_intensity > 0.0f); bench_saved.sss = sss_enabled;
                    /* R433: save exact values + preset indices for restore. */
                    bench_saved.bloom_val = postfx.bloom_strength;
                    bench_saved.bloom_preset_idx = bloom_preset;
                    bench_saved.gr_val = god_rays_intensity;
                    bench_saved.gr_preset_idx = gr_preset;
                    bench_saved.sharpen = sharpen_enabled; bench_saved.cg = cg_enabled;
                    bench_saved.lensfx = lensfx_enabled;
                    taa_enabled = false; fxaa_enabled = false; mb_enabled = false;
                    dof_enabled = false; ssr_enabled = false; ssgi_enabled = false;
                    cs_enabled = false; vol_enabled = false; lf_enabled = false;
                    postfx.bloom_strength = 0.0f; god_rays_intensity = 0.0f;
                    sss_enabled = false; sharpen_enabled = false; cg_enabled = false;
                    lensfx_enabled = false;
                    bench_frames = 120;
                    bench_start = 0.0;
                    LOG_INFO("Benchmark: 120 frames with all effects OFF");
                }
                if (input_key_pressed(inp, (i32)'u')) {
                    show_help = !show_help;
                }
                if (input_key_pressed(inp, (i32)'r')) {
                    for (u32 ri = 1; ri <= 10 && ri < physics->count; ri++) {
                        /* R377: do not unpark Del slots — would create ghost static colliders. */
                        if (physics_body_is_parked(&physics->bodies[ri])) continue;
                        physics->bodies[ri].position.e[0] = (f32)((ri - 1) % 5) * 2.0f - 4.0f;
                        physics->bodies[ri].position.e[1] = 8.0f + (f32)((ri - 1) / 5) * 3.0f;
                        physics->bodies[ri].position.e[2] = 0.0f;
                        physics->bodies[ri].velocity = vec3(0, 0, 0);
                        physics->bodies[ri].rest_frames = 0;
                    }
                    /* R374: resting/static skip BVH refit after teleport-home. */
                    if (physics->count > 1) physics->bvh_dirty = true;
                    LOG_INFO("Scene reset: %u bodies + terrain regenerated", physics->count > 1 ? (physics->count - 1 < 10 ? physics->count - 1 : 10) : 0);
                    terrain_generate(&terrain, terrain_preset);
                }
                /* R363: KP_0 must not be 300 — that slot is INPUT_MOUSE_LEFT. */
                if (input_key_pressed(inp, 305)) {
                    particles.emit_pos[0] = camera.position.e[0];
                    particles.emit_pos[1] = camera.position.e[1];
                    particles.emit_pos[2] = camera.position.e[2];
                    particles.emit_rate = 2000.0f;
                    for (u32 bi = 1; bi < physics->count; bi++) {
                        physics_body_apply_impulse(physics, (PhysicsBodyHandle){bi, physics->bodies[bi].generation}, vec3(0, 15.0f, 0));
                    }
                    LOG_INFO("Boom! Particles + impulse at camera");
                    screen_shake = 1.0f;
                }
                if (input_key_released(inp, 305)) {
                    particles.emit_pos[0] = 0.0f;
                    particles.emit_pos[1] = 2.0f;
                    particles.emit_pos[2] = 0.0f;
                    particles.emit_rate = 200.0f;
                }
                /* R363: trail was on 'j' (sun azimuth); tornado was on 't' (tex filter). */
                if (input_key_pressed(inp, 307)) {
                    particle_trail = !particle_trail;
                    LOG_INFO("Particle trail: %s", particle_trail ? "ON (follows selected entity)" : "OFF");
                }
                if (input_key_pressed(inp, 306)) {
                    tornado_mode = !tornado_mode;
                    LOG_INFO("Tornado mode: %s", tornado_mode ? "ON" : "OFF");
                }
                if (input_key_down(inp, (i32)'y') || input_key_down(inp, (i32)'h')) {
                    f32 fwd_x = cam_fwd.e[0], fwd_z = cam_fwd.e[2];
                    f32 tx = camera.position.e[0] + fwd_x * 5.0f;
                    f32 tz = camera.position.e[2] + fwd_z * 5.0f;
                    if (brush_mode == 1) {
                        terrain_flatten(&terrain, tx, tz, brush_radius);
                    } else if (brush_mode == 2) {
                        terrain_erode(&terrain, tx, tz, brush_radius, 1);
                    } else if (brush_mode == 3) {
                        terrain_noise_stamp(&terrain, tx, tz, brush_radius, 1.5f, (f32)total_time);
                    } else {
                        f32 str = input_key_down(inp, (i32)'y') ? 0.3f : -0.3f;
                        terrain_modify_height(&terrain, tx, tz, brush_radius, str * (f32)engine.delta_time);
                    }
                }
                if (input_key_pressed(inp, (i32)';')) {
                    terrain_preset = (terrain_preset + 1) % 5;
                    terrain_generate(&terrain, terrain_preset);
                    static const char *tnames[] = {"Rolling Hills", "Volcano", "Waves", "Ridged", "Craters"};
                    LOG_INFO("Terrain preset: %s", tnames[terrain_preset]);
                }
                /* R361: Enter (257) — was Tab, which also toggled the debug UI overlay. */
                if (input_key_pressed(inp, 257) && !input_key_down(inp, INPUT_KEY_ALT)) {
                    ComponentType sel_types[] = { COMP_TRANSFORM, COMP_MESH_REF };
                    Query *sq = world_query(world, sel_types, 2);
                    u32 total = 0;
                    if (sq) {
                        for (u32 qi = 0; qi < sq->match_count; qi++) {
                            Archetype *a = sq->matching[qi];
                            Chunk *c = a->chunks;
                            while (c) { total += c->count; c = c->next; }
                        }
                    }
                    selected_entity_count = total;
                    if (total > 0) {
                        selected_entity_idx = (selected_entity_idx + 1) % total;
                        u32 si = 0;
                        if (sq) {
                            for (u32 qi = 0; qi < sq->match_count; qi++) {
                                Archetype *a = sq->matching[qi];
                                Chunk *c = a->chunks;
                                while (c) {
                                    u32 *ents = (u32 *)((u8 *)c + a->entity_offset);
                                    for (u32 ci = 0; ci < c->count; ci++) {
                                        if (si == selected_entity_idx) {
                                            selected_entity_id = ents[ci];
                                            Entity se = world->entities[ents[ci]];
                                            CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                                            if (st) LOG_INFO("Selected entity %u/%u at (%.1f,%.1f,%.1f)",
                                                selected_entity_idx, total,
                                                st->pos[0], st->pos[1], st->pos[2]);
                                        }
                                        si++;
                                    }
                                    c = c->next;
                                }
                            }
                        }
                    }
                    query_done(sq);
                }
            }

            if (input_key_pressed(inp, 288) && selected_entity_id > 0) {
                Entity se = world->entities[selected_entity_id];
                /* R372/R376/R379: park body for create reuse. */
                CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                if (sr) physics_body_park(physics, sr->physics_id);
                world_destroy_entity(world, se);
                LOG_INFO("Deleted entity %u (was %u/%u)", selected_entity_id, selected_entity_idx, selected_entity_count);
                selected_entity_id = 0;
                if (selected_entity_idx > 0) selected_entity_idx--;
                selected_entity_count = selected_entity_count > 0 ? selected_entity_count - 1 : 0;
            }

            if (input_key_pressed(inp, (i32)']') && selected_entity_id > 0) {
                if (!entity_spawn_allowed(world)) {
                    LOG_INFO("Entity cap reached (%u/%u)",
                             world->entity_count - world->free_stack_top, ENTITY_SPAWN_CAP);
                } else {
                Entity se = world->entities[selected_entity_id];
                CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                CMeshRef   *sm = world_get_component(world, se, COMP_MESH_REF);
                CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                Entity ne = world_create_entity(world);
                CTransform *nt = world_add_component(world, ne, COMP_TRANSFORM);
                if (nt && st) { nt->pos[0] = st->pos[0] + 1.5f; nt->pos[1] = st->pos[1]; nt->pos[2] = st->pos[2]; }
                if (sm) { CMeshRef *nm = world_add_component(world, ne, COMP_MESH_REF); if (nm) *nm = *sm; }
                if (sr && physics_body_resolve(physics, sr->physics_id)) {
                    RigidBody *src = physics_body_resolve(physics, sr->physics_id);
                    Vec3 dpos = vec3(st ? st->pos[0] + 1.5f : src->position.e[0] + 1.5f,
                                     st ? st->pos[1] : src->position.e[1],
                                     st ? st->pos[2] : src->position.e[2]);
                    /* R374: copy half_extent/mass/static — was hardcoded 0.5³ / mass 1. */
                    /* R376: create reuses Del-parked slots when count==capacity. */
                    f32 clone_mass = src->mass > 0.0f ? src->mass : 1.0f;
                    PhysicsBodyHandle nid = physics_body_create(physics, dpos, src->half_extent, clone_mass,
                                                  src->is_static, (u32)engine.frame_count);
                    if (physics_body_handle_is_valid(nid)) {
                        physics->bodies[nid.index].restitution = src->restitution;
                        /* R378: create(is_static) zeroes mass — keep mass for later `6` unfreeze. */
                        if (src->is_static) {
                            physics->bodies[nid.index].mass = clone_mass;
                            physics->bodies[nid.index].inv_mass = 0.0f;
                        }
                        CRigidBody *nr = world_add_component(world, ne, COMP_RIGID_BODY);
                        if (nr) nr->physics_id = nid;
                    } else {
                        LOG_INFO("Physics body cap reached — clone has no rigid body");
                    }
                }
                selected_entity_count++;
                LOG_INFO("Duplicated entity %u -> new %u (])", selected_entity_id, ne.index);
                }
            }

            if (physics_mode == 3) {
                f32 gs = 5.0f * (f32)engine.delta_time;
                if (input_key_down(inp, 261)) custom_gravity.e[0] -= gs;
                if (input_key_down(inp, 262)) custom_gravity.e[0] += gs;
                if (input_key_down(inp, 263)) custom_gravity.e[2] -= gs;
                if (input_key_down(inp, 264)) custom_gravity.e[2] += gs;
                if (input_key_down(inp, 283)) custom_gravity.e[1] += gs;
                if (input_key_down(inp, 284)) custom_gravity.e[1] -= gs;
                for (u32 gi = 0; gi < physics->count; gi++) {
                    if (!physics->bodies[gi].is_static)
                        physics->bodies[gi].acceleration = custom_gravity;
                }
            } else if (selected_entity_id > 0) {
                Entity se = world->entities[selected_entity_id];
                CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                if (st) {
                    /* R371: only move+sync while a move key is held — R370 cleared
                     * velocity every frame and killed Space/4 impulses. */
                    bool moving = input_key_down(inp, 261) || input_key_down(inp, 262) ||
                                  input_key_down(inp, 263) || input_key_down(inp, 264) ||
                                  input_key_down(inp, 283) || input_key_down(inp, 284);
                    if (moving) {
                        f32 ms = 5.0f * (f32)engine.delta_time;
                        if (input_key_down(inp, 261)) st->pos[0] -= ms;
                        if (input_key_down(inp, 262)) st->pos[0] += ms;
                        if (input_key_down(inp, 263)) st->pos[2] -= ms;
                        if (input_key_down(inp, 264)) st->pos[2] += ms;
                        if (input_key_down(inp, 283)) st->pos[1] += ms;
                        if (input_key_down(inp, 284)) st->pos[1] -= ms;
                        CRigidBody *sr = world_get_component(world, se, COMP_RIGID_BODY);
                        if (sr && physics_body_resolve(physics, sr->physics_id)) {
                            RigidBody *mb = physics_body_resolve(physics, sr->physics_id);
                            mb->position = vec3(st->pos[0], st->pos[1], st->pos[2]);
                            mb->velocity = vec3(0, 0, 0);
                            /* R375: resting dynamic also skips BVH refit — not only static. */
                            mb->rest_frames = 0;
                            physics->bvh_dirty = true;
                        }
                    }
                }
            }

            /* R364: Shift+9 is cam speed — skip gravity mode while Shift held. */
            if (input_key_pressed(inp, (i32)'9') && !input_key_down(inp, 289)) {
                physics_mode = (physics_mode + 1) % 4;
                gravity_enabled = (physics_mode == 0);
                velocity_damping = (physics_mode == 2);
                for (u32 gi = 0; gi < physics->count; gi++) {
                    if (!physics->bodies[gi].is_static) {
                        if (physics_mode == 0) physics->bodies[gi].acceleration = vec3(0, -9.81f, 0);
                        else if (physics_mode == 3) physics->bodies[gi].acceleration = custom_gravity;
                        else physics->bodies[gi].acceleration = vec3(0, 0, 0);
                    }
                }
                static const char *gn[] = {"gravity", "zero-g", "damping", "custom gravity"};
                LOG_INFO("Physics mode: %s (%.1f,%.1f,%.1f)", gn[physics_mode], custom_gravity.e[0], custom_gravity.e[1], custom_gravity.e[2]);
            }

            /* R438: drew_any hoisted above the instanced/per-entity split. */
            if (instance_count > 0) {
                RHIBuffer inst_slot = render.instance_buf[rhi_frame_index(render.device) & 1u];
                /* R590: clustered mode swaps the ECS instanced draws to the
                 * clustered-instanced variant (SSBO instances + shared
                 * clustered frag); the blinn-instanced uniform writes are
                 * skipped — the frame emitter covers view/frame state. */
                const bool inst_clustered = fwd_clustered &&
                                            rhi_handle_valid(render.clustered_inst_pipeline);
                if (inst_clustered) {
                    Vec3 fog_ci = vec3(bg_r, bg_g, bg_b);
                    forward_clustered_bind_frame(cmd, &render,
                                                 render.clustered_inst_pipeline, &render.cli,
                                                 &lights, &view, &proj, &prev_view_proj,
                                                 &camera.position, &ambient_col,
                                                 camera.near_plane, camera.far_plane,
                                                 fog_enabled, fog_near, fog_far,
                                                 &fog_ci, underwater, rw, rh, shadow_bias);
                    /* Instances ride the vertex SSBO (R590) — bound ONCE
                     * here: re-updating an already-bound-and-consumed
                     * descriptor set between draws invalidates the command
                     * buffer (no UPDATE_AFTER_BIND). Content changes ride
                     * rhi_cmd_update_buffer below; the binding is constant. */
                    rhi_cmd_bind_storage_buffer(cmd, inst_slot,
                                                render.caps.shader_sidecar_paths ? 16u : 0u);
                } else {
                rhi_cmd_bind_pipeline(cmd, wireframe_mode && rhi_handle_valid(render.wire_instanced_pipeline) ? render.wire_instanced_pipeline : render.instanced_pipeline);
                rhi_cmd_set_uniform_mat4(cmd, render.inst_loc_view, &view.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, render.inst_loc_proj, &proj.e[0][0]);
                /* R632: on a sidecar backend the four lighting uniforms are
                 * read from the temporal CBV, not written here -- see
                 * instanced_mrt_hlsl.vert for why the push block cannot hold
                 * them. The GLSL path is untouched. The writes below are
                 * skipped rather than left in place: on D3D12 they resolve to
                 * -1 (no marker) and would be silent no-ops, which is the
                 * "dropped write" shape R600 exists to avoid.
                 *
                 * R636: the CBV write and bind are NOT part of that skip.
                 * They used to sit inside it, which meant the D3D12 path
                 * never bound the temporal block at all -- the instanced
                 * fragment shader read an unbound descriptor at b1 and the
                 * GPU hung (DXGI_ERROR_DEVICE_HUNG, 0x887a0006) on the
                 * first frame. Both backends need the bind; only the four
                 * loose uniform writes are backend-specific. */
                if (!render.caps.shader_sidecar_paths) {
                    rhi_cmd_set_uniform_vec3(cmd, render.inst_loc_light_dir, sun_dir_vec.e[0], sun_dir_vec.e[1], sun_dir_vec.e[2]);
                    rhi_cmd_set_uniform_vec3(cmd, render.inst_loc_light_color, sun_color.e[0], sun_color.e[1], sun_color.e[2]);
                    rhi_cmd_set_uniform_vec3(cmd, render.inst_loc_ambient, ambient_col.e[0], ambient_col.e[1], ambient_col.e[2]);
                    rhi_cmd_set_uniform_vec3(cmd, render.inst_loc_camera_pos,
                        camera.position.e[0], camera.position.e[1], camera.position.e[2]);
                }
                forward_temporal_ubo_write_lit(render.device,
                    render.forward_temporal_ubo, &camera.position,
                    &prev_view_proj, &sun_dir_vec, &sun_color, &ambient_col);
                rhi_cmd_bind_uniform_buffer(cmd, render.forward_temporal_ubo,
                    (u32)render.temporal_ubo_binding);
                }

                /* R445: group instances by MeshRef.mesh_index — previously every
                 * scene mesh was drawn at EVERY entity transform, so adding the
                 * showcase meshes stacked all scene geometry onto all entities.
                 * Entities are few (<100), so an O(meshes x instances)
                 * compaction per frame is negligible.
                 * Runtime ECS LOD: instances are bucketed by (mesh, level)
                 * instead (one counting sort); level l >= 1 draws the mesh's
                 * LOD vertices with its level index range. Buckets are drawn
                 * in chunks of ECS_LOD_DRAW_CHUNK rows (vkCmdUpdateBuffer
                 * limit). */
                if (ecs_lod) {
                    EcsLod *E = &g_ecs_lod;
                    lod_bucket_instances(inst_mesh_idx, E->inst_level, instance_count,
                                         scene.mesh_count, ECS_LOD_LEVELS,
                                         E->bucket_off, E->bucket_order);
                    for (u32 i = 0; i < scene.mesh_count; i++) {
                        Mesh *m = &scene.meshes[i];
                        Material *mat = (m->material_idx < scene.material_count) ? &scene.materials[m->material_idx] : NULL;
                        for (u32 l = 0; l < ECS_LOD_LEVELS; l++) {
                            u32 b0 = E->bucket_off[i * ECS_LOD_LEVELS + l];
                            u32 b1 = E->bucket_off[i * ECS_LOD_LEVELS + l + 1u];
                            for (u32 c0 = b0; c0 < b1; c0 += ECS_LOD_DRAW_CHUNK) {
                                u32 cnt = b1 - c0 < ECS_LOD_DRAW_CHUNK ? b1 - c0 : ECS_LOD_DRAW_CHUNK;
                                for (u32 k = 0; k < cnt; k++)
                                    memcpy(instance_draw + (usize)k * 32,
                                           instance_data + (usize)E->bucket_order[c0 + k] * 32, 128);
                                rhi_cmd_update_buffer(cmd, inst_slot, 0u, instance_draw, cnt * 128u);
                                rhi_cmd_bind_pipeline(cmd, inst_clustered ? render.clustered_inst_pipeline :
                                    (wireframe_mode && rhi_handle_valid(render.wire_instanced_pipeline) ?
                                     render.wire_instanced_pipeline : render.instanced_pipeline));
                                if (inst_clustered) {
                                    clustered_bind_material(cmd, &render, &render.cli, mat, &scene);
                                } else {
                                    bind_material(cmd, &render, mat, &scene);
                                    rhi_cmd_bind_texel_buffers(cmd, inst_slot, inst_slot);
                                }
                                RHIBuffer level_vbo = E->mesh_vbo[(usize)i * ECS_LOD_LEVELS + l];
                                rhi_cmd_bind_vertex_buffer(cmd, rhi_handle_valid(level_vbo) ? level_vbo : m->vertex_buf, 0);
                                if (l > 0u) {
                                    rhi_cmd_bind_index_buffer(cmd, E->mesh_ibo[i], 0, true);
                                    rhi_cmd_draw_indexed_base(cmd, E->mesh_tris[(usize)i * ECS_LOD_LEVELS + l] * 3u,
                                                              cnt, E->mesh_first[(usize)i * ECS_LOD_LEVELS + l], 0);
                                } else if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                                    rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                                    rhi_cmd_draw_indexed(cmd, m->index_count, cnt);
                                } else {
                                    rhi_cmd_draw(cmd, 3, cnt);
                                }
                                draw_calls++; E->draws++;
                                tri_count += E->mesh_tris[(usize)i * ECS_LOD_LEVELS + l] * cnt;
                            }
                        }
                    }
                    E->draws_sum += E->draws;
                } else
                for (u32 i = 0; i < scene.mesh_count; i++) {
                    u32 cnt = 0;
                    for (u32 k = 0; k < instance_count; k++) {
                        if (inst_mesh_idx[k] != i) continue;
                        memcpy(instance_draw + (usize)cnt * 32, instance_data + (usize)k * 32, 128);
                        cnt++;
                    }
                    if (cnt == 0) continue;
                    rhi_cmd_update_buffer(cmd, inst_slot, 0u, instance_draw, cnt * 128u);
                    /* Metal suspends the render encoder for the upload blit;
                     * restore this draw's pipeline before binding its material
                     * and vertex data into the resumed pass. */
                    rhi_cmd_bind_pipeline(cmd, inst_clustered ? render.clustered_inst_pipeline :
                        (wireframe_mode && rhi_handle_valid(render.wire_instanced_pipeline) ?
                         render.wire_instanced_pipeline : render.instanced_pipeline));
                    Mesh *m = &scene.meshes[i];
                    Material *mat = (m->material_idx < scene.material_count) ? &scene.materials[m->material_idx] : NULL;
                    if (inst_clustered) {
                        clustered_bind_material(cmd, &render, &render.cli, mat, &scene);
                    } else {
                    bind_material(cmd, &render, mat, &scene);
                    rhi_cmd_bind_texel_buffers(cmd, inst_slot, inst_slot);
                    }
                    rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                    if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                        rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                        rhi_cmd_draw_indexed(cmd, m->index_count, cnt);
                    } else {
                        rhi_cmd_draw(cmd, 3, cnt);
                    }
                    draw_calls++; tri_count += (m->index_count / 3) * cnt;
                }
                /* R438: instanced entity draw suppresses the identity fallback. */
                drew_any = true;
            }
            /* instance_data is persistent — no free here */
        } else if (scene.mesh_count > 0) {
            /* R596: clustered mode covers the per-entity fallback (instanced
             * pipeline invalid, or BREAK_FORCE_PER_ENTITY diagnostics) with
             * the STATIC clustered variant — per-draw model via cl_loc_model
             * and clustered_bind_material per entity; the blinn pipeline
             * bound above stays untouched for the non-clustered case. */
            const bool pe_clustered = fwd_clustered &&
                                      rhi_handle_valid(render.clustered_pipeline);
            if (pe_clustered) {
                Vec3 fog_pe = vec3(bg_r, bg_g, bg_b);
                forward_clustered_bind_frame(cmd, &render,
                                             render.clustered_pipeline, &render.cl,
                                             &lights, &view, &proj, &prev_view_proj,
                                             &camera.position, &ambient_col,
                                             camera.near_plane, camera.far_plane,
                                             fog_enabled, fog_near, fog_far,
                                             &fog_pe, underwater, rw, rh, shadow_bias);
            }
            ComponentType mesh_query_types[] = { COMP_TRANSFORM, COMP_MESH_REF };
            Query *mq = world_query_cached(world, mesh_query_types, 2);

            if (mq && mq->match_count > 0) {
                for (u32 mi = 0; mi < mq->match_count; mi++) {
                    Archetype *a = mq->matching[mi];
                    /* Find column indices for direct chunk access */
                    u32 transform_col = UINT32_MAX, meshref_col = UINT32_MAX;
                    for (u32 ki = 0; ki < a->key.count; ki++) {
                        if (a->key.ids[ki] == COMP_TRANSFORM) transform_col = ki;
                        if (a->key.ids[ki] == COMP_MESH_REF)  meshref_col = ki;
                    }
                    if (transform_col == UINT32_MAX || meshref_col == UINT32_MAX) continue;
                    u32 t_off = a->offsets[transform_col];
                    u32 m_off = a->offsets[meshref_col];
                    Chunk *c = a->chunks;
                    while (c) {
                        for (u32 ci = 0; ci < c->count; ci++) {
                            CTransform *et = (CTransform *)((u8 *)c + t_off + ci * sizeof(CTransform));
                            CMeshRef   *em = (CMeshRef *)((u8 *)c + m_off + ci * sizeof(CMeshRef));

                            Vec3 epos2 = {{ et->pos[0], et->pos[1], et->pos[2] }};
                            if (!frustum_test_sphere(&frustum, epos2, 1.0f)) continue;

                            u32 mesh_idx = em->mesh_index;
                            if (mesh_idx >= scene.mesh_count) mesh_idx = 0;
                            Mesh *m = &scene.meshes[mesh_idx];

                            Mat4 model = frame_identity;
                            model.e[3][0] = et->pos[0];
                            model.e[3][1] = et->pos[1];
                            model.e[3][2] = et->pos[2];
                            rhi_cmd_set_uniform_mat4(cmd, pe_clustered ? render.cl.cl_loc_model : render.loc_model, &model.e[0][0]);

                            Material *mat = (m->material_idx < scene.material_count) ? &scene.materials[m->material_idx] : NULL;
                            if (pe_clustered) {
                                clustered_bind_material(cmd, &render, &render.cl, mat, &scene);
                            } else {
                                bind_material(cmd, &render, mat, &scene);
                            }

                            rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                            if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                                rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                                rhi_cmd_draw_indexed(cmd, m->index_count, 1);
                            } else {
                                rhi_cmd_draw(cmd, 3, 1);
                            }
                            draw_calls++; tri_count += m->index_count > 0 ? m->index_count / 3 : 1;
                            drew_any = true;
                        }
                        c = c->next;
                    }
                }
            }
            /* cached query — no query_done() needed */

            if (selected_entity_count > 0 && selected_entity_id > 0 && scene.mesh_count > 0) {
                /* R596: the selected-entity highlight is a blinn-era debug
                 * draw (loc_albedo solid tint has no clustered equivalent) —
                 * after a clustered per-entity loop the blinn frame state
                 * must be re-emitted for it. */
                if (pe_clustered) {
                    rhi_cmd_bind_pipeline(cmd, active_pipeline);
                    rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &view.e[0][0]);
                    rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &proj.e[0][0]);
                    rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, sun_dir_vec.e[0], sun_dir_vec.e[1], sun_dir_vec.e[2]);
                    rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, sun_color.e[0], sun_color.e[1], sun_color.e[2]);
                    rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, ambient_col.e[0], ambient_col.e[1], ambient_col.e[2]);
                    forward_temporal_ubo_write(render.device, render.forward_temporal_ubo,
                                               &camera.position, &prev_view_proj);
                    rhi_cmd_bind_uniform_buffer(cmd, render.forward_temporal_ubo,
                                                render.temporal_ubo_binding);
                }
                Entity se = world->entities[selected_entity_id];
                CTransform *st = world_get_component(world, se, COMP_TRANSFORM);
                CMeshRef   *sm = world_get_component(world, se, COMP_MESH_REF);
                if (st && sm) {
                    u32 mesh_idx = sm->mesh_index;
                    if (mesh_idx >= scene.mesh_count) mesh_idx = 0;
                    Mesh *m = &scene.meshes[mesh_idx];
                    Mat4 model = frame_identity;
                    model.e[3][0] = st->pos[0];
                    model.e[3][1] = st->pos[1];
                    model.e[3][2] = st->pos[2];
                    if (wireframe_mode && rhi_handle_valid(render.wire_pipeline)) {
                        rhi_cmd_bind_pipeline(cmd, render.wire_pipeline);
                    }
                    rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &model.e[0][0]);
                    {
                        static const Vec3 hl_colors[] = {
                            {.e={1.0f,1.0f,0.0f}}, {.e={1.0f,0.3f,0.3f}}, {.e={0.3f,1.0f,0.3f}},
                            {.e={0.3f,0.8f,1.0f}}, {.e={1.0f,0.5f,1.0f}}, {.e={1.0f,0.6f,0.2f}},
                            {.e={0.5f,0.5f,1.0f}}, {.e={0.2f,1.0f,0.8f}}
                        };
                        u32 ci = selected_entity_idx % 8;
                        Vec3 hc = hl_colors[ci];
                        rhi_cmd_set_uniform_vec3(cmd, render.loc_albedo, hc.e[0], hc.e[1], hc.e[2]);
                    }
                    rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                    if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                        rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                        rhi_cmd_draw_indexed(cmd, m->index_count, 1);
                    } else {
                        rhi_cmd_draw(cmd, 3, 1);
                    }
                    draw_calls++;
                }
            }

            if (gravity_well) {
                for (u32 gi = 0; gi < physics->count; gi++) {
                    if (physics->bodies[gi].is_static) continue;
                    Vec3 gp = physics->bodies[gi].position;
                    Vec3 gd = vec3_sub(camera.position, gp);
                    /* R51: fast_rsqrt replaces sqrtf + division in gravity loop. */
                    f32 gd2 = gd.e[0]*gd.e[0] + gd.e[1]*gd.e[1] + gd.e[2]*gd.e[2];
                    if (gd2 < 0.25f) continue;  /* 0.5^2 */
                    f32 inv_gdist = fast_rsqrt(gd2);
                    f32 gdist = gd2 * inv_gdist;
                    f32 gforce = 20.0f / (1.0f + gdist);
                    f32 scale = inv_gdist * gforce * (f32)engine.delta_time;
                    physics->bodies[gi].velocity.e[0] += gd.e[0] * scale;
                    physics->bodies[gi].velocity.e[1] += gd.e[1] * scale;
                    physics->bodies[gi].velocity.e[2] += gd.e[2] * scale;
                }
            }
        }

        /* R438: static glTF scene draw decoupled from ECS entity draws — was
         * mutually exclusive (`!drew_any` here + the whole block living in the
         * `else if` fallback of the instanced-pipeline branch above), a
         * skeleton leftover from initial commit 43359af that predates the mega
         * path. With the instanced pipeline valid and the 10 physics cubes
         * always in-frustum, the forward mega/scene path never ran (test.glb
         * only rendered in the shadow pass). Now overlaid after instanced /
         * per-entity drawing: mega first, CPU batch cull fallback — same
         * internal semantics as before, just no longer gated. */
        /* R589: clustered mode — bind pbr_clustered + emit the per-frame
         * uniform set before any static-pass draw (the blinn-family ECS /
         * instanced draws above left their own pipeline bound). */
        if (fwd_clustered) {
            Vec3 fog_col = vec3(bg_r, bg_g, bg_b);
            forward_clustered_bind_frame(cmd, &render, render.clustered_pipeline, &render.cl, &lights, &view, &proj,
                                         &prev_view_proj,
                                         &camera.position, &ambient_col,
                                         camera.near_plane, camera.far_plane,
                                         fog_enabled, fog_near, fog_far,
                                         &fog_col, underwater, rw, rh, shadow_bias);
        }
        if (scene.node_count > 0) {
                /* R441: snapshot for the forward mega execute-delta log. */
                u32 fwd_exec_before = indirect_draw_debug_execute_count();

                if (mega_buf.valid && gpu_indirect_enabled && mega_buf.mat_group_count > 0) {
                    g_fwd_mega_taken++;  /* R438: observability — see per-frame log near R437 compact count */
                    rhi_cmd_set_uniform_mat4(cmd, fwd_clustered ? render.cl.cl_loc_model : render.loc_model, &frame_identity.e[0][0]);
                    rhi_cmd_bind_vertex_buffer(cmd, mega_buf.vbo, 0);
                    rhi_cmd_bind_index_buffer(cmd, mega_buf.ibo, 0, true);

                    /* R441: material-array single-execute path (1 bind + 1
                     * execute for the whole pass). Ready only when the bake
                     * built the array + ungrouped system. Wireframe debug mode
                     * keeps the R437 path (the arr pipeline is solid-fill). */
                    bool mat_arr = mat_indirect_enabled && !wireframe_mode &&
                                   mega_buf.array_system_ready &&
                                   mega_buf.mats.ready && rhi_handle_valid(render.arr_pipeline);
                    if (mega_use_unified_vis(false) &&
                        mega_unified_vis_flags(&gpucull_sys, cmd, &curr_view_proj.e[0][0],
                                               mega_buf.draw_cmd_count, &occ_sys, g_draw_vis)) {
                        mega_lod_fold_vis(&mega_buf, g_draw_vis);
                        /* g_draw_vis is bake-ordered — the array system consumes
                         * it directly; the grouped path re-sorts internally. */
                        /* R592: clustered array path — emit the frame state
                         * for the CLUSTERED_ARR variant before the call (the
                         * function's internal compact does not disturb
                         * already-bound graphics descriptor/UBO/texel state
                         * on either backend). */
                        const bool arr_clustered = fwd_clustered &&
                                                   rhi_handle_valid(render.clustered_arr_pipeline);
                        u32 mc;
                        if (mat_arr) {
                            if (arr_clustered) {
                                Vec3 fog_ca = vec3(bg_r, bg_g, bg_b);
                                forward_clustered_bind_frame(cmd, &render,
                                                             render.clustered_arr_pipeline, &render.car,
                                                             &lights, &view, &proj, &prev_view_proj,
                                                             &camera.position, &ambient_col,
                                                             camera.near_plane, camera.far_plane,
                                                             fog_enabled, fog_near, fog_far,
                                                             &fog_ca, underwater, rw, rh, shadow_bias);
                            }
                            mc = mega_mat_arrays_draw(cmd, &render, &mega_buf, g_draw_vis,
                                                      &view, &proj, &sun_dir_vec, &sun_color,
                                                      &ambient_col, &camera.position,
                                                      &prev_view_proj, arr_clustered);
                        } else {
                            mc = mega_mat_groups_draw(cmd, &render, &scene,
                                                      &mega_buf, g_draw_vis,
                                                      fwd_static_pipeline,
                                                      fwd_clustered ? &lights : NULL);
                        }
                        draw_calls += mc;
                        draw_bench_add(mc, draw_bench_enabled ? mega_count_visible_draws(&mega_buf, g_draw_vis) : 0u);
                        draw_bench_mark_unified();
                    } else {
                    /* Pre-compute per-node visibility (frustum + LOD) — parallel */
                    {
                        u32 nc = scene.node_count < 16384 ? scene.node_count : 16384;
                        memset(g_node_vis, 0, nc);
                        u32 wc = task_worker_count(tasks);
                        if (wc < 1) wc = 1;
                        if (wc > 8) wc = 8; /* R433: vctxs[8] upper bound */
                        u32 chunk = (nc + wc - 1) / wc;
                        static VisTaskCtx vctxs[8];
                        for (u32 wi = 0; wi < wc; wi++) {
                            vctxs[wi].node_vis = g_node_vis;
                            vctxs[wi].spheres  = mega_buf.node_spheres;
                            vctxs[wi].start    = wi * chunk;
                            vctxs[wi].end      = (wi + 1) * chunk;
                            if (vctxs[wi].end > nc) vctxs[wi].end = nc;
                            vctxs[wi].frustum  = frustum;
                            vctxs[wi].cam_pos  = camera.position;
                            vctxs[wi].lod      = &lod_sys;
                            task_submit(tasks, vis_task_fn, &vctxs[wi]);
                        }
                        task_wait(tasks);
                    }

                    if (mat_arr) {
                        /* R441: bake-ordered per-cmd flags (node vis + Hi-Z occ). */
                        u32 total = mega_buf.draw_cmd_count;
                        for (u32 ci = 0; ci < total; ci++) {
                            u32 ni = mega_buf.cmd_node_index[ci];
                            /* R155: Guard against ni >= 16384 — g_node_vis is [16384]. */
                            g_draw_vis[ci] = (ni < 16384) ? g_node_vis[ni] : 1;
                            if (!node_occ_visible(ni)) g_draw_vis[ci] = 0;
                            if (!mega_cmd_selected(&mega_buf, ci)) g_draw_vis[ci] = 0;
                        }
                        /* R592: clustered array path — frame-state emission
                         * before the call (same reasoning as the unified
                         * branch above). */
                        const bool arr_clustered = fwd_clustered &&
                                                   rhi_handle_valid(render.clustered_arr_pipeline);
                        if (arr_clustered) {
                            Vec3 fog_ca2 = vec3(bg_r, bg_g, bg_b);
                            forward_clustered_bind_frame(cmd, &render,
                                                         render.clustered_arr_pipeline, &render.car,
                                                         &lights, &view, &proj, &prev_view_proj,
                                                         &camera.position, &ambient_col,
                                                         camera.near_plane, camera.far_plane,
                                                         fog_enabled, fog_near, fog_far,
                                                         &fog_ca2, underwater, rw, rh, shadow_bias);
                        }
                        u32 mc = mega_mat_arrays_draw(cmd, &render, &mega_buf, g_draw_vis,
                                                      &view, &proj, &sun_dir_vec, &sun_color,
                                                      &ambient_col, &camera.position,
                                                      &prev_view_proj, arr_clustered);
                        draw_calls += mc;
                        draw_bench_add(mc,
                                       draw_bench_enabled ? mega_count_visible_node_vis(&mega_buf, g_node_vis) : 0u);
                        draw_bench_mark_legacy();
                    } else {
                    /* R437: ONE merged compact for all groups (was G per-group
                     * compacts batched under R76-3's single barrier). */
                    if (mega_buf.group_system_ready) {
                        u32 total = mega_buf.group_cmd_offsets[mega_buf.mat_group_count];
                        for (u32 ci = 0; ci < total; ci++) {
                            u32 ni = mega_buf.cmd_node_index[mega_buf.group_cmd_list[ci]];
                            /* R155: Guard against ni >= 16384 — g_node_vis is [16384]. */
                            g_vis_flags[ci] = (ni < 16384) ? g_node_vis[ni] : 1;
                            if (!node_occ_visible(ni)) g_vis_flags[ci] = 0;
                            if (!mega_cmd_selected(&mega_buf, mega_buf.group_cmd_list[ci])) g_vis_flags[ci] = 0;
                        }
                        indirect_draw_upload_visibility(&mega_buf.group_system, render.device, g_vis_flags, total);
                        indirect_draw_compact_no_barrier(&mega_buf.group_system, render.device, cmd);
                    }
                    rhi_cmd_memory_barrier(cmd);
                    /* R234-A: restore graphics pipeline after compact compute.
                     * R589: clustered mode re-emits the full frame state (the
                     * helper rebinds pipeline + light-grid texel buffers). */
                    if (fwd_clustered) {
                        Vec3 fog_col2 = vec3(bg_r, bg_g, bg_b);
                        forward_clustered_bind_frame(cmd, &render, render.clustered_pipeline, &render.cl, &lights, &view, &proj,
                                                     &prev_view_proj,
                                                     &camera.position, &ambient_col,
                                                     camera.near_plane, camera.far_plane,
                                                     fog_enabled, fog_near, fog_far,
                                                     &fog_col2, underwater, rw, rh, shadow_bias);
                    } else if (rhi_handle_valid(active_pipeline)) {
                        rhi_cmd_bind_pipeline(cmd, active_pipeline);
                    }
                    for (u32 g = 0; g < mega_buf.mat_group_count; g++) {
                        u32 mat_idx = mega_buf.mat_indices[g];
                        Material *mat = (mat_idx < scene.material_count) ? &scene.materials[mat_idx] : NULL;
                        if (fwd_clustered) clustered_bind_material(cmd, &render, &render.cl, mat, &scene);
                        else               bind_material(cmd, &render, mat, &scene);
                        if (mega_buf.group_system_ready)
                            indirect_draw_execute_group(&mega_buf.group_system, render.device, g);
                        draw_calls++;
                    }
                    draw_bench_add(mega_buf.mat_group_count,
                                   draw_bench_enabled ? mega_count_visible_node_vis(&mega_buf, g_node_vis) : 0u);
                    draw_bench_mark_legacy();
                    }
                    }
                } else {
                /* Batch frustum cull: build world AABBs, cull in one pass */
                u32 cull_node_count = 0;
                u32 *cull_node_map = cull_node_map_buf;
                CullAABB *cull_aabbs = cull_aabbs_buf;
                u32 *cull_visible = cull_visible_buf;

                for (u32 ni = 0; ni < scene.node_count; ni++) {
                    SceneNode *node = &scene.nodes[ni];
                    if (!node->has_mesh || node->skinned) continue;
                    if (node->mesh_index >= scene.mesh_count) continue;
                    /* R152: Prevent cull buffer overflow — CULL_BUF_CAP is 16384.
                     * A scene with more mesh nodes would overflow cull_aabbs/cull_node_map. */
                    if (cull_node_count >= CULL_BUF_CAP) break;

                    Mesh *m = &scene.meshes[node->mesh_index];
                    Vec3 wmin = vec3(1e30f, 1e30f, 1e30f), wmax = vec3(-1e30f, -1e30f, -1e30f);
                    for (int ci = 0; ci < 8; ci++) {
                        f32 lx = (ci & 1) ? m->aabb_max.e[0] : m->aabb_min.e[0];
                        f32 ly = (ci & 2) ? m->aabb_max.e[1] : m->aabb_min.e[1];
                        f32 lz = (ci & 4) ? m->aabb_max.e[2] : m->aabb_min.e[2];
                        f32 wx = node->world_transform.e[0][0]*lx + node->world_transform.e[1][0]*ly + node->world_transform.e[2][0]*lz + node->world_transform.e[3][0];
                        f32 wy = node->world_transform.e[0][1]*lx + node->world_transform.e[1][1]*ly + node->world_transform.e[2][1]*lz + node->world_transform.e[3][1];
                        f32 wz = node->world_transform.e[0][2]*lx + node->world_transform.e[1][2]*ly + node->world_transform.e[2][2]*lz + node->world_transform.e[3][2];
                        if (wx < wmin.e[0]) { wmin.e[0] = wx; } else if (wx > wmax.e[0]) { wmax.e[0] = wx; }
                        if (wy < wmin.e[1]) { wmin.e[1] = wy; } else if (wy > wmax.e[1]) { wmax.e[1] = wy; }
                        if (wz < wmin.e[2]) { wmin.e[2] = wz; } else if (wz > wmax.e[2]) { wmax.e[2] = wz; }
                    }
                    cull_aabbs[cull_node_count].min = wmin;
                    cull_aabbs[cull_node_count].max = wmax;
                    cull_node_map[cull_node_count] = ni;
                    cull_node_count++;
                }

                u32 visible_count = frustum_cull_batch(&frustum, cull_aabbs, cull_node_count, cull_visible);
                culled_count += cull_node_count - visible_count;

                /* Render only visible nodes (with LOD distance culling) */
                for (u32 vi = 0; vi < visible_count; vi++) {
                    u32 ni = cull_node_map[cull_visible[vi]];
                    if (!node_occ_visible(ni)) {
                        culled_count++;
                        continue;
                    }
                    SceneNode *node = &scene.nodes[ni];
                    Mesh *m = &scene.meshes[node->mesh_index];

                    /* LOD distance culling: skip objects beyond 2x the LOD threshold */
                    if (lod_sys.count > 0 && ni < LOD_MAX_GROUPS) {
                        Vec3 obj_center = {{ node->world_transform.e[3][0],
                                            node->world_transform.e[3][1],
                                            node->world_transform.e[3][2] }};
                        u32 lod_level = lod_select(&lod_sys, ni, obj_center, camera.position, camera.fov);
                        u32 grp_idx = lod_sys.entity_to_group[ni];
                        f32 cull_dist = lod_sys.groups[grp_idx].thresholds[0] * 2.0f;
                        f32 dx = obj_center.e[0] - camera.position.e[0];
                        f32 dy = obj_center.e[1] - camera.position.e[1];
                        f32 dz = obj_center.e[2] - camera.position.e[2];
                        if (dx*dx + dy*dy + dz*dz > cull_dist * cull_dist) {
                            culled_count++;
                            continue;
                        }
                        (void)lod_level;
                    }

                    rhi_cmd_set_uniform_mat4(cmd, fwd_clustered ? render.cl.cl_loc_model : render.loc_model, &node->world_transform.e[0][0]);

                    Material *mat = (m->material_idx < scene.material_count) ? &scene.materials[m->material_idx] : NULL;
                    if (fwd_clustered) clustered_bind_material(cmd, &render, &render.cl, mat, &scene);
                    else               bind_material(cmd, &render, mat, &scene);

                    rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                    if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                        rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                        rhi_cmd_draw_indexed(cmd, m->index_count, 1);
                    } else {
                        rhi_cmd_draw(cmd, 3, 1);
                    }
                    draw_calls++; tri_count += m->index_count > 0 ? m->index_count / 3 : 1;
                }

                /* cull buffers are persistent — no free needed */
                }
        /* R441: forward mega execute delta (shadow/point-shadow executes are
         * recorded earlier in the frame and excluded by the snapshot above). */
        g_fwd_exec_draws = indirect_draw_debug_execute_count() - fwd_exec_before;
        /* R438: node_count==0 now explicit (was implied by the old gate). */
        } else if (!drew_any && scene.node_count == 0) {                for (u32 i = 0; i < scene.mesh_count; i++) {
                    Mesh *m = &scene.meshes[i];
                    rhi_cmd_set_uniform_mat4(cmd, fwd_clustered ? render.cl.cl_loc_model : render.loc_model, &frame_identity.e[0][0]);

                    Material *mat = (m->material_idx < scene.material_count) ? &scene.materials[m->material_idx] : NULL;
                    if (fwd_clustered) clustered_bind_material(cmd, &render, &render.cl, mat, &scene);
                    else               bind_material(cmd, &render, mat, &scene);

                    rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                    if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                        rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                        rhi_cmd_draw_indexed(cmd, m->index_count, 1);
                    } else {
                        rhi_cmd_draw(cmd, 3, 1);
                    }
                    draw_calls++; tri_count += m->index_count > 0 ? m->index_count / 3 : 1;
            }
        }
        } /* end scene_fbo valid */
        } /* end forward path guard */


        /* R53-fix: Compute inv(VP) = inv(V) * inv(P) analytically.
         * (AB)^{-1} = B^{-1}A^{-1}, so (V*P)^{-1} = P^{-1}*V^{-1}.
         * R438: canonical column-major convention — mat4_mul(A,B) = A*B, so
         * (P*V)^{-1} = V^{-1}*P^{-1} → mat4_mul(iv, frame_inv_proj).
         * frame_inv_proj already includes TAA jitter / screen shake (R47+R53-fix above).
         * inv(V) uses cached trig + adjusted eye for third-person.
         * Falls back to generic inverse for top-down (completely different view matrix). */
        Mat4 frame_inv_vp;
        /* R446: jitter-free twin for post-TAA reprojection (see proj_unjit).
         * Uses the same analytic inverse path as frame_inv_vp. */
        Mat4 frame_inv_vp_unjit;
        if (top_down_view) {
            frame_inv_vp = mat4_inverse(curr_view_proj);
            frame_inv_vp_unjit = mat4_inverse(curr_view_proj_unjit);
        } else {
            f32 tp = third_person ? third_person_dist : 0.0f;
            /* R60-fix: Use camera_inv_view + adjust eye for third-person offset.
             * camera_inv_view gives [R^T | eye]; subtract fwd*tp for third-person.
             * R438: canonical column-major — eye lives in e[3][0..2]. */
            Mat4 iv = camera_inv_view(&camera);
            if (third_person) {
                iv.e[3][0] -= cam_fwd.e[0] * tp;
                iv.e[3][1] -= cam_fwd.e[1] * tp;
                iv.e[3][2] -= cam_fwd.e[2] * tp;
            }
            frame_inv_vp = mat4_mul(iv, frame_inv_proj);
            frame_inv_vp_unjit = mat4_mul(iv, frame_inv_proj_unjit);
        }

        /* ---- Deferred rendering path (RenderPath branch) ----
         * When active, runs G-Buffer geometry pass + deferred lighting
         * instead of the forward scene pass. */
        if (render.render_path == RENDER_PATH_DEFERRED && render.deferred.initialized) {
            DeferredSystem *dsys = &render.deferred;

            /* G-Buffer pass: render scene geometry into MRT attachments. */
            deferred_begin_gbuffer(dsys, render.device, cmd);

            /* Upload view/proj once per frame using cached locations. */
            gbuffer_upload_camera(cmd, dsys, &view, &proj, &prev_view_proj);

            /* R560: skinned geometry -- procedural arm and glTF skinned
             * primitives write the same four G-Buffer attachments with the
             * 64B skinned vertex layout and per-skeleton velocity. The joint
             * texel buffer holds current pose at offset 0 and previous pose
             * at 512 Mat4s (skeleton_upload runs above the forward guard, so
             * this pose pair is fresh in both render paths). Skinned nodes
             * are excluded from the mega/static passes, so no double draw. */
            if (rhi_handle_valid(dsys->gbuffer_skinned_pipeline)) {
                rhi_cmd_bind_pipeline(cmd, dsys->gbuffer_skinned_pipeline);
                if (dsys->_loc_gbuf_skinned_view >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_skinned_view, &view.e[0][0]);
                if (dsys->_loc_gbuf_skinned_proj >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_skinned_proj, &proj.e[0][0]);
                if (dsys->_loc_gbuf_skinned_prev_mvp >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_skinned_prev_mvp, &prev_view_proj.e[0][0]);
                if (dsys->_loc_gbuf_skinned_model >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_skinned_model, &frame_identity.e[0][0]);
                if (dsys->_loc_gbuf_skinned_vp >= 0) { /* R649: D3D12 sidecar */
                    Mat4 gvp = mat4_mul(proj, view);
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_skinned_vp, &gvp.e[0][0]);
                }

                if (scene.skinned_mesh_count > 0) {
                    for (u32 si = 0; si < scene.skinned_mesh_count; si++) {
                        SkinnedMesh *sm = &scene.skinned_meshes[si];
                        Material *mat = (sm->material_idx < scene.material_count) ? &scene.materials[sm->material_idx] : NULL;
                        gbuffer_bind_material(cmd, &render, mat, &scene); /* R580 */
                        rhi_cmd_bind_texel_buffers(cmd, skeleton_joint_slot(&render.skeleton), skeleton_joint_slot(&render.skeleton));
                        rhi_cmd_bind_vertex_buffer(cmd, sm->vertex_buf, 0);
                        u32 sk_tris = 1u;
                        if (sm->index_count > 0 && rhi_handle_valid(sm->index_buf)) {
                            sk_tris = skin_lod_draw(cmd, &g_skin_lod, scene.skinned_mesh_count, si, sm);
                        } else {
                            rhi_cmd_draw(cmd, 3, 1);
                        }
                        draw_calls++; tri_count += sk_tris;
                    }
                } else if (rhi_handle_valid(render.skinned_vbo) && render.skeleton.joint_count >= 4u) {
                    /* R445: the procedural arm geometry references joints 0-3 --
                     * skip it if a glTF with fewer joints overrode the skeleton
                     * (joint index 3 would read past the uploaded pose set). */
                    gbuffer_bind_material(cmd, &render, NULL, &scene); /* R580 */
                    rhi_cmd_bind_texel_buffers(cmd, skeleton_joint_slot(&render.skeleton), skeleton_joint_slot(&render.skeleton));
                    rhi_cmd_bind_vertex_buffer(cmd, render.skinned_vbo, 0);
                    rhi_cmd_bind_index_buffer(cmd, render.skinned_ibo, 0, true);
                    rhi_cmd_draw_indexed(cmd, render.skinned_index_count, 1);
                    draw_calls++; tri_count += render.skinned_index_count / 3;
                }
            }

            /* R560: restore the ordinary G-Buffer pipeline after skinned
             * draws. The skinned variant owns the 64B skinned vertex layout
             * and a joint texel buffer; leaving it bound would make terrain
             * (and any later geometry) read the wrong vertex contract. */
            if (rhi_handle_valid(dsys->gbuffer_pipeline)) {
                rhi_cmd_bind_pipeline(cmd, dsys->gbuffer_pipeline);
                /* R649: and re-upload the camera. GL keeps program uniforms
                 * and VK keeps push constants across this re-bind, but a
                 * D3D12 root-signature change drops every root constant, so
                 * terrain and the mesh draws below would run with whatever
                 * the skinned draws left in u_vp / u_prev_mvp. Latent until
                 * the D3D12 skinned pipeline existed. */
                if (rhi_handle_valid(dsys->gbuffer_skinned_pipeline))
                    gbuffer_upload_camera(cmd, dsys, &view, &proj, &prev_view_proj);
            }

            /* Render terrain. */
            if (!model_view && rhi_handle_valid(terrain.vbo)) {
                gbuffer_bind_material(cmd, &render, NULL, &scene); /* R580 */
                if (dsys->_loc_gbuf_model >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_model, &frame_identity.e[0][0]);
                rhi_cmd_bind_vertex_buffer(cmd, terrain.vbo, 0);
                rhi_cmd_bind_index_buffer(cmd, terrain.ibo, 0, true);
                rhi_cmd_draw_indexed(cmd, terrain.index_count, 1);
            }

            /* Render scene nodes (cached model location, no per-object hash lookup). */
            if (mega_buf.valid && gpu_indirect_enabled && mega_buf.mat_group_count > 0) {
                /* Per-material batched indirect draw: one draw call per material group */
                rhi_cmd_bind_vertex_buffer(cmd, mega_buf.vbo, 0);
                rhi_cmd_bind_index_buffer(cmd, mega_buf.ibo, 0, true);
                if (dsys->_loc_gbuf_model >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_model, &frame_identity.e[0][0]);

                /* R442: deferred material-array single-execute path — the
                 * G-Buffer counterpart of the R441 forward branch (1 compact +
                 * 1 bind + 1 execute for the whole pass). Requires the bake to
                 * have built the array set + ungrouped system and deferred to
                 * have the gbuffer_arr pipeline; otherwise the R437 per-group
                 * loop below runs unchanged. */
                bool def_mat_arr = mat_indirect_enabled &&
                                   mega_buf.array_system_ready &&
                                   mega_buf.mats.ready &&
                                   rhi_handle_valid(dsys->gbuffer_arr_pipeline);
                /* R442: snapshot for the deferred mega execute-delta log. */
                u32 def_exec_before = indirect_draw_debug_execute_count();

                /* Pre-compute per-node visibility using camera frustum + LOD — parallel */
                if (mega_use_unified_vis(true) &&
                    mega_unified_vis_flags(&gpucull_sys, cmd, &curr_view_proj.e[0][0],
                                           mega_buf.draw_cmd_count, &occ_sys, g_draw_vis)) {
                    mega_lod_fold_vis(&mega_buf, g_draw_vis);
                    /* g_draw_vis is bake-ordered — the array system consumes it
                     * directly; the grouped path re-sorts internally. */
                    u32 mc = def_mat_arr
                        ? mega_mat_arrays_draw_gbuffer(cmd, &render, dsys, &mega_buf,
                                                       g_draw_vis, &view, &proj,
                                                       &prev_view_proj)
                        : mega_mat_groups_draw(cmd, &render, &scene,
                                               &mega_buf, g_draw_vis,
                                               dsys->gbuffer_pipeline, NULL);
                    draw_calls += mc;
                    draw_bench_add(mc, draw_bench_enabled ? mega_count_visible_draws(&mega_buf, g_draw_vis) : 0u);
                    draw_bench_mark_unified();
                } else if (def_mat_arr) {
                /* R442: legacy-vis variant of the array path — bake-ordered
                 * per-cmd flags (node vis + Hi-Z occ), then 1 compact + 1 bind
                 * + 1 execute. Mirrors the R441 forward fallback branch. */
                {
                    u32 nc = scene.node_count < 16384 ? scene.node_count : 16384;
                    memset(g_node_vis, 0, nc);
                    Frustum gbuf_frustum = frame_frustum;
                    u32 wc = task_worker_count(tasks);
                    if (wc < 1) wc = 1;
                    if (wc > 8) wc = 8; /* R433: vctxs[8] upper bound */
                    u32 chunk = (nc + wc - 1) / wc;
                    static VisTaskCtx vctxs[8];
                    for (u32 wi = 0; wi < wc; wi++) {
                        vctxs[wi].node_vis = g_node_vis;
                        vctxs[wi].spheres  = mega_buf.node_spheres;
                        vctxs[wi].start    = wi * chunk;
                        vctxs[wi].end      = (wi + 1) * chunk;
                        if (vctxs[wi].end > nc) vctxs[wi].end = nc;
                        vctxs[wi].frustum  = gbuf_frustum;
                        vctxs[wi].cam_pos  = camera.position;
                        vctxs[wi].lod      = &lod_sys;
                        task_submit(tasks, vis_task_fn, &vctxs[wi]);
                    }
                    task_wait(tasks);
                }

                /* R442: bake-ordered per-cmd flags (node vis + Hi-Z occ). */
                {
                    u32 total = mega_buf.draw_cmd_count;
                    for (u32 ci = 0; ci < total; ci++) {
                        u32 ni = mega_buf.cmd_node_index[ci];
                        /* R155: Guard against ni >= 16384 — g_node_vis is [16384]. */
                        g_draw_vis[ci] = (ni < 16384) ? g_node_vis[ni] : 1;
                        if (!node_occ_visible(ni)) g_draw_vis[ci] = 0;
                        if (!mega_cmd_selected(&mega_buf, ci)) g_draw_vis[ci] = 0;
                    }
                }
                {
                    u32 mc = mega_mat_arrays_draw_gbuffer(cmd, &render, dsys, &mega_buf,
                                                          g_draw_vis, &view, &proj,
                                                          &prev_view_proj);
                    draw_calls += mc;
                    draw_bench_add(mc,
                                   draw_bench_enabled ? mega_count_visible_node_vis(&mega_buf, g_node_vis) : 0u);
                    draw_bench_mark_legacy();
                }
                } else {
                {
                    u32 nc = scene.node_count < 16384 ? scene.node_count : 16384;
                    memset(g_node_vis, 0, nc);
                    Frustum gbuf_frustum = frame_frustum;
                    u32 wc = task_worker_count(tasks);
                    if (wc < 1) wc = 1;
                    if (wc > 8) wc = 8; /* R433: vctxs[8] upper bound */
                    u32 chunk = (nc + wc - 1) / wc;
                    static VisTaskCtx vctxs[8];
                    for (u32 wi = 0; wi < wc; wi++) {
                        vctxs[wi].node_vis = g_node_vis;
                        vctxs[wi].spheres  = mega_buf.node_spheres;
                        vctxs[wi].start    = wi * chunk;
                        vctxs[wi].end      = (wi + 1) * chunk;
                        if (vctxs[wi].end > nc) vctxs[wi].end = nc;
                        vctxs[wi].frustum  = gbuf_frustum;
                        vctxs[wi].cam_pos  = camera.position;
                        vctxs[wi].lod      = &lod_sys;
                        task_submit(tasks, vis_task_fn, &vctxs[wi]);
                    }
                    task_wait(tasks);
                }

                /* R437: ONE merged compact for all groups (was G per-group
                 * compacts batched under R76-3's single barrier). */
                if (mega_buf.group_system_ready) {
                    u32 total = mega_buf.group_cmd_offsets[mega_buf.mat_group_count];
                    /* R75-2: Use pre-built inverse index — O(N) total, not O(N×G). */
                    for (u32 ci = 0; ci < total; ci++) {
                        u32 ni = mega_buf.cmd_node_index[mega_buf.group_cmd_list[ci]];
                        /* R155: Guard against ni >= 16384 — g_node_vis is [16384]. */
                        g_vis_flags[ci] = (ni < 16384) ? g_node_vis[ni] : 1;
                        if (!node_occ_visible(ni)) g_vis_flags[ci] = 0;
                        if (!mega_cmd_selected(&mega_buf, mega_buf.group_cmd_list[ci])) g_vis_flags[ci] = 0;
                    }
                    indirect_draw_upload_visibility(&mega_buf.group_system, render.device, g_vis_flags, total);
                    indirect_draw_compact_no_barrier(&mega_buf.group_system, render.device, cmd);
                }
                rhi_cmd_memory_barrier(cmd);
                /* R234-A: restore gbuffer pipeline after compact compute. */
                if (rhi_handle_valid(dsys->gbuffer_pipeline))
                    rhi_cmd_bind_pipeline(cmd, dsys->gbuffer_pipeline);
                for (u32 g = 0; g < mega_buf.mat_group_count; g++) {
                    u32 mat_idx = mega_buf.mat_indices[g];
                    Material *mat = (mat_idx < scene.material_count) ? &scene.materials[mat_idx] : NULL;
                    gbuffer_bind_material(cmd, &render, mat, &scene); /* R580 */
                    if (mega_buf.group_system_ready)
                        indirect_draw_execute_group(&mega_buf.group_system, render.device, g);
                    draw_calls++;
                }
                draw_bench_add(mega_buf.mat_group_count,
                               draw_bench_enabled ? mega_count_visible_node_vis(&mega_buf, g_node_vis) : 0u);
                draw_bench_mark_legacy();
                }
                /* R442: deferred mega execute delta (the G-Buffer pass runs
                 * after the forward block's snapshot, so this isolates the
                 * deferred mega executes: 1 = array path, G = R437 loop). */
                g_def_exec_draws = indirect_draw_debug_execute_count() - def_exec_before;
            } else {
            for (u32 ni = 0; ni < scene.node_count; ni++) {
                SceneNode *node = &scene.nodes[ni];
                if (!node->has_mesh) continue;
                if (node->mesh_index >= scene.mesh_count) continue;
                Mesh *m = &scene.meshes[node->mesh_index];
                Material *mat = (node->material_idx < scene.material_count) ? &scene.materials[node->material_idx] : NULL;
                gbuffer_bind_material(cmd, &render, mat, &scene); /* R580 */
                if (dsys->_loc_gbuf_model >= 0)
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_model, &node->world_transform.e[0][0]);
                if (dsys->_loc_gbuf_prev_mvp >= 0) {
                    Mat4 previous_model = node->world_transform;
                    motion_history_get_pair(&node_motion_history, ni, 1u,
                                            &previous_model, NULL);
                    Mat4 previous_mvp = mat4_mul(prev_view_proj, previous_model);
                    rhi_cmd_set_uniform_mat4(cmd, dsys->_loc_gbuf_prev_mvp,
                                             &previous_mvp.e[0][0]);
                }
                rhi_cmd_bind_vertex_buffer(cmd, m->vertex_buf, 0);
                if (m->index_count > 0 && rhi_handle_valid(m->index_buf)) {
                    rhi_cmd_bind_index_buffer(cmd, m->index_buf, 0, true);
                    rhi_cmd_draw_indexed(cmd, m->index_count, 1);
                } else {
                    rhi_cmd_draw(cmd, 3, 1);
                }
            }
            }

            deferred_end_gbuffer(dsys, render.device, cmd);

            /* Deferred lighting pass: bind scene_fbo so output feeds post-processing. */
            if (rhi_handle_valid(scene_fbo.fb)) {
                rhi_offscreen_fbo_bind(cmd, &scene_fbo);
            }

            /* Camera data: [0..15] = inv_vp, [16..18] = camera_pos */
            f32 cam_uniform[25];
            memcpy(cam_uniform, &frame_inv_vp.e[0][0], 16 * sizeof(f32));
            cam_uniform[16] = camera.position.e[0];
            cam_uniform[17] = camera.position.e[1];
            cam_uniform[18] = camera.position.e[2];

            RHITexture shadow_tex = render.shadow_map.depth_tex;

            /* Cluster lights + cascade matrices for deferred lighting. */
            light_system_set_point_shadow_indices(&lights, &pt_shadows);
            /* R268 (CORRECTNESS): publish this frame's CSM cascade matrices to the
             * light data buffer (offset SHADOW_MATRIX_OFFSET) that deferred_light.frag's
             * shadow_test() reads via get_cascade_vp(). Without this,
             * light_system_upload*'s cascade_vp_src stayed NULL and it uploaded IDENTITY
             * matrices, so the deferred shadow test selected the cascade and computed the
             * shadow-map compare in a space unrelated to render.cascade_vp[] (the exact
             * matrices the CSM depth pass rendered the atlas with) — e.g. a world point
             * (0,0,-5) mapped to uv (0.5,0.5)/z=-2 and far points to uv>1 → whole regions
             * unshadowed or wrongly shadowed. The cascade_vp[] were computed earlier this
             * frame in the CSM depth pass; publish the same pointer before the upload. */
            light_system_set_cascade_vp(&lights, render.cascade_vp);
            /* R550-D: slice cluster depth by the camera near/far instead of
             * the historical hardcoded 0.1/100 (no-op while they match). */
            light_system_set_depth_range(&lights, camera.near_plane, camera.far_plane);
            if (lights.gpu_cull) {
                light_system_upload_lights(&lights);
                light_system_cull_gpu(&lights, cmd, &curr_view_proj.e[0][0], rw, rh);
            } else {
                light_system_cull(&lights, &view, &proj, rw, rh);
                light_system_upload(&lights);
            }

            deferred_set_lighting_target_size(dsys, rw, rh); /* R644: = cull size */
            deferred_lighting_pass(dsys, render.device, cmd,
                                   light_system_data_slot(&lights), light_system_grid_slot(&lights),
                                   lights.point_count, lights.dir_count,
                                   shadow_tex,
                                   render.ibl.brdf_lut,
                                   render.ibl.irradiance_map,
                                   render.ibl.prefilter_map,
                                   g_psc.count, g_psc.count > 0u ? g_psc.tex : NULL, g_psc.far_planes,
                                   0.1f, 100.0f, shadow_bias,
                                   &view.e[0][0], cam_uniform,
                                   render.ssao_tex);
        }

        profiler_pop();
        rhi_gpu_timer_end(gpu_forward_timer);
        rhi_gpu_timer_end(gpu_scene_timer);
        if (draw_bench_enabled) {
            f64 mega_gpu = rhi_gpu_timer_elapsed_ms(gpu_shadow_timer) +
                           rhi_gpu_timer_elapsed_ms(gpu_forward_timer) +
                           rhi_gpu_timer_elapsed_ms(gpu_scene_timer);
            draw_bench_sample_gpu(mega_gpu);
            draw_bench_record_frame((u32)engine.frame_count, mega_gpu);
        }
        /* R437: per-frame compact dispatch observability — the merged
         * per-material path must cost exactly 1 compact per executed pass
         * (was G per pass before the merge). */
        LOG_DEBUG("R437: compact dispatches this frame: %u (mat groups: %u)",
                  indirect_draw_debug_compact_count(), mega_buf.mat_group_count);
        indirect_draw_debug_reset_compact_count();
        /* R438: forward mega branch observability — must be >=1 per frame now
         * that the static scene draw is decoupled from ECS entity draws. */
        LOG_DEBUG("R438: forward mega branch taken this frame: %u", g_fwd_mega_taken);
        g_fwd_mega_taken = 0;
        /* R589: clustered forward emissions — 1 per frame when the mode is
         * active (plus 1 extra per legacy-branch compact rebind). */
        LOG_DEBUG("R589: forward clustered emissions this frame: %u", g_fwd_clustered_taken);
        g_fwd_clustered_taken = 0;
        /* R441: execute draws this frame — 1 when the material-array
         * single-execute path ran, mat_group_count for the R437 loop. */
        LOG_DEBUG("R441: execute draws this frame: %u (total indirect executes: %u)",
                  g_fwd_exec_draws, indirect_draw_debug_execute_count());
        g_fwd_exec_draws = 0;
        /* R442: deferred G-Buffer mega execute draws — 1 when the material-array
         * single-execute path ran, mat_group_count for the R437 loop. */
        LOG_DEBUG("R442: deferred gbuffer execute draws this frame: %u", g_def_exec_draws);
        g_def_exec_draws = 0;
        indirect_draw_debug_reset_execute_count();

        /* R236 (CORRECTNESS): On the deferred path scene_fbo.depth is never
         * written — the forward scene pass is skipped (guarded above) and the
         * deferred lighting pipeline sets depth_write_disable, so the real
         * geometry depth lives in the G-buffer (deferred.gbuf_depth). Route all
         * Hi-Z / post-fx depth reads through this selector. Forward path keeps
         * scene_fbo.depth_tex, so its behavior is byte-identical. */
        RHITexture scene_depth =
            (render.render_path == RENDER_PATH_DEFERRED && render.deferred.initialized &&
             rhi_handle_valid(render.deferred.gbuf_depth))
                ? render.deferred.gbuf_depth
                : (render.render_path == RENDER_PATH_FORWARD ? forward_scene.depth_tex : scene_fbo.depth_tex);

        /* GPU Occlusion Culling: generate Hi-Z pyramid from depth buffer,
         * then dispatch compute to determine per-object visibility.
         * Results are consumed next frame (pipelined readback). */
        if (occ_cull_enabled && occ_sys.enabled && rhi_handle_valid(scene_depth)) {
            occlusion_cull_generate_hi_z(&occ_sys, cmd, scene_depth);

            /* R82-2/R83-4: AABBs cached+uploaded at init — per-frame dispatch only.
             * R101: When all rendering paths use unified cull (mega-buffer valid +
             * unified forward enabled), the occlusion_cull_dispatch results are never
             * consumed — node_occ_visible() is not called because the CPU fallback
             * path is skipped.  Skip the dispatch to save 1 compute pass + barrier +
             * buffer copy per frame.  Hi-Z generation above still runs (unified_cull
             * samples it).  When unified is disabled or mega-buffer invalid, the CPU
             * fallback path needs occlusion results, so dispatch as before. */
            bool unified_all_active = mega_buf.valid && unified_forward_enabled;
            if (g_occ_aabbs_count > 0 && !unified_all_active) {
                occlusion_cull_dispatch(&occ_sys, cmd, &curr_view_proj, g_occ_aabbs_count);
            }
        }

        /* Transition the scene depth to a shader-readable layout once, before any
         * post-fx samples it (SSAO, volumetric, contact shadows, SSR/SSGI, DoF,
         * god rays, ...). The occlusion path already did this via Hi-Z above; do
         * it here otherwise so depth reads are correct regardless of which
         * effects are enabled (previously this relied on SSAO running). */
        bool occ_did_depth_read = occ_cull_enabled && occ_sys.enabled &&
                                  rhi_handle_valid(scene_depth);
        if (!occ_did_depth_read && rhi_handle_valid(scene_depth)) {
            rhi_cmd_transition_depth_to_read(cmd, scene_depth);
        }

        profiler_push("postfx");
        rhi_gpu_timer_begin(gpu_postfx_timer);

        if ((rhi_handle_valid(scene_fbo.fb) || rhi_handle_valid(forward_scene.fb)) && ssao.ready && ssao.radius > 0.0f) {
            ssao_apply(&ssao, cmd, scene_depth,
                       &proj.e[0][0], &frame_inv_proj.e[0][0], rw, rh);
            render.ssao_tex = ssao_get_texture(&ssao);
        }

        /* R550-A: frame-chain color.  Each enabled pass below self-composites
         * the incoming chain color into its own FBO (god_rays idiom) and the
         * chain tail advances to that FBO; TAA/AA below then consume the tail
         * instead of scene_fbo.color_tex directly.  Depth/velocity references
         * are untouched. */
        RHITexture scene_color = (render.render_path == RENDER_PATH_FORWARD)
                               ? forward_scene.color_tex[0] : scene_fbo.color_tex;

        if (contact_shadow.ready && rhi_handle_valid(scene_fbo.fb) && cs_enabled) {
            /* R208-A: Match GPU/mat4_vec4 (column-major M*v). R207 used the
             * transposed 3x3, so light dir disagreed with inv_proj view positions. */
            f32 cs_lx = view.e[0][0]*sun_dir_vec.e[0] + view.e[1][0]*sun_dir_vec.e[1] + view.e[2][0]*sun_dir_vec.e[2];
            f32 cs_ly = view.e[0][1]*sun_dir_vec.e[0] + view.e[1][1]*sun_dir_vec.e[1] + view.e[2][1]*sun_dir_vec.e[2];
            f32 cs_lz = view.e[0][2]*sun_dir_vec.e[0] + view.e[1][2]*sun_dir_vec.e[1] + view.e[2][2]*sun_dir_vec.e[2];
            contact_shadow_apply(&contact_shadow, cmd, scene_depth, scene_color,
                                 &frame_inv_proj.e[0][0], cs_lx, cs_ly, cs_lz, rw, rh);
            scene_color = contact_shadow.fbo.color_tex;
        }

        if (rhi_handle_valid(scene_fbo.fb) && vol.ready && vol_enabled) {
            f32 light_dir[] = { sun_dir_vec.e[0], sun_dir_vec.e[1], sun_dir_vec.e[2] };
            f32 light_color[] = { sun_color.e[0], sun_color.e[1], sun_color.e[2] };
            volumetric_apply(&vol, cmd, scene_depth, render.shadow_map.depth_tex,
                             scene_color,
                             &frame_inv_proj.e[0][0], &view.e[0][0], light_dir, light_color, rw, rh);
            scene_color = vol.vol_fbo.color_tex;
        }

        if (lens_flare.ready && rhi_handle_valid(scene_fbo.fb) && lf_enabled) {
            /* R551-E: pass the TO-SUN direction, matching god_rays (below) and
             * the skybox (R446). sun_dir_vec is the light TRAVEL direction;
             * passing it unnegated inverted the behind-camera test in
             * lens_flare_apply (flare fired only with the sun behind the
             * camera) and anchored the flare at the anti-sun point. */
            f32 ld[] = { -sun_dir_vec.e[0], -sun_dir_vec.e[1], -sun_dir_vec.e[2] };
            lens_flare_apply(&lens_flare, cmd, scene_depth, scene_color,
                             &view.e[0][0], &proj.e[0][0], ld,
                             sun_color.e[0], sun_color.e[1], sun_color.e[2], rw, rh);
            scene_color = lens_flare.lf_fbo.color_tex;
        }

        if (rhi_handle_valid(scene_fbo.fb) && ssr_sys.ready && ssr_enabled) {
            ssr_apply(&ssr_sys, cmd, scene_color, scene_depth,
                      &proj.e[0][0], &frame_inv_proj.e[0][0], &view.e[0][0], rw, rh);
            scene_color = ssr_sys.ssr_fbo.color_tex;
        }

        if (ssgi_sys.ready && rhi_handle_valid(scene_fbo.fb) && ssgi_enabled) {
            ssgi_apply(&ssgi_sys, cmd, scene_depth, scene_color,
                       &frame_inv_proj.e[0][0], &proj.e[0][0], rw, rh);
            scene_color = ssgi_get_texture(&ssgi_sys);
        }

        RHITexture taa_output = scene_color;
        RHITexture taa_velocity = RHI_HANDLE_NULL;
        if (render.render_path == RENDER_PATH_DEFERRED && render.deferred.initialized &&
            rhi_handle_valid(render.deferred.gbuf_velocity)) {
            taa_velocity = render.deferred.gbuf_velocity;
        } else if (render.render_path == RENDER_PATH_FORWARD &&
                   rhi_handle_valid(forward_scene.color_tex[1])) {
            taa_velocity = forward_scene.color_tex[1];
        }
        /* R446: track whether TAA actually resolved this frame — post-TAA
         * temporal passes (motion blur, TSR upscale) then reproject with the
         * jitter-free VP pair (see proj_unjit above). */
        bool taa_resolved = false;
        if (rhi_handle_valid(scene_fbo.fb) && taa_enabled && fxaa_enabled &&
            combined_aa.ready && combined_aa.use_combined) {
            combined_aa_apply(&combined_aa, cmd, scene_color, scene_depth,
                               taa_velocity, &curr_view_proj.e[0][0], &prev_view_proj.e[0][0],
                               &frame_inv_vp.e[0][0], rw, rh);
            taa_output = combined_aa_get_output(&combined_aa);
            taa_resolved = true;
        } else {
            if (rhi_handle_valid(scene_fbo.fb) && taa.ready && taa_enabled) {
                taa_resolve(&taa, cmd, scene_color, scene_depth, taa_velocity,
                            &curr_view_proj.e[0][0], &prev_view_proj.e[0][0],
                            &frame_inv_vp.e[0][0], rw, rh);
                taa_output = taa_get_output(&taa);
                taa_resolved = true;
            }

            if (fxaa_enabled && fxaa_sys.ready && rhi_handle_valid(scene_fbo.fb)) {
                fxaa_apply(&fxaa_sys, cmd, taa_output, rw, rh);
                taa_output = fxaa_get_texture(&fxaa_sys);
            }
        }

        if (sharpen_sys.ready && rhi_handle_valid(scene_fbo.fb) && sharpen_enabled) {
            sharpen_apply(&sharpen_sys, cmd, taa_output, 0.35f, rw, rh);
            taa_output = sharpen_sys.fbo.color_tex;
        }

        if (motion_blur.ready && rhi_handle_valid(scene_fbo.fb) && mb_enabled) {
            /* R205-B: Same inv(VP)+prev_vp contract as TAA / forward_velocity.
             * R446: MB blurs POST-TAA content — use the jitter-free pair once
             * TAA has resolved, or the alternating jitter delta is read as
             * camera motion and smeared back and forth every frame. */
            const f32 *mb_inv  = taa_resolved ? &frame_inv_vp_unjit.e[0][0]
                                              : &frame_inv_vp.e[0][0];
            const f32 *mb_prev = taa_resolved ? &prev_view_proj_unjit.e[0][0]
                                              : &prev_view_proj.e[0][0];
            motion_blur_apply(&motion_blur, cmd, taa_output, scene_depth, taa_velocity,
                              mb_inv, mb_prev, 1.0f, rw, rh);
            taa_output = motion_blur.fbo.color_tex;
        }

        RHITexture post_input = taa_output;
        if (rhi_handle_valid(scene_fbo.fb) && dof_sys.ready && dof_enabled) {
            dof_apply(&dof_sys, cmd, taa_output, scene_depth,
                      &frame_inv_proj.e[0][0], rw, rh);
            post_input = dof_get_texture(&dof_sys);
        }

        if (sss_sys.ready && rhi_handle_valid(scene_fbo.fb) && sss_enabled) {
            sss_apply(&sss_sys, cmd, post_input, scene_depth,
                      0.5f, 0.1f, rw, rh);
            post_input = sss_sys.fbo.color_tex;
        }

        if (rhi_handle_valid(scene_fbo.fb) && postfx.ready) {
            post_process_apply(&postfx, cmd, post_input, rw, rh);
            /* R216-A: R214-B skips drawing when bloom_strength<=0; do not switch
             * to a stale/uncleared fbo_composite. */
            if (postfx.bloom_strength > 0.0f && rhi_handle_valid(postfx.fbo_composite.fb))
                post_input = postfx.fbo_composite.color_tex;
        }

        RHITexture tonemap_input = post_input;
        bool used_combined_color = false;
        f32 cine_ab = (cine_enabled && cine_sys.ready) ? cine_sys.aberration : 0.0f;
        f32 cine_vig = (cine_enabled && cine_sys.ready) ? cine_sys.vignette : 0.0f;
        f32 cine_gr  = (cine_enabled && cine_sys.ready) ? cine_sys.grain : 0.0f;
        if (tonemap.ready && rhi_handle_valid(scene_fbo.fb)) {
            tonemap_update_auto_exposure(&tonemap, cmd, post_input, rw, rh, (f32)engine.delta_time);
        }
        if (combined_color.ready && combined_color.use_combined && cg_enabled &&
            rhi_handle_valid(scene_fbo.fb)) {
            combined_color_apply(&combined_color, cmd, post_input,
                                 tonemap.lum_fbo[tonemap.lum_idx].color_tex,
                                 tonemap.auto_exposure,
                                 tonemap.exposure, tonemap.gamma, tonemap.mode,
                                 cg_saturation, cg_contrast, cg_brightness,
                                 cg_temperature, cg_tint,
                                 cine_ab, cine_vig, cine_gr,
                                 (f32)total_time, rw, rh);
            tonemap_input = combined_color_get_output(&combined_color);
            used_combined_color = true;
        } else {
            if (tonemap.ready && rhi_handle_valid(scene_fbo.fb)) {
                rhi_offscreen_fbo_bind_load(cmd, &scene_fbo);
                tonemap_apply(&tonemap, cmd, post_input, rw, rh);
                tonemap_input = scene_fbo.color_tex;
            }

            if (cg_sys.ready && cg_enabled) {
                /* R365: arrows also move entity / custom gravity — only tweak CG when free. */
                InputState *cg_inp = platform_input(engine.platform);
                if (selected_entity_id == 0 && physics_mode != 3) {
                    if (input_key_pressed(cg_inp, 263)) cg_saturation = fminf(cg_saturation + 0.05f, 2.0f);
                    if (input_key_pressed(cg_inp, 264)) cg_saturation = fmaxf(cg_saturation - 0.05f, 0.0f);
                    if (input_key_pressed(cg_inp, 262)) cg_contrast = fminf(cg_contrast + 0.05f, 2.0f);
                    if (input_key_pressed(cg_inp, 261)) cg_contrast = fmaxf(cg_contrast - 0.05f, 0.5f);
                }
                color_grade_apply(&cg_sys, cmd, tonemap_input,
                                  cg_saturation, cg_contrast, cg_brightness, cg_temperature, cg_tint, rw, rh);
                tonemap_input = cg_sys.fbo.color_tex;
            }
        }

        /* Cinematic post-process when combined color path did not already apply it. */
        if (cine_sys.ready && cine_enabled && !used_combined_color &&
            rhi_handle_valid(scene_fbo.fb)) {
            rhi_offscreen_fbo_bind_load(cmd, &scene_fbo);
            cinematic_apply(&cine_sys, cmd, tonemap_input, rw, rh, (f32)total_time);
            tonemap_input = scene_fbo.color_tex;
        }

        /* tonemap / cinematic above re-bind scene_fbo, whose render pass leaves
         * its depth in the attachment layout again; god rays and debug viz below
         * sample scene_fbo.depth_tex, so re-make it shader-readable (idempotent:
         * no-op on VK if it was never reverted, no-op entirely on GL). */
        if (rhi_handle_valid(scene_depth))
            rhi_cmd_transition_depth_to_read(cmd, scene_depth);

        if (gr_sys.ready) {
            /* R209-A: Directional sun — project w=0 (no VP translation). Finite
             * point at -100*dir made screen UV drift with camera translation. */
            Mat4 vp = curr_view_proj;
            f32 dx = -sun_dir_vec.e[0], dy = -sun_dir_vec.e[1], dz = -sun_dir_vec.e[2];
            f32 sx = vp.e[0][0]*dx + vp.e[1][0]*dy + vp.e[2][0]*dz;
            f32 sy = vp.e[0][1]*dx + vp.e[1][1]*dy + vp.e[2][1]*dz;
            f32 sw = vp.e[0][3]*dx + vp.e[1][3]*dy + vp.e[2][3]*dz;
            f32 sun_sx = (sx / sw) * 0.5f + 0.5f;
            f32 sun_sy = (sy / sw) * 0.5f + 0.5f;
            if (god_rays_intensity > 0.0f && sw > 0.0f &&
                sun_sx > -0.5f && sun_sx < 1.5f && sun_sy > -0.5f && sun_sy < 1.5f) {
                god_rays_apply(&gr_sys, cmd, tonemap_input, scene_depth,
                               sun_sx, sun_sy, god_rays_intensity, rw, rh);
                tonemap_input = gr_sys.fbo.color_tex;
            }
        }

        if (debug_viz_mode > 0 && debug_viz.ready) {
            RHITexture viz_input = tonemap_input;
            if (debug_viz_mode == 3 && ssao.ready)
                viz_input = ssao.blur_fbo.color_tex;
            debug_viz_apply(&debug_viz, cmd, viz_input, scene_depth,
                            debug_viz_mode, camera.near_plane, camera.far_plane,
                            render.cascade_splits, rw, rh);
            tonemap_input = debug_viz.fbo.color_tex;
        }

        if (lens_fx.ready && debug_viz_mode == 0 && lensfx_enabled) {
            lens_effects_apply(&lens_fx, cmd, tonemap_input,
                               lens_ca, lens_vignette, 0.2f, lens_grain, rw, rh);
            tonemap_input = lens_fx.fbo.color_tex;
        }

        if (inspector_mode > 0) {
            RHITexture insp_tex = (render.render_path == RENDER_PATH_FORWARD)
                                ? forward_scene.color_tex[0] : scene_fbo.color_tex;
            switch (inspector_mode) {
            case 1: insp_tex = scene_fbo.color_tex; break;
            case 2: insp_tex = scene_depth; break;
            case 3: insp_tex = rhi_handle_valid(ssao.ssao_fbo.fb) ? ssao.ssao_fbo.color_tex : scene_fbo.color_tex; break;
            case 4: insp_tex = rhi_handle_valid(ssao.blur_fbo.fb) ? ssao.blur_fbo.color_tex : scene_fbo.color_tex; break;
            /* R433: when the combined TAA+FXAA path ran, taa/fxaa outputs are
             * stale — prefer combined_aa_get_output for modes 5/6. */
            case 5: insp_tex = (taa_enabled && fxaa_enabled && combined_aa.ready && combined_aa.use_combined)
                        ? combined_aa_get_output(&combined_aa)
                        : (taa_enabled && taa.ready ? taa_get_output(&taa) : scene_fbo.color_tex); break;
            case 6: insp_tex = (taa_enabled && fxaa_enabled && combined_aa.ready && combined_aa.use_combined)
                        ? combined_aa_get_output(&combined_aa)
                        : (fxaa_sys.ready ? fxaa_get_texture(&fxaa_sys) : scene_fbo.color_tex); break;
            case 7: insp_tex = dof_sys.ready ? dof_get_texture(&dof_sys) : scene_fbo.color_tex; break;
            case 8: insp_tex = post_process_get_bloom_texture(&postfx); break;
            case 9: insp_tex = rhi_handle_valid(gr_sys.fbo.fb) ? gr_sys.fbo.color_tex : scene_fbo.color_tex; break;
            case 10: insp_tex = sharpen_sys.ready ? sharpen_sys.fbo.color_tex : scene_fbo.color_tex; break;
            }
            rhi_offscreen_fbo_unbind(cmd, w, h);
            /* R354: post_process_init may fail while main still blits via tex_pipe. */
            if (postfx.ready && rhi_handle_valid(postfx.tex_pipe)) {
                rhi_cmd_bind_pipeline(cmd, postfx.tex_pipe);
                rhi_cmd_bind_texture(cmd, insp_tex, postfx.sampler, 0);
                rhi_cmd_draw(cmd, 3, 1);
            }
            debug_ui_render(&ui, cmd, logical_w, logical_h, w, h);
            rhi_gpu_timer_end(gpu_postfx_timer);
            rhi_frame_end(render.device);
            /* R445: BREAK_SCREENSHOT hook (inspector path) — read the
             * completed frame BEFORE present. The original post-present
             * point reads GL_BACK after the swap, whose contents are
             * undefined (reads as pure black on Mesa/DRI3), so the hook
             * could never capture anything on the GL backend. */
            if (screenshot_next < screenshot_count &&
                (i64)engine.frame_count >= screenshot_frames[screenshot_next]) {
                demo_save_screenshot(render.device, w, h);
                screenshot_next++;
            }
            /* R577: deferred F12 capture — after frame_end, before present:
             * the only spec-legal point carrying this frame's pixels. */
            if (g_screenshot_pending) {
                g_screenshot_pending = false;
                demo_save_screenshot(render.device, w, h);
            }
            rhi_present(render.device);
            motion_history_commit(&node_motion_history);
            motion_history_commit(&entity_motion_history);
            prev_view_proj = curr_view_proj;
            prev_view_proj_unjit = curr_view_proj_unjit;
            taa_frame++;
            total_time += engine.delta_time;
            profiler_pop();
            profiler_pop();
            profiler_push("end_frame");
            profiler_pop();
            /* R428: the inspector path continued past profiler_end_frame() below,
             * leaving frame times/histogram and trace export stale while
             * inspector_mode > 0. Finalize here; this path never reaches the
             * end_frame call at the bottom of the loop, so no double-finalize. */
            profiler_end_frame();
            continue;
        }

        if (upscale_sys.ready) {
            /* R205-B: History reprojection needs inv(VP), not inv(P).
             * R446: TSR accumulates POST-TAA content — reproject with the
             * jitter-free pair once TAA has resolved, otherwise the Halton
             * jitter delta is subtracted a second time and the 0.85 history
             * blend turns the ±1 texel phase error into full-screen shimmer. */
            const f32 *ups_inv  = taa_resolved ? &frame_inv_vp_unjit.e[0][0]
                                               : &frame_inv_vp.e[0][0];
            const f32 *ups_prev = taa_resolved ? &prev_view_proj_unjit.e[0][0]
                                               : &prev_view_proj.e[0][0];
            upscale_apply(&upscale_sys, cmd, tonemap_input, scene_depth,
                          ups_inv, ups_prev, 0.3f, rw, rh, w, h);
            rhi_offscreen_fbo_unbind(cmd, w, h);
            if (postfx.ready && rhi_handle_valid(postfx.tex_pipe)) {
                rhi_cmd_bind_pipeline(cmd, postfx.tex_pipe);
                rhi_cmd_bind_texture(cmd, upscale_output_texture(&upscale_sys), postfx.sampler, 0);
                rhi_cmd_draw(cmd, 3, 1);
            }
        } else {
            rhi_offscreen_fbo_unbind(cmd, w, h);
            if (postfx.ready && rhi_handle_valid(postfx.tex_pipe)) {
                rhi_cmd_bind_pipeline(cmd, postfx.tex_pipe);
                rhi_cmd_bind_texture(cmd, tonemap_input, postfx.sampler, 0);
                rhi_cmd_draw(cmd, 3, 1);
            }
        }

        debug_ui_render(&ui, cmd, logical_w, logical_h, w, h);

        if (imui_font_ready && imui_visible) {
            InputState *imin = platform_input(engine.platform);
            bool mdown = input_key_down(imin, INPUT_MOUSE_LEFT);
            f32 input_scale = platform_get_input_scale(engine.platform);
            if (input_scale <= 0.0f) input_scale = 1.0f;
            imui_begin(&imui_ctx, (f32)logical_w, (f32)logical_h, (f32)w,
                       (f32)h, imin->mouse_x / input_scale,
                       imin->mouse_y / input_scale, mdown);
            /* R437: rows = label + 2 headers + visible group contents. Height
             * uses the open flags from before this frame's widgets run — a
             * click that folds a group resizes the backdrop next frame. */
            f32 rows = 3.0f
                     + (imui_sec_general ? 4.0f : 0.0f)
                     + (imui_sec_quality ? 4.0f : 0.0f); /* R441: +1 SSAO slider */
            imui_panel(&imui_ctx, 16.0f, 96.0f, 260.0f, 8.0f + rows * imui_ctx.row_h);
            imui_label(&imui_ctx, "%s", localization_get(demo_strings, "settings.title"));
            /* R437: settings grouped under collapsing headers. */
            if (imui_collapsing_header(&imui_ctx, 10, localization_get(demo_strings, "settings.general"),
                                       &imui_sec_general)) {
                if (imui_checkbox(&imui_ctx, 1, localization_get(demo_strings, "settings.vsync"), &vsync_on))
                    apply_frame_pacing(&engine, render.device, vsync_on, fps_limits[fps_limit_idx]);
                imui_checkbox(&imui_ctx, 2, localization_get(demo_strings, "settings.wireframe"),
                              &wireframe_mode);
                imui_slider_float(&imui_ctx, 3, localization_get(demo_strings, "settings.sun_azimuth"),
                                  &sun_azimuth, 0.0f, 6.2831853f);
                imui_slider_float(&imui_ctx, 4, localization_get(demo_strings, "settings.sun_elevation"),
                                  &sun_elevation, -1.4f, 1.4f);
            }
            if (imui_collapsing_header(&imui_ctx, 11, localization_get(demo_strings, "settings.quality"),
                                       &imui_sec_quality)) {
                /* R437: FXAA quality as a radio group bound to fxaa_preset
                 * (same mapping as the F6 key cycler above). */
                bool fxaa_changed = false;
                fxaa_changed |= imui_radio(&imui_ctx, 12, localization_get(demo_strings, "settings.fxaa_low"),
                                           &fxaa_preset, 0);
                fxaa_changed |= imui_radio(&imui_ctx, 13, localization_get(demo_strings, "settings.fxaa_medium"),
                                           &fxaa_preset, 1);
                fxaa_changed |= imui_radio(&imui_ctx, 14, localization_get(demo_strings, "settings.fxaa_high"),
                                           &fxaa_preset, 2);
                if (fxaa_changed)
                    fxaa_sys.threshold = demo_fxaa_thresholds[fxaa_preset];
                /* R441: SSAO intensity as an int slider bound to ssao_preset
                 * (same off/low/med/high mapping as the F8 key cycler). */
                if (imui_slider_int(&imui_ctx, 15, localization_get(demo_strings, "settings.ssao"), &ssao_preset,
                                    0, 3))
                    ssao.radius = demo_ssao_radii[ssao_preset];
            }
            imui_end(&imui_ctx, cmd);
        } else if (imui_font_ready) {
            /* R285 (CORRECTNESS): while the panel is hidden, imui_begin/end don't
             * run, so active_id and mouse_prev_down freeze. A press started before
             * closing (or a release that lands while hidden) would otherwise fire a
             * stale released-click and toggle a setting on reopen. Keep the edge
             * latch synced to the real mouse state and drop any in-progress press. */
            InputState *imin = platform_input(engine.platform);
            imui_reset_input(&imui_ctx, input_key_down(imin, INPUT_MOUSE_LEFT));
        }

        rhi_gpu_timer_end(gpu_postfx_timer);
        rhi_frame_end(render.device);
        /* R445: BREAK_SCREENSHOT hook — read the completed frame BEFORE
         * present (see the inspector-path note above; post-present GL_BACK
         * is undefined on Mesa/DRI3 and read back pure black). */
        if (screenshot_next < screenshot_count &&
            (i64)engine.frame_count >= screenshot_frames[screenshot_next]) {
            demo_save_screenshot(render.device, w, h);
            screenshot_next++;
        }
        /* R577: deferred F12 capture — after frame_end, before present:
         * the only spec-legal point carrying this frame's pixels. */
        if (g_screenshot_pending) {
            g_screenshot_pending = false;
            demo_save_screenshot(render.device, w, h);
        }
        rhi_present(render.device);
        motion_history_commit(&node_motion_history);
        motion_history_commit(&entity_motion_history);
        prev_view_proj = curr_view_proj;
        prev_view_proj_unjit = curr_view_proj_unjit;
        taa_frame++;
        total_time += engine.delta_time;
        profiler_pop();
        profiler_pop();

        profiler_push("end_frame");
        profiler_pop();

        profiler_end_frame();
#if defined(ENGINE_PLATFORM_IOS)
        }
#endif
    }

    if (bench_stats_target > 0u && bench_stats_count > 0u) {
        double bs_sum = 0.0, bs_avg, bs_p99 = 0.0;
        f32 *bs_sorted;
        u32 bs_i;
        usize bs_p99_idx;
        for (bs_i = 0u; bs_i < bench_stats_count; ++bs_i)
            bs_sum += bench_stats_ms[bs_i];
        bs_avg = bs_sum / (double)bench_stats_count;
        bs_sorted = (f32 *)malloc(bench_stats_count * sizeof(f32));
        if (bs_sorted != NULL) {
            memcpy(bs_sorted, bench_stats_ms,
                   bench_stats_count * sizeof(f32));
            qsort(bs_sorted, bench_stats_count, sizeof(f32),
                  bench_stats_cmp_f32);
            bs_p99_idx = (usize)(bench_stats_count * 99u / 100u);
            if (bs_p99_idx >= bench_stats_count)
                bs_p99_idx = bench_stats_count - 1u;
            bs_p99 = bs_sorted[bs_p99_idx];
            free(bs_sorted);
        }
        LOG_INFO("BENCH_STATS frames=%u fps_avg=%.2f fps_p1=%.2f "
                 "frame_ms_avg=%.3f frame_ms_p99=%.3f",
                 (unsigned)bench_stats_count,
                 bs_avg > 0.0 ? 1000.0 / bs_avg : 0.0,
                 bs_p99 > 0.0 ? 1000.0 / bs_p99 : 0.0,
                 bs_avg, bs_p99);
    }

    if (g_mega_lod.frames > 0u) {
        f64 fr = (f64)g_mega_lod.frames;
        LOG_INFO("LOD_STATS frames=%llu select_ms_avg=%.4f vis_tris_avg=%.0f vis_tris_lod0_avg=%.0f "
                 "ratio=%.3f transitions=%llu fading_avg=%.2f shadow_tris_avg=%.0f",
                 (unsigned long long)g_mega_lod.frames, g_mega_lod.select_ms_sum / fr,
                 (f64)g_mega_lod.vis_tris_sum / fr, (f64)g_mega_lod.vis_tris_lod0_sum / fr,
                 g_mega_lod.vis_tris_lod0_sum ? (f64)g_mega_lod.vis_tris_sum / (f64)g_mega_lod.vis_tris_lod0_sum : 1.0,
                 (unsigned long long)g_mega_lod.transitions_sum,
                 (f64)g_mega_lod.fading_sum / fr, (f64)g_mega_lod.shadow_tris_sum / fr);
    }
    if (g_ecs_lod.frames > 0u) {
        f64 fr = (f64)g_ecs_lod.frames;
        LOG_INFO("ECS_LOD_STATS frames=%llu select_ms_avg=%.4f vis_tris_avg=%.0f vis_tris_lod0_avg=%.0f "
                 "ratio=%.3f transitions=%llu draws_avg=%.2f fading_avg=%.2f",
                 (unsigned long long)g_ecs_lod.frames, g_ecs_lod.select_ms_sum / fr,
                 (f64)g_ecs_lod.vis_tris_sum / fr, (f64)g_ecs_lod.vis_tris_lod0_sum / fr,
                 g_ecs_lod.vis_tris_lod0_sum ? (f64)g_ecs_lod.vis_tris_sum / (f64)g_ecs_lod.vis_tris_lod0_sum : 1.0,
                 (unsigned long long)g_ecs_lod.transitions_sum, (f64)g_ecs_lod.draws_sum / fr,
                 (f64)g_ecs_lod.fading_sum / fr);
    }
    if (g_lod_cache.directory && g_lod_cache.directory[0]) {
        const LodCacheStats *cs = &g_lod_cache.stats;
        LOG_INFO("LOD_CACHE_STATS hits=%llu misses=%llu bytes_read=%llu bytes_written=%llu "
                 "regen_ms=%.3f cache_io_ms=%.3f estimated_saved_ms=%.3f",
                 (unsigned long long)cs->hits, (unsigned long long)cs->misses,
                 (unsigned long long)cs->read_bytes, (unsigned long long)cs->write_bytes,
                 cs->regenerate_ms, cs->io_ms, cs->saved_ms);
        if (cs->io_failed)
            LOG_WARN("LOD cache: writes disabled after an I/O error; scene loading continued");
    }
    if (g_skin_lod.frames > 0u) {
        f64 fr = (f64)g_skin_lod.frames;
        LOG_INFO("SKIN_LOD_STATS frames=%llu select_ms_avg=%.4f vis_tris_avg=%.0f vis_tris_lod0_avg=%.0f "
                 "ratio=%.3f transitions=%llu fading_avg=%.2f",
                 (unsigned long long)g_skin_lod.frames, g_skin_lod.select_ms_sum / fr,
                 (f64)g_skin_lod.vis_tris_sum / fr, (f64)g_skin_lod.vis_tris_lod0_sum / fr,
                 g_skin_lod.vis_tris_lod0_sum ? (f64)g_skin_lod.vis_tris_sum / (f64)g_skin_lod.vis_tris_lod0_sum : 1.0,
                 (unsigned long long)g_skin_lod.transitions_sum, (f64)g_skin_lod.fading_sum / fr);
    }
    ecs_lod_free(&g_ecs_lod, render.device);
    skin_lod_free(&g_skin_lod, render.device);
    LOG_INFO("Shutting down...");
    world_destroy(world);
    motion_history_destroy(&node_motion_history);
    motion_history_destroy(&entity_motion_history);
    LOG_INFO("  world done");
    physics_world_set_parallel_for(physics, NULL, NULL, 0u);
    task_system_destroy(tasks);
    free(render_buf); /* single free: instance_data + unified_udc_buf + unified_uobj_buf */
    free(inst_mesh_idx); /* R445 */
    free(instance_draw); /* R445 */
    free(cull_node_map_buf); /* single free: cull_node_map + cull_aabbs + cull_visible */
    LOG_INFO("  tasks done");
    if (audio_stream_inited) { /* R433: was audio_stream_id >= 0 — leaked when open failed after init */
        audio_stream_shutdown(&audio_stream_mgr);
        remove(audio_stream_path);
        LOG_INFO("  audio stream done");
    }
    audio_system_destroy(audio);
    LOG_INFO("  audio done");
    physics_world_destroy(physics);
    free(g_phys_prev_pos);
    g_phys_prev_pos = NULL;
    g_phys_prev_cap = 0u;
    g_phys_prev_count = 0u;
    LOG_INFO("  physics done");
    particles_shutdown(&particles);
    LOG_INFO("  particles done");
    light_system_shutdown(&lights);
    point_shadow_destroy(&pt_shadows, render.device);
    LOG_INFO("  lights done");
     post_process_shutdown(&postfx);
      ssao_shutdown(&ssao);
      taa_shutdown(&taa);
      ssr_shutdown(&ssr_sys);
      dof_shutdown(&dof_sys);
      volumetric_shutdown(&vol);
       tonemap_shutdown(&tonemap);
       fxaa_shutdown(&fxaa_sys);
       ssgi_shutdown(&ssgi_sys);
       lens_flare_shutdown(&lens_flare);
       sharpen_shutdown(&sharpen_sys);
        motion_blur_shutdown(&motion_blur);
        contact_shadow_shutdown(&contact_shadow);
        sss_shutdown(&sss_sys);
        upscale_shutdown(&upscale_sys);
        color_grade_shutdown(&cg_sys);
        god_rays_shutdown(&gr_sys);
        debug_viz_shutdown(&debug_viz);
        lens_effects_shutdown(&lens_fx);
        cinematic_shutdown(&cine_sys);
        combined_aa_shutdown(&combined_aa);
        combined_color_shutdown(&combined_color);
        lod_shutdown(&lod_sys);
        occlusion_cull_shutdown(&occ_sys);
        indirect_draw_destroy(&indirect_sys, render.device);
        gpucull_shutdown(&gpucull_sys);
        /* R437: single merged group system (was G per-group systems). */
        if (mega_buf.group_system_ready)
            indirect_draw_destroy(&mega_buf.group_system, render.device);
        /* R441: material-array system + texture array. */
        if (mega_buf.array_system_ready)
            indirect_draw_destroy(&mega_buf.array_system, render.device);
        if (rhi_handle_valid(mega_buf.mats.albedo_array))
            rhi_texture_destroy(render.device, mega_buf.mats.albedo_array);
        /* R442: MR array shares the MatArraySet lifetime. */
        if (rhi_handle_valid(mega_buf.mats.mr_array))
            rhi_texture_destroy(render.device, mega_buf.mats.mr_array);
        /* R582: emissive array shares the MatArraySet lifetime. */
        if (rhi_handle_valid(mega_buf.mats.emissive_array))
            rhi_texture_destroy(render.device, mega_buf.mats.emissive_array);
        /* R583: occlusion array shares the MatArraySet lifetime. */
        if (rhi_handle_valid(mega_buf.mats.occlusion_array))
            rhi_texture_destroy(render.device, mega_buf.mats.occlusion_array);
        /* R594: normal array shares the MatArraySet lifetime. */
        if (rhi_handle_valid(mega_buf.mats.normal_array))
            rhi_texture_destroy(render.device, mega_buf.mats.normal_array);
        if (rhi_handle_valid(mega_buf.vbo)) rhi_buffer_destroy(render.device, mega_buf.vbo);
        if (rhi_handle_valid(mega_buf.ibo)) rhi_buffer_destroy(render.device, mega_buf.ibo);
        free(mega_buf.direct_cmds);
        mega_buf.direct_cmds = NULL;
        mega_buf.lod = NULL;
        mega_lod_free(&g_mega_lod);
        if (rhi_handle_valid(scene_fbo.fb)) rhi_offscreen_fbo_destroy(render.device, &scene_fbo);
        if (rhi_handle_valid(forward_scene.fb)) rhi_mrt_fbo_destroy(render.device, &forward_scene);
    LOG_INFO("  postfx done");
    terrain_shutdown(&terrain);
    water_shutdown(&water);
    LOG_INFO("  terrain done");
    if (hr_bind) rhi_pipeline_bindings_destroy(render.device, hr_bind); /* T4 */
    hotreload_pipeline_shutdown(&hotreload);
    if (hotreload_tex_ready) hotreload_texture_shutdown(&hotreload_tex);
    if (netrep_enabled) {
        if (netrep_peer_dir[0])
            net_replicator_peer_save_dir(&net_rep, netrep_peer_dir);
        else if (netrep_peer_file[0])
            net_replicator_peer_save(&net_rep, netrep_peer_file);
        net_replicator_shutdown(&net_rep);
        net_shutdown();
    }
    LOG_INFO("  hotreload done");
    if (mip_stream_inited) { /* R433: was mip_stream_idx >= 0 — leaked when register failed after init */
        async_loader_tick(); /* flush any completed streaming callbacks */
        mipmap_stream_shutdown(&mip_stream);
        if (rhi_handle_valid(mip_stream_tex)) rhi_texture_destroy(render.device, mip_stream_tex);
        remove(mip_stream_path);
        LOG_INFO("  mipmap stream done");
    }
    async_loader_shutdown();
    vfs_destroy(vfs);
    LOG_INFO("  async loader done");
    script_engine_shutdown(&script);
    if (lua_ready) lua_script_shutdown(&lua_script);
    LOG_INFO("  script done");
    if (anim_blend_ready) anim_blend_state_destroy(&anim_blend);
    if (imui_font_ready) font_renderer_shutdown(&imui_font);
    localization_destroy(demo_strings);
    debug_ui_shutdown(&ui);
    asset_scene_free(&asset, &scene);
    LOG_INFO("  asset done");
    skybox_shutdown(&skybox);
    LOG_INFO("  skybox done");
    if (getenv("PROFILER_TRACE")) {
        export_profiler_chrome_trace(gpu_shadow_timer, gpu_forward_timer,
                                     gpu_scene_timer, gpu_postfx_timer,
                                     "profile_trace.json");
    } else if (draw_bench_enabled) {
        draw_bench_export_all();
    }
    rhi_gpu_timer_destroy(render.device, gpu_scene_timer);
    rhi_gpu_timer_destroy(render.device, gpu_postfx_timer);
    rhi_gpu_timer_destroy(render.device, gpu_shadow_timer);
    rhi_gpu_timer_destroy(render.device, gpu_forward_timer);
    /* R440: surface VK validation messages observed during this demo run so
     * manual/scripted runs (BREAK_FRAMES=...) can eyeball the count. Not an
     * exit-code gate — the demo is an interactive program. */
    /* RHI-ESCAPE: VK validation 计数仅存在于 VK 后端（rhi_native_vulkan.h）；非 VK 编译单元裁剪该诊断行。 */
#if defined(ENGINE_RHI_BACKEND_VULKAN)
    LOG_INFO("VK validation messages this run: %u", rhi_vk_validation_message_count());
#endif
    if (wm_stats.switches > 0u)
        LOG_INFO("WINDOW_MODE_STATS switches=%u worst_frame_ms=%.2f worst_rebuild_ms=%.2f",
                 wm_stats.switches, wm_stats.worst_frame_ms, wm_stats.worst_rebuild_ms);
    render_shutdown(&render);
    LOG_INFO("  render done");
    engine_shutdown(&engine);
    LOG_INFO("  engine done");
    return 0;
}
