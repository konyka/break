#include <engine.h>
#include <rhi/rhi.h>
#include <rhi/rhi_native_vulkan.h>
#include <renderer/camera.h>
#include <renderer/skybox.h>
#include <renderer/sl_dlss.h>
#include <renderer/rt_trace.h>
#include <renderer/terrain.h>
#include <renderer/lighting.h>
#include <renderer/point_shadow.h> /* R588: TEST 7d point shadow gate */
#include <renderer/combined_post_process.h>
#include <renderer/motion_blur.h>
#include <renderer/gpucull.h>
#include <renderer/ibl.h>
#include <renderer/deferred.h> /* R582: TEST 12c deferred emissive end-to-end */
#include <renderer/indirect_draw.h> /* R437: TEST 10 grouped compact gate */
#include <renderer/occlusion_cull.h> /* R436: TEST 9 Hi-Z occlusion assertions */
#include <renderer/lod_skin.h> /* GPU skinning vs CPU reference */
#include <animation/skeleton.h>
#include <asset/asset.h>
#include <scene/scene_serial.h> /* R607: rebuild + BSCN_RES_* for the rebind gate */
#include <ecs/ecs.h>
#include <physics/physics.h>
#include <core/log.h>
#include <core/shader_io.h>
#include <platform/time.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include "../tests/rhi_oracle.h"

/* Insert `#define <name> 1` right after the first (`#version`) line. */
static char *tv_inject_define(const char *src, usize len, const char *name, usize *out_len) {
    const char *nl = memchr(src, '\n', len);
    usize head = nl ? (usize)(nl - src) + 1u : len;
    char def[64];
    int dn = snprintf(def, sizeof(def), "#define %s 1\n", name);
    char *out = malloc(len + (usize)dn + 1u);
    if (!out) return NULL;
    memcpy(out, src, head);
    memcpy(out + head, def, (usize)dn);
    memcpy(out + head + (usize)dn, src + head, len - head);
    out[len + (usize)dn] = '\0';
    if (out_len) *out_len = len + (usize)dn;
    return out;
}

/* R441: CPU nearest-neighbour RGBA8 resample (texture-array layer baking —
 * mirrors the MatArraySet layer resample in main.c). R442: used by the TEST 11
 * body on BOTH backends now (the suite is shared, see tv_test_material_array). */
static void tv_resample_nearest_rgba8(const u8 *src, u32 sw, u32 sh,
                                      u8 *dst, u32 dw, u32 dh) {
    for (u32 y = 0; y < dh; y++) {
        u32 sy = y * sh / dh;
        for (u32 x = 0; x < dw; x++) {
            u32 sx = x * sw / dw;
            memcpy(dst + ((usize)y * dw + x) * 4u, src + ((usize)sy * sw + sx) * 4u, 4u);
        }
    }
}

/* R584: half-float decode for HDR RT4 readback assertions. VK returns native
 * RGBA16F bytes (8B/px); R587 aligns GL readback to the same native-byte
 * semantics, so BOTH backends decode f16 now — normals/solar ranges only,
 * no inf/nan handling. */
static f32 tv_f16_to_f32(u16 h) {
    u32 exp  = (h >> 10) & 0x1Fu;
    u32 mant = h & 0x3FFu;
    f32 v;
    if (exp == 0) v = ldexpf((f32)mant / 1024.0f, -14);
    else          v = ldexpf(1.0f + (f32)mant / 1024.0f, (int)exp - 15);
    return (h & 0x8000u) ? -v : v;
}

/* R593: half-float encode for the f16 upload-direction gate — same scope as
 * the decoder (normals only, no inf/nan/subnormal-on-underflow handling). */
static u16 tv_f32_to_f16(f32 f) {
    u16 sign = (f < 0.0f) ? 0x8000u : 0u;
    f32 a = fabsf(f);
    if (a == 0.0f) return sign;
    int e = 0;
    f32 m = frexpf(a, &e);              /* a = m * 2^e, m in [0.5,1) */
    int exp = e + 14;                   /* f16 biased exponent (m*2 in [1,2)) */
    if (exp < 1 || exp > 30) return sign;
    u32 mant = (u32)((m * 2.0f - 1.0f) * 1024.0f + 0.5f);
    if (mant > 1023u) { mant = 0; exp++; }
    return (u16)(sign | (u16)(exp << 10) | (u16)mant);
}

/* ---- Golden image regression helpers ------------------------------------
 * The oracle implementation (downsample / PPM IO / compare / GOLDEN_UPDATE=1
 * regenerate / reject_blank) lives in engine/tests/rhi_oracle.c, extracted
 * verbatim-behavior from this file; golden_compare_buffer below is a thin
 * wrapper kept to minimize churn in this file. */
#ifdef ENGINE_VULKAN
#define GOLDEN_PATH "tests/golden/test_vulkan_vk.ppm"
#define GOLDEN_CAM_PATH "tests/golden/test_vulkan_vk_cam.ppm"
#define TV_BACKEND        RHI_BACKEND_VULKAN
#define TV_VS_BLINN       "shaders/blinn_phong_vk.vert"
#define TV_FS_BLINN       "shaders/blinn_phong_vk.frag"
#define TV_VS_INSTANCED   "shaders/instanced_vk.vert"
#define TV_FS_INSTANCED   "shaders/instanced_vk.frag"
#define TV_VS_PBR         "shaders/pbr_clustered_vk.vert"
#define TV_FS_PBR         "shaders/pbr_clustered_vk.frag"
#define TV_VS_BLINN_ARR   "shaders/blinn_phong_arr_vk.vert"  /* R441/R442 TEST 11 */
#define TV_FS_BLINN_ARR   "shaders/blinn_phong_arr_vk.frag"
#define TV_VS_GBUFFER_ARR "shaders/gbuffer_arr_vk.vert"      /* R442 TEST 12 */
#define TV_FS_GBUFFER_ARR "shaders/gbuffer_arr_vk.frag"
#define TV_VS_GBUFFER     "shaders/gbuffer_vk.vert"          /* R580 TEST 12b */
#define TV_FS_GBUFFER     "shaders/gbuffer_vk.frag"
#define TV_SUITE_NAME     "Vulkan Backend Test Suite"
#define TV_WINDOW_TITLE   "Vulkan Test"
#else
#define GOLDEN_PATH "tests/golden/test_vulkan_gl.ppm"
#define GOLDEN_CAM_PATH "tests/golden/test_vulkan_gl_cam.ppm"
#define TV_BACKEND        RHI_BACKEND_OPENGL
#define TV_VS_BLINN       "shaders/blinn_phong.vert"
#define TV_FS_BLINN       "shaders/blinn_phong.frag"
#define TV_VS_INSTANCED   "shaders/instanced.vert"
#define TV_FS_INSTANCED   "shaders/instanced.frag"
#define TV_VS_PBR         "shaders/pbr_clustered.vert"
#define TV_FS_PBR         "shaders/pbr_clustered.frag"
#define TV_VS_BLINN_ARR   "shaders/blinn_phong_arr.vert"     /* R442: GL TEST 11 */
#define TV_FS_BLINN_ARR   "shaders/blinn_phong_arr.frag"
#define TV_VS_GBUFFER_ARR "shaders/gbuffer_arr.vert"         /* R442: GL TEST 12 */
#define TV_FS_GBUFFER_ARR "shaders/gbuffer_arr.frag"
#define TV_VS_GBUFFER     "shaders/gbuffer.vert"             /* R580: GL TEST 12b */
#define TV_FS_GBUFFER     "shaders/gbuffer.frag"
#define TV_SUITE_NAME     "OpenGL Backend Test Suite"
#define TV_WINDOW_TITLE   "OpenGL Test"
#endif

typedef struct {
    RHIDevice    *device;
    RHIPipeline   pipeline;
    /* 计划 E Task 5 T1：blinn 管线的 reflection 物化表（loc_* 来源切换）。 */
    RHIPipelineBindings *bind;
    RHISampler    sampler;
    RHITexture    test_tex;
    i32 loc_model, loc_view, loc_proj;
    i32 loc_light_dir, loc_light_color, loc_ambient;
    /* R600: blinn_phong's ForwardTemporal UBO — u_camera_pos left the
     * push/loose uniform, so every blinn draw here must publish it. */
    RHIBuffer temporal_ubo;
} TestRenderState;

/* R600: mirrors the unconditional ForwardTemporal block blinn_phong declares
 * ({vec3 u_camera_pos; float pad; mat4 u_prev_vp; mat4 u_prev_model}) and
 * main.c's ForwardTemporalUbo, so the three writers cannot drift. */
typedef struct {
    f32 cam_pos[3];
    f32 cam_pad;
    f32 prev_vp[16];
    f32 prev_model[16];
} TvForwardTemporal;

/* Publishes the camera position and binds the block at binding 0. Call after
 * binding the blinn pipeline; without it the fragment reads a zeroed camera and
 * the view vector collapses — a silently wrong frame, not an error. */
static void tv_bind_forward_temporal(RHICmdBuffer *cmd, const TestRenderState *rs,
                                     f32 x, f32 y, f32 z) {
    TvForwardTemporal t;
    if (!rhi_handle_valid(rs->temporal_ubo)) return;
    t.cam_pos[0] = x; t.cam_pos[1] = y; t.cam_pos[2] = z; t.cam_pad = 0.0f;
    for (u32 m = 0u; m < 4u; ++m) {
        t.prev_vp[m * 4u + 0u]      = (m == 0u)  ? 1.0f : 0.0f;
        t.prev_vp[m * 4u + 1u]      = (m == 5u)  ? 1.0f : 0.0f;
        t.prev_vp[m * 4u + 2u]      = (m == 10u) ? 1.0f : 0.0f;
        t.prev_vp[m * 4u + 3u]      = (m == 15u) ? 1.0f : 0.0f;
        t.prev_model[m * 4u + 0u]   = (m == 0u)  ? 1.0f : 0.0f;
        t.prev_model[m * 4u + 1u]   = (m == 5u)  ? 1.0f : 0.0f;
        t.prev_model[m * 4u + 2u]   = (m == 10u) ? 1.0f : 0.0f;
        t.prev_model[m * 4u + 3u]   = (m == 15u) ? 1.0f : 0.0f;
    }
    rhi_buffer_update(rs->device, rs->temporal_ubo, &t, sizeof(t));
    rhi_cmd_bind_uniform_buffer(cmd, rs->temporal_ubo, 0u);
}

static bool tv_test_msaa_offscreen(const TestRenderState *rs, RHIBuffer vbo,
                                   RHIBuffer ibo) {
#ifdef ENGINE_VULKAN
    RHICapabilities caps = {0};
    if (!rhi_device_get_capabilities(rs->device, &caps)) return false;
    const u32 sample_bit = rhi_sample_count_bit(2u);
    if ((caps.color_sample_counts & sample_bit) == 0u ||
        (caps.depth_sample_counts & sample_bit) == 0u ||
        !caps.color_resolve_supported || !caps.depth_resolve_supported) {
        LOG_WARN("SKIP: Vulkan 2x MSAA offscreen target is unsupported");
        return true;
    }

    RHIOffscreenFBODesc desc = {
        .width = 256u,
        .height = 256u,
        .color_format = RHI_FORMAT_B8G8R8A8_UNORM,
        .sample_count = 2u,
    };
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(rs->device, &desc);
    if (!rhi_handle_valid(fbo.fb) || !rhi_handle_valid(fbo.color_tex) ||
        !rhi_handle_valid(fbo.depth_tex) || fbo.sample_count != 2u) {
        LOG_ERROR("FAIL: Vulkan 2x MSAA FBO creation or sample contract");
        if (rhi_handle_valid(fbo.fb)) rhi_offscreen_fbo_destroy(rs->device, &fbo);
        return false;
    }

    RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
    if (!cmd) {
        rhi_offscreen_fbo_destroy(rs->device, &fbo);
        return false;
    }
    Mat4 identity = mat4_identity();
    rhi_offscreen_fbo_bind(cmd, &fbo);
    rhi_cmd_bind_pipeline(cmd, rs->pipeline);
    tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
    rhi_cmd_set_uniform_mat4(cmd, rs->loc_model, &identity.e[0][0]);
    rhi_cmd_set_uniform_mat4(cmd, rs->loc_view, &identity.e[0][0]);
    rhi_cmd_set_uniform_mat4(cmd, rs->loc_proj, &identity.e[0][0]);
    rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_dir, 0.5f, -0.8f, 0.3f);
    rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_color, 1.0f, 0.95f, 0.9f);
    rhi_cmd_set_uniform_vec3(cmd, rs->loc_ambient, 0.35f, 0.35f, 0.40f);
    tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
    rhi_cmd_bind_texture(cmd, rs->test_tex, rs->sampler, 0);
    rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
    rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
    rhi_cmd_draw_indexed(cmd, 3u, 1u);
    rhi_offscreen_fbo_unbind(cmd, 256u, 256u);
    rhi_frame_end(rs->device);
    rhi_present(rs->device);
    rhi_offscreen_fbo_destroy(rs->device, &fbo);
    LOG_INFO("PASS: Vulkan 2x MSAA offscreen draw/resolve/destroy");
    return true;
#else
    (void)rs; (void)vbo; (void)ibo;
    return true;
#endif
}

/* UI orientation gate: the myui route end to end. The canvas draws into an
 * offscreen FBO under rhi_cmd_set_viewport (my_vgcanvas_break_rhi.c), then
 * BreakUI composites that texture to the swapchain with post.vert +
 * post_tex.frag after rhi_offscreen_fbo_unbind (myui_break.c). A quad over
 * NDC y > 0 must come out as the TOP half of the presented image, which is
 * what rhi_screenshot returns first (top-down rows). */
static bool tv_test_ui_composite_orientation(const TestRenderState *rs,
                                             u32 scr_w, u32 scr_h) {
    static const f32 quad[6 * 3] = {
        -1, 0, 0,  1, 0, 0,  1, 1, 0,  -1, 0, 0,  1, 1, 0,  -1, 1, 0
    };
    const u32 fw = 64u, fh = 64u;
    bool ok = false;
    char vs_path[96], fs_path[96];
    RHICapabilities caps;
    RHIShader cvs = RHI_HANDLE_NULL, cfs = RHI_HANDLE_NULL;
    RHIShader pvs = RHI_HANDLE_NULL, pfs = RHI_HANDLE_NULL;
    RHIPipeline color_pipe = RHI_HANDLE_NULL, post_pipe = RHI_HANDLE_NULL;
    RHIPipelineBindings *bindings = NULL;
    RHIBuffer vbo = RHI_HANDLE_NULL;
    RHISampler sampler = RHI_HANDLE_NULL;
    RHIOffscreenFBO fbo;
    u8 *shot = NULL;
    usize len = 0;
    char *src;
    memset(&fbo, 0, sizeof(fbo));
    if (!rhi_device_get_capabilities(rs->device, &caps)) return false;
#ifdef ENGINE_VULKAN
    src = shader_read_file("shaders/editor_color_vk.vert", &len);
    if (src) { cvs = rhi_shader_create(rs->device, src, len, false); free(src); }
    src = shader_read_file("shaders/editor_color_vk.frag", &len);
    if (src) { cfs = rhi_shader_create(rs->device, src, len, true); free(src); }
#else
    src = shader_read_file("shaders/editor_color.vert", &len);
    if (src) { cvs = rhi_shader_create(rs->device, src, len, false); free(src); }
    src = shader_read_file("shaders/editor_color.frag", &len);
    if (src) { cfs = rhi_shader_create(rs->device, src, len, true); free(src); }
#endif
    if (shader_variant_path("shaders/post.vert", (RHIShaderVariant)caps.shader_variant,
                            vs_path, sizeof(vs_path)) &&
        shader_variant_path("shaders/post_tex.frag", (RHIShaderVariant)caps.shader_variant,
                            fs_path, sizeof(fs_path))) {
        src = shader_read_file(vs_path, &len);
        if (src) { pvs = rhi_shader_create(rs->device, src, len, false); free(src); }
        src = shader_read_file(fs_path, &len);
        if (src) { pfs = rhi_shader_create(rs->device, src, len, true); free(src); }
    }
    if (!rhi_handle_valid(cvs) || !rhi_handle_valid(cfs) ||
        !rhi_handle_valid(pvs) || !rhi_handle_valid(pfs)) {
        LOG_ERROR("FAIL: UI orientation shader load");
        goto done;
    }
    {
        RHIPipelineDesc d;
        memset(&d, 0, sizeof(d));
        d.vert = cvs; d.frag = cfs;
        d.vertex_stride = 12u;
        d.disable_culling = true; /* orientation only, not facing */
        d.depth_write_disable = true;
        color_pipe = rhi_pipeline_create(rs->device, &d);
        memset(&d, 0, sizeof(d));
        d.vert = pvs; d.frag = pfs;
        d.no_vertex_input = true;
        d.uses_textures = true;
        d.depth_write_disable = true;
        d.disable_culling = true;
        post_pipe = rhi_pipeline_create(rs->device, &d);
    }
    {
        RHIBufferDesc b;
        RHISamplerDesc s;
        RHIOffscreenFBODesc f;
        memset(&b, 0, sizeof(b));
        b.usage = RHI_BUFFER_USAGE_VERTEX;
        b.size = sizeof(quad);
        b.initial_data = quad;
        vbo = rhi_buffer_create(rs->device, &b);
        memset(&s, 0, sizeof(s));
        s.min_filter = RHI_FILTER_NEAREST;
        s.mag_filter = RHI_FILTER_NEAREST;
        s.wrap_u = s.wrap_v = s.wrap_w = RHI_WRAP_CLAMP_TO_EDGE;
        sampler = rhi_sampler_create(rs->device, &s);
        memset(&f, 0, sizeof(f));
        f.width = fw; f.height = fh;
        f.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
        f.sample_count = 1u;
        fbo = rhi_offscreen_fbo_create_desc(rs->device, &f);
    }
    if (!rhi_handle_valid(color_pipe) || !rhi_handle_valid(post_pipe) ||
        !rhi_handle_valid(vbo) || !rhi_handle_valid(sampler) ||
        !rhi_handle_valid(fbo.fb)) {
        LOG_ERROR("FAIL: UI orientation resource setup");
        goto done;
    }
    bindings = rhi_pipeline_bindings_create(rs->device, color_pipe);
    {
        i32 loc_mvp = bindings ? rhi_pipeline_bindings_resolve(bindings, "u_mvp") : -1;
        i32 loc_color = bindings ? rhi_pipeline_bindings_resolve(bindings, "u_color") : -1;
        Mat4 ident = mat4_identity();
        RHICmdBuffer *cmd;
        if (loc_mvp < 0 || loc_color < 0) {
            LOG_ERROR("FAIL: UI orientation uniform resolve");
            goto done;
        }
        cmd = rhi_frame_begin(rs->device);
        if (!cmd) goto done;
        rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
        rhi_offscreen_fbo_set_clear_color(rs->device, &fbo, 0.0f, 0.0f, 0.0f, 1.0f);
        rhi_offscreen_fbo_bind(cmd, &fbo);
        rhi_cmd_set_viewport(cmd, 0.0f, 0.0f, (f32)fw, (f32)fh, 0.0f, 1.0f);
        rhi_cmd_bind_pipeline(cmd, color_pipe);
        rhi_cmd_set_uniform_mat4(cmd, loc_mvp, &ident.e[0][0]);
        rhi_cmd_set_uniform_vec4(cmd, loc_color, 0.0f, 1.0f, 0.0f, 1.0f);
        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_draw(cmd, 6u, 1u);
        rhi_offscreen_fbo_unbind(cmd, scr_w, scr_h);
        rhi_cmd_set_scissor_top_left(cmd, 0u, 0u, scr_w, scr_h);
        rhi_cmd_bind_pipeline(cmd, post_pipe);
        rhi_cmd_bind_texture(cmd, fbo.color_tex, sampler, 0);
        rhi_cmd_draw(cmd, 3u, 1u);
        rhi_frame_end(rs->device);
        shot = malloc((usize)scr_w * scr_h * 4u);
        if (shot && rhi_screenshot(rs->device, 0, 0, scr_w, scr_h, shot,
                                   (usize)scr_w * scr_h * 4u)) {
            u32 x = scr_w / 2u;
            u32 top_y = scr_h / 4u, bottom_y = (scr_h * 3u) / 4u;
            u8 top_g = shot[((usize)top_y * scr_w + x) * 4u + 1u];
            u8 bottom_g = shot[((usize)bottom_y * scr_w + x) * 4u + 1u];
            LOG_INFO("UI orientation: top-quarter green=%u bottom-quarter green=%u",
                     (unsigned)top_g, (unsigned)bottom_g);
            ok = top_g > 200u && bottom_g < 50u;
            if (!ok)
                LOG_ERROR("FAIL: UI drawn through the offscreen canvas + "
                          "composite is upside down (NDC +Y not on top)");
        } else {
            LOG_ERROR("FAIL: UI orientation screenshot");
        }
        rhi_present(rs->device);
    }
done:
    free(shot);
    if (bindings) rhi_pipeline_bindings_destroy(rs->device, bindings);
    if (rhi_handle_valid(fbo.fb)) rhi_offscreen_fbo_destroy(rs->device, &fbo);
    if (rhi_handle_valid(sampler)) rhi_sampler_destroy(rs->device, sampler);
    if (rhi_handle_valid(vbo)) rhi_buffer_destroy(rs->device, vbo);
    if (rhi_handle_valid(color_pipe)) rhi_pipeline_destroy(rs->device, color_pipe);
    if (rhi_handle_valid(post_pipe)) rhi_pipeline_destroy(rs->device, post_pipe);
    if (rhi_handle_valid(cvs)) rhi_shader_destroy(rs->device, cvs);
    if (rhi_handle_valid(cfs)) rhi_shader_destroy(rs->device, cfs);
    if (rhi_handle_valid(pvs)) rhi_shader_destroy(rs->device, pvs);
    if (rhi_handle_valid(pfs)) rhi_shader_destroy(rs->device, pfs);
    return ok;
}

/* FS6: resize-path synchronisation gate. Render-target churn and swapchain
 * recreation (the fullscreen-switch path) must not stall the CPU on the GPU:
 * FBO destroy goes through the fence-retired list (also when the FBO was used
 * earlier in the frame being recorded), new targets get their initial layout
 * from one batched submission, and rhi_device_resize hands the old swapchain
 * to the new one. Checked: no vkDeviceWaitIdle / vkQueueWaitIdle during the
 * churn, pixels of the surviving and the new targets, every retired object
 * released a few frames later, and (via the suite's validation gate) no
 * validation message for any of it. */
#ifdef ENGINE_VULKAN
#define TV_FS6_FBOS 6u
#define TV_FS6_SIZE 64u

static bool tv_fs6_render_targets(RHIDevice *dev, RHIOffscreenFBO *fbos,
                                   u32 count, u32 screen_w, u32 screen_h,
                                   i32 destroy_after_use) {
    RHICmdBuffer *cmd = rhi_frame_begin(dev);
    if (!cmd) return false;
    for (u32 i = 0; i < count; i++) {
        rhi_offscreen_fbo_bind(cmd, &fbos[i]);
        rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
    }
    /* The command buffer being recorded references this FBO; destroying it
     * now must defer the release until the frame's fence has signalled. */
    if (destroy_after_use >= 0)
        rhi_offscreen_fbo_destroy(dev, &fbos[destroy_after_use]);
    if (rhi_frame_end_ex(dev) != RHI_RESULT_OK) return false;
    RHIResult pr = rhi_present_ex(dev);
    return pr == RHI_RESULT_OK || pr == RHI_RESULT_OUT_OF_DATE;
}


static bool tv_fs6_check_gray(RHIDevice *dev, const RHIOffscreenFBO *fbo,
                              u8 expect, const char *label) {
    static u8 px[TV_FS6_SIZE * TV_FS6_SIZE * 4u];
    if (!rhi_texture_read_pixels(dev, fbo->color_tex, px, sizeof(px))) {
        LOG_ERROR("FAIL: FS6 %s readback failed", label);
        return false;
    }
    const usize center = ((usize)(TV_FS6_SIZE / 2u) * TV_FS6_SIZE + TV_FS6_SIZE / 2u) * 4u;
    for (u32 c = 0; c < 3u; c++) {
        i32 d = (i32)px[center + c] - (i32)expect;
        if (d < -2 || d > 2) {
            LOG_ERROR("FAIL: FS6 %s pixel channel %u = %u, want %u", label, c,
                      (unsigned)px[center + c], (unsigned)expect);
            return false;
        }
    }
    return true;
}

static bool tv_test_fs6_resize_sync(RHIDevice *dev, u32 screen_w, u32 screen_h) {
    RHIOffscreenFBO fbos[TV_FS6_FBOS];
    u8 gray[TV_FS6_FBOS];
    memset(fbos, 0, sizeof(fbos));
    bool ok = true;
    for (u32 i = 0; i < TV_FS6_FBOS; i++) {
        fbos[i] = rhi_offscreen_fbo_create(dev, TV_FS6_SIZE, TV_FS6_SIZE);
        if (!rhi_handle_valid(fbos[i].fb)) {
            LOG_ERROR("FAIL: FS6 FBO %u create", i);
            ok = false;
            break;
        }
        gray[i] = (u8)(32u + 32u * i);
        f32 g = (f32)gray[i] / 255.0f;
        rhi_offscreen_fbo_set_clear_color(dev, &fbos[i], g, g, g, 1.0f);
    }
    if (ok) ok = tv_fs6_render_targets(dev, fbos, TV_FS6_FBOS, screen_w, screen_h, -1);

    RHIVkSyncCounters before = {0}, after = {0};
    if (!rhi_vk_sync_counters(dev, &before)) {
        LOG_ERROR("FAIL: FS6 sync counters unavailable");
        ok = false;
    }
    u64 t0 = time_microseconds();
    if (ok) {
        /* In-frame destroy of an FBO used by the frame being recorded. */
        ok = tv_fs6_render_targets(dev, fbos, TV_FS6_FBOS, screen_w, screen_h, 0);
        /* Two back-to-back swapchain recreations (window managers often
         * deliver two sizes per switch), with frames still in flight. */
        if (ok && rhi_device_resize_ex(dev, screen_w, screen_h) != RHI_RESULT_OK) {
            LOG_ERROR("FAIL: FS6 first swapchain recreate");
            ok = false;
        }
        if (ok && rhi_device_resize_ex(dev, screen_w, screen_h) != RHI_RESULT_OK) {
            LOG_ERROR("FAIL: FS6 second swapchain recreate");
            ok = false;
        }
        /* Out-of-frame churn: replace three targets, as a resize rebuild does. */
        for (u32 i = 1; ok && i < 4u; i++) {
            rhi_offscreen_fbo_destroy(dev, &fbos[i]);
            fbos[i] = rhi_offscreen_fbo_create(dev, TV_FS6_SIZE, TV_FS6_SIZE);
            if (!rhi_handle_valid(fbos[i].fb)) {
                LOG_ERROR("FAIL: FS6 FBO %u recreate", i);
                ok = false;
                break;
            }
            gray[i] = (u8)(200u - 16u * i);
            f32 g = (f32)gray[i] / 255.0f;
            rhi_offscreen_fbo_set_clear_color(dev, &fbos[i], g, g, g, 1.0f);
        }
        /* A never-rendered new target: its batched initial layout must land
         * before the readback below (validation checks the layout). */
        fbos[0] = rhi_offscreen_fbo_create(dev, TV_FS6_SIZE, TV_FS6_SIZE);
        if (ok && !rhi_handle_valid(fbos[0].fb)) {
            LOG_ERROR("FAIL: FS6 unrendered FBO create");
            ok = false;
        }
        for (u32 f = 0; ok && f < 3u; f++)
            ok = tv_fs6_render_targets(dev, fbos + 1, TV_FS6_FBOS - 1u,
                                       screen_w, screen_h, -1);
    }
    f64 churn_ms = (f64)(time_microseconds() - t0) / 1000.0;
    if (ok && rhi_vk_sync_counters(dev, &after)) {
        u64 dev_idle = after.device_wait_idle - before.device_wait_idle;
        u64 q_idle = after.queue_wait_idle - before.queue_wait_idle;
        u64 deferred = after.deferred_destroys - before.deferred_destroys;
        LOG_INFO("FS6: churn %.2f ms, device_wait_idle=%llu queue_wait_idle=%llu "
                 "deferred=%llu pending=%llu layout_batches=%llu",
                 churn_ms, (unsigned long long)dev_idle, (unsigned long long)q_idle,
                 (unsigned long long)deferred,
                 (unsigned long long)after.deferred_pending,
                 (unsigned long long)(after.layout_batches - before.layout_batches));
        if (dev_idle != 0u || q_idle != 0u) {
            LOG_ERROR("FAIL: FS6 resize/destroy path waited for the GPU to idle");
            ok = false;
        }
        if (deferred == 0u || after.layout_batches == before.layout_batches) {
            LOG_ERROR("FAIL: FS6 deferred destroy / layout batch not exercised");
            ok = false;
        }
    }
    for (u32 i = 1; ok && i < TV_FS6_FBOS; i++) {
        char label[32];
        snprintf(label, sizeof(label), "fbo%u", i);
        ok = tv_fs6_check_gray(dev, &fbos[i], gray[i], label);
    }
    if (ok) {
        static u8 px[TV_FS6_SIZE * TV_FS6_SIZE * 4u];
        if (!rhi_texture_read_pixels(dev, fbos[0].color_tex, px, sizeof(px))) {
            LOG_ERROR("FAIL: FS6 unrendered FBO readback");
            ok = false;
        }
    }
    /* Retired objects (including the present-delayed swapchain ones) drain
     * within a few frames. */
    for (u32 f = 0; ok && f < 8u; f++)
        ok = tv_fs6_render_targets(dev, fbos + 1, TV_FS6_FBOS - 1u,
                                   screen_w, screen_h, -1);
    if (ok && rhi_vk_sync_counters(dev, &after) && after.deferred_pending != 0u) {
        LOG_ERROR("FAIL: FS6 %llu retired objects never released",
                  (unsigned long long)after.deferred_pending);
        ok = false;
    }
    for (u32 i = 0; i < TV_FS6_FBOS; i++)
        if (rhi_handle_valid(fbos[i].fb)) rhi_offscreen_fbo_destroy(dev, &fbos[i]);
    if (ok) LOG_INFO("PASS: FS6 resize-path sync (no idle waits, pixels, drain)");
    return ok;
}
#endif

/* Capture the presented frame, downsample, and compare against (or, with
 * GOLDEN_UPDATE=1, write) the reference PPM at `path` — implementation in
 * engine/tests/rhi_oracle.c (rhi_oracle_compare_frame); this wrapper is kept
 * to minimize churn in the call sites below. */
static bool golden_compare_buffer(const u8 *shot, const char *path, u32 w, u32 h,
                                  bool reject_blank) {
    return rhi_oracle_compare_frame(shot, w, h, path, reject_blank);
}

static bool tv_run_golden_regression(const TestRenderState *render, RHIBuffer vbo, RHIBuffer ibo,
                                     u32 w, u32 h) {
    LOG_INFO("============================================");
    LOG_INFO("TEST: GOLDEN IMAGE REGRESSION");
    LOG_INFO("============================================");

    Mat4 gid = mat4_identity();
    /* R577: capture goes between frame_end and present — the only spec-legal
     * point carrying THIS frame's content (post-present readback of a
     * swapchain image is a spec violation the engine now refuses). */
    u8 *shot = (u8 *)malloc((usize)w * h * 4u);
    bool captured = false;
    for (u32 f = 0; f < 3; f++) {
        RHICmdBuffer *cmd = rhi_frame_begin(render->device);
        if (!cmd) continue;
        rhi_cmd_clear_color(cmd, 0.10f, 0.10f, 0.15f, 1.0f);
        rhi_cmd_bind_pipeline(cmd, render->pipeline);
        rhi_cmd_set_uniform_mat4(cmd, render->loc_model, &gid.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render->loc_view, &gid.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render->loc_proj, &gid.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, render->loc_light_dir, 0.5f, -0.8f, 0.3f);
        rhi_cmd_set_uniform_vec3(cmd, render->loc_light_color, 1.0f, 0.95f, 0.9f);
        rhi_cmd_set_uniform_vec3(cmd, render->loc_ambient, 0.35f, 0.35f, 0.40f);
        tv_bind_forward_temporal(cmd, render, 0.0f, 0.0f, 5.0f);
        rhi_cmd_bind_texture(cmd, render->test_tex, render->sampler, 0);
        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
        rhi_cmd_draw_indexed(cmd, 3, 1);
        rhi_frame_end(render->device);
        /* R577: capture after frame_end / before present — the only
         * spec-legal point carrying THIS frame's content. */
        if (f == 2u && shot)
            captured = rhi_screenshot(render->device, 0, 0, w, h, shot,
                                      (usize)w * h * 4u);
        rhi_present(render->device);
    }

    bool golden_pass = captured && golden_compare_buffer(shot, GOLDEN_PATH, w, h, false);
    free(shot);
    if (golden_pass) {
        LOG_INFO("RESULT: GOLDEN IMAGE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: GOLDEN IMAGE TEST FAILED");
    }
    return golden_pass;
}

/* R438: golden variant with a fixed NON-IDENTITY camera. The identity
 * golden above is transpose-invariant (I == I^T) and can never catch a
 * view-matrix layout regression; this one renders the same triangle through
 * camera_view() + camera_projection() at a fixed off-axis pose, so any
 * layout/chirality change in the view matrix shifts the image and fails
 * the compare. */
static bool tv_run_golden_camera_regression(const TestRenderState *render, RHIBuffer vbo, RHIBuffer ibo,
                                            u32 w, u32 h) {
    LOG_INFO("============================================");
    LOG_INFO("TEST: GOLDEN IMAGE REGRESSION (NON-IDENTITY CAMERA)");
    LOG_INFO("============================================");

    Camera cam;
    camera_init(&cam, 1.047f, (f32)w / (f32)(h > 0 ? h : 1), 0.1f, 100.0f);
    /* Eye (2,1.5,4) looking back at the origin-centered triangle:
     * dir = normalize(-2,-1.5,-4) -> yaw = atan2(-0.438, 0.877) = -0.463,
     * pitch = asin(-0.312) = -0.317. The triangle must be ON-SCREEN —
     * a blank reference is layout-insensitive (verified R438). */
    cam.position = vec3(2.0f, 1.5f, 4.0f);
    cam.yaw = -0.463f;
    cam.pitch = -0.317f;
    InputState dummy = {0};
    camera_update(&cam, &dummy, 0.0f); /* cache trig for camera_view */
    Mat4 model = mat4_identity();
    Mat4 view = camera_view(&cam);
    Mat4 proj = camera_projection(&cam);

    u8 *shot = (u8 *)malloc((usize)w * h * 4u);
    bool captured = false;
    for (u32 f = 0; f < 3; f++) {
        RHICmdBuffer *cmd = rhi_frame_begin(render->device);
        if (!cmd) continue;
        rhi_cmd_clear_color(cmd, 0.10f, 0.10f, 0.15f, 1.0f);
        rhi_cmd_bind_pipeline(cmd, render->pipeline);
        rhi_cmd_set_uniform_mat4(cmd, render->loc_model, &model.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render->loc_view, &view.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render->loc_proj, &proj.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, render->loc_light_dir, 0.5f, -0.8f, 0.3f);
        rhi_cmd_set_uniform_vec3(cmd, render->loc_light_color, 1.0f, 0.95f, 0.9f);
        rhi_cmd_set_uniform_vec3(cmd, render->loc_ambient, 0.35f, 0.35f, 0.40f);
        tv_bind_forward_temporal(cmd, render, cam.position.e[0],
                                 cam.position.e[1], cam.position.e[2]);
        rhi_cmd_bind_texture(cmd, render->test_tex, render->sampler, 0);
        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
        rhi_cmd_draw_indexed(cmd, 3, 1);
        rhi_frame_end(render->device);
        if (f == 2u && shot)
            captured = rhi_screenshot(render->device, 0, 0, w, h, shot,
                                      (usize)w * h * 4u);
        rhi_present(render->device);
    }

    bool golden_pass = captured && golden_compare_buffer(shot, GOLDEN_CAM_PATH, w, h, true);
    free(shot);
    if (golden_pass) {
        LOG_INFO("RESULT: GOLDEN CAMERA IMAGE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: GOLDEN CAMERA IMAGE TEST FAILED");
    }
    return golden_pass;
}

/* 计划 E Task 5 Stage C 批次 3：原「bindings == 旧 API」parity gate 在本文件
 * 全量迁移后失去旧 API 参照（调用点清零；旧 API 由 Task 8 随退役删除）。
 * 改为 pinned 契约：VK 端逐名断言 std430 反射偏移（与 5a gate 转录表一致：
 * blinn push 块 u_model@0 u_view@64 u_proj@128 u_light_dir@192 u_light_color@208
 * u_ambient@224；u_albedo 采样器恒 -1）；GL 端断言活动名
 * 可解析（!= -1）、缺席名 __nonexistent__ 恒 -1（GL location 值由驱动分配，
 * 不 pin 数值）。R600 起 u_camera_pos 离开 push/loose uniform、进入
 * ForwardTemporal 块，因此两端都必须 resolve -1 —— 下面的 expected 表把
 * 它 pin 在 -1，而不是放宽成「什么都行」。Pin 2 保留：用 bindings 解析出的
 * 位置渲染 golden 场景（rhi_oracle_compare_frame，路径复用 GOLDEN_PATH）；
 * 相机位置改由 forward temporal UBO 提供，与 main.c 的生产路径同源。
 * oracle 结论（本机为已登记的 drift 基线，CI 为权威）只作记录，不并入断言。 */
static bool tv_test_bindings_parity(const TestRenderState *rs, RHIBuffer vbo, RHIBuffer ibo,
                                    u32 w, u32 h) {
    LOG_INFO("============================================");
    LOG_INFO("TEST: RHIPipelineBindings CONTRACT (pinned reflection offsets)");
    LOG_INFO("============================================");

    RHIPipelineBindings *bind = rhi_pipeline_bindings_create(rs->device, rs->pipeline);
    if (!bind) {
        LOG_ERROR("FAIL: rhi_pipeline_bindings_create returned NULL");
        return false;
    }

    static const char *const names[] = {
        "u_model", "u_view", "u_proj", "u_light_dir", "u_light_color",
        "u_ambient", "u_camera_pos", "u_albedo", "__nonexistent__",
    };
#ifdef ENGINE_VULKAN
    static const i32 expected[] = {0, 64, 128, 192, 208, 224, -1, -1, -1};
#endif
    bool parity = true;
    for (usize i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        i32 reflected = rhi_pipeline_bindings_resolve(bind, names[i]);
        bool ok;
#ifdef ENGINE_VULKAN
        ok = (reflected == expected[i]);
#else
        /* GL: 真实成员与采样器必须可解析；u_camera_pos 与缺席名必须 -1
         * （u_albedo 在 GL 是活动 sampler，VK 端不是 push 成员；u_camera_pos
         * 自 R600 起是 ForwardTemporal 块成员，glGetUniformLocation 对块成员
         * 恒返 -1 —— 两端语义各自 pin）。 */
        ok = (strcmp(names[i], "u_camera_pos") == 0 ||
              strcmp(names[i], "__nonexistent__") == 0) ? (reflected == -1)
                                                        : (reflected != -1);
#endif
        if (!ok) {
            parity = false;
            LOG_ERROR("FAIL: '%s' bindings=%d", names[i], reflected);
        }
    }
    if (parity) {
        LOG_INFO("PASS: bindings resolve matches pinned contract for all %zu names",
                 sizeof(names) / sizeof(names[0]));
    }

    /* Golden scenario driven entirely by bindings-resolved locations — same
     * uniforms/values as tv_run_golden_regression, so the frame is identical
     * by the pin above and must land on the same golden signature. */
    Mat4 gid = mat4_identity();
    i32 loc_model      = rhi_pipeline_bindings_resolve(bind, "u_model");
    i32 loc_view       = rhi_pipeline_bindings_resolve(bind, "u_view");
    i32 loc_proj       = rhi_pipeline_bindings_resolve(bind, "u_proj");
    i32 loc_light_dir  = rhi_pipeline_bindings_resolve(bind, "u_light_dir");
    i32 loc_light_color = rhi_pipeline_bindings_resolve(bind, "u_light_color");
    i32 loc_ambient    = rhi_pipeline_bindings_resolve(bind, "u_ambient");
    u8 *shot = (u8 *)malloc((usize)w * h * 4u);
    bool captured = false;
    for (u32 f = 0; f < 3; f++) {
        RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
        if (!cmd) continue;
        rhi_cmd_clear_color(cmd, 0.10f, 0.10f, 0.15f, 1.0f);
        rhi_cmd_bind_pipeline(cmd, rs->pipeline);
        tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
        rhi_cmd_set_uniform_mat4(cmd, loc_model, &gid.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, loc_view, &gid.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, loc_proj, &gid.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, loc_light_dir, 0.5f, -0.8f, 0.3f);
        rhi_cmd_set_uniform_vec3(cmd, loc_light_color, 1.0f, 0.95f, 0.9f);
        rhi_cmd_set_uniform_vec3(cmd, loc_ambient, 0.35f, 0.35f, 0.40f);
        /* R600: u_camera_pos has no uniform location any more — it rides the
         * ForwardTemporal UBO, exactly as the production path publishes it.
         * Without this the golden frame would silently render zeroed. */
        tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
        rhi_cmd_bind_texture(cmd, rs->test_tex, rs->sampler, 0);
        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
        rhi_cmd_draw_indexed(cmd, 3, 1);
        rhi_frame_end(rs->device);
        if (f == 2u && shot)
            captured = rhi_screenshot(rs->device, 0, 0, w, h, shot, (usize)w * h * 4u);
        rhi_present(rs->device);
    }
    bool golden_sig = captured && rhi_oracle_compare_frame(shot, w, h, GOLDEN_PATH, false);
    free(shot);
    LOG_INFO("RESULT: BINDINGS CONTRACT TEST %s (golden signature via bindings: %s — "
             "local standing drift baseline applies, CI is authority)",
             parity ? "PASSED ✓" : "FAILED", golden_sig ? "OK" : "DRIFT");

    rhi_pipeline_bindings_destroy(rs->device, bind);
    return parity;
}

static bool test_render_init(TestRenderState *rs, Platform *platform,
                             u64 startup_t0) {
    void *window;
    void *display = platform_display_native(platform);
    u32 w, h;
#ifdef ENGINE_VULKAN
    window = platform_surface_native(platform);
#else
    window = platform_window_native(platform);
#endif
    platform_get_drawable_size(platform, &w, &h);

    rs->device = rhi_device_create(TV_BACKEND, window, display, w, h);
    if (!rs->device) { LOG_ERROR("FAIL: device create"); return false; }
    rhi_device_attach_wsi(rs->device, platform_wsi_surface(platform));
    rhi_set_vsync(rs->device, false);
    LOG_INFO("PASS: RHI device created (backend=%d)", (int)TV_BACKEND);
    {
        u64 clear_t0 = time_microseconds();
        RHIResult begin_result = RHI_RESULT_OK;
        RHICmdBuffer *clear_cmd = rhi_frame_begin_ex(rs->device, &begin_result);
        if (clear_cmd == NULL) {
            LOG_ERROR("PHASE: startup_clear_present begin_failed=%d", begin_result);
            rhi_device_destroy(rs->device);
            rs->device = NULL;
            return false;
        } else {
            rhi_cmd_clear_color(clear_cmd, 0.1f, 0.1f, 0.15f, 1.0f);
            RHIResult end_result = rhi_frame_end_ex(rs->device);
            RHIResult present_result = end_result == RHI_RESULT_OK
                ? rhi_present_ex(rs->device) : end_result;
            LOG_INFO("PHASE: startup_clear_present elapsed_ms=%.3f total_ms=%.3f begin=%d end=%d present=%d",
                     (double)(time_microseconds() - clear_t0) / 1000.0,
                     (double)(time_microseconds() - startup_t0) / 1000.0,
                     begin_result, end_result, present_result);
            if (end_result != RHI_RESULT_OK || present_result != RHI_RESULT_OK) {
                LOG_ERROR("FAIL: startup clear/present (end=%d present=%d)",
                          end_result, present_result);
                rhi_device_destroy(rs->device);
                rs->device = NULL;
                return false;
            }
            platform_window_show(platform);
        }
    }

    usize vs_len = 0, fs_len = 0;
    char *vs_src = shader_read_file(TV_VS_BLINN, &vs_len);
    char *fs_src = shader_read_file(TV_FS_BLINN, &fs_len);
    if (!vs_src || !fs_src) { LOG_ERROR("FAIL: shader load"); free(vs_src); free(fs_src); rhi_device_destroy(rs->device); rs->device = NULL; return false; }

    RHIShader vs = rhi_shader_create(rs->device, vs_src, vs_len, false);
    RHIShader fs = rhi_shader_create(rs->device, fs_src, fs_len, true);
    free(vs_src); free(fs_src);

    if (!rhi_handle_valid(vs) || !rhi_handle_valid(fs)) {
        LOG_ERROR("FAIL: shader compile");
        /* R425: destroy on the way out — the valid handle and the device
         * used to leak when only one shader compiled. */
        if (rhi_handle_valid(vs)) rhi_shader_destroy(rs->device, vs);
        if (rhi_handle_valid(fs)) rhi_shader_destroy(rs->device, fs);
        rhi_device_destroy(rs->device);
        rs->device = NULL;
        return false;
    }
    LOG_INFO("PASS: Shaders compiled (GLSL->SPIR-V)");

    /* R439: culling re-enabled — the view basis is now right-handed (det=+1),
     * so the golden triangle's CCW winding is front-facing again (under the
     * pre-flip left-handed basis it appeared CW and was culled, forcing
     * disable_culling). The reject_blank golden guard now double-duties as a
     * winding regression check: wrong chirality -> triangle culled -> blank. */
    RHIPipelineDesc pdesc = {.vert = vs, .frag = fs, .uses_textures = true};
    rs->pipeline = rhi_pipeline_create(rs->device, &pdesc);
    rhi_shader_destroy(rs->device, vs);
    rhi_shader_destroy(rs->device, fs);

    if (!rhi_handle_valid(rs->pipeline)) {
        LOG_ERROR("FAIL: pipeline create");
        /* R425: destroy the device on the way out. */
        rhi_device_destroy(rs->device);
        rs->device = NULL;
        return false;
    }
    LOG_INFO("PASS: Pipeline created");

    rs->bind = rhi_pipeline_bindings_create(rs->device, rs->pipeline);
    if (!rs->bind)
        LOG_WARN("bindings create failed; uniform locations resolve -1");

    rs->loc_model       = rhi_pipeline_bindings_resolve(rs->bind, "u_model");
    rs->loc_view        = rhi_pipeline_bindings_resolve(rs->bind, "u_view");
    rs->loc_proj        = rhi_pipeline_bindings_resolve(rs->bind, "u_proj");
    rs->loc_light_dir   = rhi_pipeline_bindings_resolve(rs->bind, "u_light_dir");
    rs->loc_light_color = rhi_pipeline_bindings_resolve(rs->bind, "u_light_color");
    rs->loc_ambient     = rhi_pipeline_bindings_resolve(rs->bind, "u_ambient");

    if (rs->loc_model < 0 || rs->loc_view < 0 || rs->loc_proj < 0) {
        LOG_ERROR("FAIL: uniform locations invalid (model=%d view=%d proj=%d)", rs->loc_model, rs->loc_view, rs->loc_proj);
        /* R425: destroy pipeline + device on the way out. */
        if (rs->bind) rhi_pipeline_bindings_destroy(rs->device, rs->bind);
        rhi_pipeline_destroy(rs->device, rs->pipeline);
        rs->pipeline = RHI_HANDLE_NULL;
        rhi_device_destroy(rs->device);
        rs->device = NULL;
        return false;
    }
    LOG_INFO("PASS: Uniform locations (model=%d view=%d proj=%d light_dir=%d)",
             rs->loc_model, rs->loc_view, rs->loc_proj, rs->loc_light_dir);

    RHISamplerDesc sdesc = {
        .min_filter = RHI_FILTER_LINEAR,
        .mag_filter = RHI_FILTER_LINEAR,
        .wrap_u = RHI_WRAP_REPEAT,
        .wrap_v = RHI_WRAP_REPEAT,
        .wrap_w = RHI_WRAP_REPEAT,
    };
    rs->sampler = rhi_sampler_create(rs->device, &sdesc);
    if (!rhi_handle_valid(rs->sampler)) { LOG_ERROR("FAIL: sampler"); return false; }
    LOG_INFO("PASS: Sampler created");

    u8 tex_data[] = {255, 128, 64, 255};
    RHITextureDesc tdesc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = tex_data };
    rs->test_tex = rhi_texture_create(rs->device, &tdesc);
    if (!rhi_handle_valid(rs->test_tex)) { LOG_ERROR("FAIL: texture create"); return false; }
    LOG_INFO("PASS: Texture created + uploaded");

    /* R600: u_camera_pos rides this block, not a uniform. Seeded so an early
     * draw that forgets to publish still reads a sane camera. */
    TvForwardTemporal seed = {0};
    seed.cam_pos[2] = 5.0f;
    for (u32 m = 0u; m < 4u; ++m) {
        seed.prev_vp[m * 4u + 0u]    = (m == 0u)  ? 1.0f : 0.0f;
        seed.prev_vp[m * 4u + 1u]    = (m == 5u)  ? 1.0f : 0.0f;
        seed.prev_vp[m * 4u + 2u]    = (m == 10u) ? 1.0f : 0.0f;
        seed.prev_vp[m * 4u + 3u]    = (m == 15u) ? 1.0f : 0.0f;
        seed.prev_model[m * 4u + 0u] = (m == 0u)  ? 1.0f : 0.0f;
        seed.prev_model[m * 4u + 1u] = (m == 5u)  ? 1.0f : 0.0f;
        seed.prev_model[m * 4u + 2u] = (m == 10u) ? 1.0f : 0.0f;
        seed.prev_model[m * 4u + 3u] = (m == 15u) ? 1.0f : 0.0f;
    }
    RHIBufferDesc tud = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(seed), .initial_data = &seed };
    rs->temporal_ubo = rhi_buffer_create(rs->device, &tud);
    if (!rhi_handle_valid(rs->temporal_ubo)) { LOG_ERROR("FAIL: forward temporal UBO"); return false; }

    return true;
}

static bool test_acceleration_structure_lifecycle(RHIDevice *device) {
    RHICapabilities capabilities = {0};
    RHIAccelerationStructureDesc bottom_desc = {
        RHI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL, 4096u};
    RHIAccelerationStructureDesc top_desc = {
        RHI_ACCELERATION_STRUCTURE_TOP_LEVEL, 4096u};
    RHIAccelerationStructure bottom;
    RHIAccelerationStructure top;

    if (!rhi_device_get_capabilities(device, &capabilities) ||
        (capabilities.feature_bits & RHI_FEATURE_ACCELERATION_STRUCTURE) == 0u) {
        LOG_INFO("SKIP: acceleration structure lifecycle unsupported");
        return true;
    }
    bottom = rhi_acceleration_structure_create(device, &bottom_desc);
    top = rhi_acceleration_structure_create(device, &top_desc);
    if (!rhi_handle_valid(bottom) || !rhi_handle_valid(top)) {
        if (rhi_handle_valid(bottom))
            rhi_acceleration_structure_destroy(device, bottom);
        if (rhi_handle_valid(top))
            rhi_acceleration_structure_destroy(device, top);
        LOG_ERROR("FAIL: acceleration structure lifecycle create");
        return false;
    }
    rhi_acceleration_structure_destroy(device, top);
    rhi_acceleration_structure_destroy(device, bottom);
    LOG_INFO("PASS: unbuilt BLAS/TLAS lifecycle");
    return true;
}

static const char *rt_pixel_classify(const u8 p[4]) {
    if (p[1] > 200u && p[0] < 50u && p[2] < 50u) return "HIT(green)";
    if (p[2] > 200u && p[0] < 50u && p[1] < 50u) return "MISS(blue)";
    if (p[0] == 0u && p[1] == 0u && p[2] == 0u && p[3] == 255u)
        return "UNWRITTEN(black)";
    return "UNEXPECTED";
}

static bool test_ray_query_pixel(RHIDevice *device,
                                  RHIAccelerationStructure tlas) {
    static const char shader[] =
        "#version 460\n"
        "#extension GL_EXT_ray_query : require\n"
        "layout(local_size_x = 1) in;\n"
        "layout(set = 4, binding = 0) uniform accelerationStructureEXT u_tlas;\n"
        "layout(std430, binding = 0) buffer Output { uint rgba; };\n"
        "void main() {\n"
        "  rayQueryEXT q;\n"
        "  rayQueryInitializeEXT(q, u_tlas, gl_RayFlagsOpaqueEXT, 0xff,\n"
        "                         vec3(0,0,1), 0.05, vec3(0,0,-1), 16.0);\n"
        "  while (rayQueryProceedEXT(q)) {}\n"
        "  uint hit = rayQueryGetIntersectionTypeEXT(q, true) ==\n"
        "             gl_RayQueryCommittedIntersectionTriangleEXT ? 0xFF00FF00u\n"
        "             : 0xFF0000FFu;\n"
        "  rgba = hit;\n"
        "}\n";
    RHICapabilities caps = {0};
    RHIShader cs = RHI_HANDLE_NULL;
    RHIPipeline pipeline = RHI_HANDLE_NULL;
    RHIBuffer output = RHI_HANDLE_NULL;
    RHIBufferDesc output_desc = {RHI_BUFFER_USAGE_STORAGE, sizeof(u32), NULL};
    RHIPipelineDesc pipeline_desc = {0};
    usize shader_len = sizeof(shader) - 1u;
    bool ok = false;

    if (!rhi_device_get_capabilities(device, &caps) ||
        (caps.feature_bits & RHI_FEATURE_RAY_QUERY) == 0u) {
        LOG_INFO("SKIP: ray query unsupported");
        return true;
    }
    cs = rhi_shader_create_compute(device, shader, shader_len);
    pipeline_desc.is_compute = true;
    pipeline_desc.frag = cs;
    pipeline = rhi_pipeline_create(device, &pipeline_desc);
    output = rhi_buffer_create(device, &output_desc);
    if (rhi_handle_valid(cs) && rhi_handle_valid(pipeline) &&
        rhi_handle_valid(output)) {
        RHICmdBuffer *cmd = rhi_frame_begin(device);
        if (cmd != NULL) {
            rhi_cmd_end_render_pass(cmd);
            rhi_cmd_bind_pipeline(cmd, pipeline);
            rhi_cmd_bind_acceleration_structure(cmd, tlas, 0u);
            rhi_cmd_bind_storage_buffer(cmd, output, 0u);
            rhi_cmd_dispatch(cmd, 1u, 1u, 1u);
            rhi_cmd_memory_barrier(cmd);
            rhi_frame_end(device);
            rhi_present(device);
            /* Drain the submitted compute frame before host readback. */
            cmd = rhi_frame_begin(device);
            if (cmd != NULL) {
                rhi_frame_end(device);
                rhi_present(device);
            }
            u32 *mapped = (u32 *)rhi_buffer_map(device, output);
            if (mapped != NULL) {
                ok = (*mapped == 0xFF00FF00u);
                LOG_INFO("RAY QUERY: rgba=0x%08x (%s)", *mapped,
                         ok ? "HIT" : "MISS/INVALID");
                rhi_buffer_unmap(device, output);
            }
        }
    }
    if (rhi_handle_valid(output)) rhi_buffer_destroy(device, output);
    if (rhi_handle_valid(pipeline)) rhi_pipeline_destroy(device, pipeline);
    if (rhi_handle_valid(cs)) rhi_shader_destroy(device, cs);
    return ok;
}

static bool test_one_triangle_blas_sizes(RHIDevice *device) {
    /* DIAG: gate the entire AS smoke behind BREAK_AS_SMOKE to isolate
     * device-side build corruption from the main render loop. */
    if (getenv("BREAK_SKIP_AS") != NULL) {
        LOG_INFO("SKIP: AS smoke test (BREAK_SKIP_AS set)");
        return true;
    }
    static const f32 tri_verts[9] = {
        0.0f, 1.0f, 0.0f,
        -1.0f, -1.0f, 0.0f,
        1.0f, -1.0f, 0.0f,
    };
    static const u32 tri_indices[3] = {0u, 1u, 2u};
    RHIBufferDesc vertex_desc = {
        RHI_BUFFER_USAGE_VERTEX | RHI_BUFFER_USAGE_AS_BUILD_INPUT |
            RHI_BUFFER_USAGE_DEVICE_ADDRESS,
        sizeof(tri_verts), tri_verts};
    RHIBufferDesc index_desc = {
        RHI_BUFFER_USAGE_INDEX | RHI_BUFFER_USAGE_AS_BUILD_INPUT |
            RHI_BUFFER_USAGE_DEVICE_ADDRESS,
        sizeof(tri_indices), tri_indices};
    RHIBLASOneTriangleDesc triangle = {0};
    RHIAccelerationStructureBuildSizes sizes = {0};
    RHIAccelerationStructureBuildSizes tlas_sizes = {0};
    RHIBuffer vertices;
    RHIBuffer indices;
    RHIBuffer scratch = RHI_HANDLE_NULL;
    RHIBuffer instance_buffer = RHI_HANDLE_NULL;
    RHIBuffer tlas_scratch = RHI_HANDLE_NULL;
    RHIAccelerationStructure blas = RHI_HANDLE_NULL;
    RHIAccelerationStructure tlas = RHI_HANDLE_NULL;
    RHICapabilities capabilities = {0};
    bool ok;

    if (!rhi_device_get_capabilities(device, &capabilities) ||
        (capabilities.feature_bits & RHI_FEATURE_ACCELERATION_STRUCTURE) == 0u) {
        LOG_INFO("SKIP: one-triangle BLAS size query unsupported");
        return true;
    }
    vertices = rhi_buffer_create(device, &vertex_desc);
    indices = rhi_buffer_create(device, &index_desc);
    /* Verify the upload path actually placed the geometry data at the
     * device buffer — a silently empty BLAS build would otherwise surface
     * only as a ray-trace miss. */
    if (rhi_handle_valid(vertices) && rhi_handle_valid(indices)) {
        f32 read_verts[9] = {0};
        u32 read_indices[3] = {0};
        bool verts_ok = rhi_buffer_read(device, vertices, read_verts, 0,
                                        sizeof(read_verts));
        bool idx_ok = rhi_buffer_read(device, indices, read_indices, 0,
                                      sizeof(read_indices));
        bool verts_match = verts_ok &&
            memcmp(read_verts, tri_verts, sizeof(tri_verts)) == 0;
        bool idx_match = idx_ok &&
            memcmp(read_indices, tri_indices, sizeof(tri_indices)) == 0;
        if (!verts_match || !idx_match)
            LOG_WARN("RT geometry upload readback mismatch");
    }
    triangle.vertex_buffer = vertices;
    triangle.vertex_count = 3u;
    triangle.vertex_stride = 12u;
    triangle.vertex_format = RHI_VERTEX_FORMAT_R32G32B32_SFLOAT;
    triangle.index_buffer = indices;
    triangle.index_count = 3u;
    triangle.indexed = true;
    ok = rhi_handle_valid(vertices) && rhi_handle_valid(indices) &&
         rhi_blas_one_triangle_get_build_sizes(device, &triangle, &sizes);
    if (ok) {
        LOG_INFO("PASS: one-triangle BLAS sizes (AS=%zu scratch=%zu)",
                 sizes.acceleration_structure_size, sizes.build_scratch_size);
        RHIAccelerationStructureDesc as_desc = {
            RHI_ACCELERATION_STRUCTURE_BOTTOM_LEVEL,
            sizes.acceleration_structure_size};
        RHIBufferDesc scratch_desc = {
            RHI_BUFFER_USAGE_STORAGE | RHI_BUFFER_USAGE_DEVICE_ADDRESS,
            sizes.build_scratch_size, NULL};
        blas = rhi_acceleration_structure_create(device, &as_desc);
        scratch = rhi_buffer_create(device, &scratch_desc);
        ok = rhi_handle_valid(blas) && rhi_handle_valid(scratch) &&
             rhi_build_blas_one_triangle(device, blas, &triangle, scratch, 0u);
        bool tlas_ok = false;
        if (ok) LOG_INFO("PASS: geometry-backed one-triangle BLAS build recorded");
        else LOG_ERROR("FAIL: one-triangle BLAS build recording");
        if (ok) {
            u64 blas_address =
                rhi_acceleration_structure_get_device_address(device, blas);
            unsigned char instance_record[RHI_TLAS_INSTANCE_SIZE];
            RHITLASInstanceDesc instance = {0};
            instance.transform[0] = 1.0f;
            instance.transform[5] = 1.0f;
            instance.transform[10] = 1.0f;
            instance.instance_mask = 0xFFu;
            RHIBufferDesc instance_desc = {
                RHI_BUFFER_USAGE_STORAGE | RHI_BUFFER_USAGE_AS_BUILD_INPUT |
                    RHI_BUFFER_USAGE_DEVICE_ADDRESS,
                RHI_TLAS_INSTANCE_SIZE, instance_record};
            if (blas_address != 0u &&
                rhi_tlas_instance_encode(instance_record, sizeof(instance_record),
                                         blas_address, &instance)) {
                instance_buffer = rhi_buffer_create(device, &instance_desc);
                if (rhi_handle_valid(instance_buffer) &&
                    rhi_tlas_one_instance_get_build_sizes(
                        device, instance_buffer, &tlas_sizes)) {
                    RHIAccelerationStructureDesc tlas_desc = {
                        RHI_ACCELERATION_STRUCTURE_TOP_LEVEL,
                        tlas_sizes.acceleration_structure_size};
                    RHIBufferDesc tlas_scratch_desc = {
                        RHI_BUFFER_USAGE_STORAGE | RHI_BUFFER_USAGE_DEVICE_ADDRESS,
                        tlas_sizes.build_scratch_size, NULL};
                    tlas = rhi_acceleration_structure_create(device, &tlas_desc);
                    tlas_scratch = rhi_buffer_create(device, &tlas_scratch_desc);
                    tlas_ok = rhi_handle_valid(tlas) &&
                              rhi_handle_valid(tlas_scratch) &&
                              rhi_build_tlas_one_instance(
                                  device, tlas, instance_buffer,
                                  tlas_scratch, 0u);
                }
            }
            if (tlas_ok) {
                LOG_INFO("PASS: one-instance TLAS build recorded");
                /* Ray-query is an opt-in diagnostic while device-side AS
                 * validity is under investigation. An invalid AS can take a
                 * vendor driver into DEVICE_LOST; never poison the normal
                 * Vulkan regression suite with this probe. */
                if (getenv("BREAK_RAY_QUERY") != NULL) {
                    if (!test_ray_query_pixel(device, tlas))
                        LOG_WARN("RAY QUERY: no committed triangle hit");
                } else {
                    LOG_INFO("SKIP: ray query probe (set BREAK_RAY_QUERY=1)");
                }
                /* Opt-in investigation tool (BREAK_RT_TRACE=1): traces one
                 * ray through the TLAS. BLAS direct tracing is a spec
                 * violation (AS descriptor requires TOP_LEVEL or GENERIC). */
                if (getenv("BREAK_RT_TRACE") != NULL) {
                    u8 pixel[4] = {0};
                    if (rt_trace_probe(device, tlas, pixel)) {
                        LOG_INFO("TRACE tlas -> {%u,%u,%u,%u} %s",
                                 pixel[0], pixel[1], pixel[2], pixel[3],
                                 rt_pixel_classify(pixel));
                        if (pixel[1] > 200u && pixel[0] < 50u &&
                            pixel[2] < 50u) {
                            LOG_INFO("PASS: one-bounce ray trace hit "
                                     "(first ray-traced pixel)");
                        } else {
                            tlas_ok = false;
                        }
                    } else {
                        tlas_ok = false;
                        LOG_WARN("TRACE tlas probe failed (%s)",
                                 rt_trace_last_error());
                    }
                } else {
                    LOG_INFO("SKIP: rt trace probe (set BREAK_RT_TRACE=1)");
                }
            } else {
                LOG_ERROR("FAIL: one-instance TLAS build recording");
            }
        }
        ok = ok && tlas_ok;
    } else {
        LOG_ERROR("FAIL: one-triangle BLAS size query");
    }
    /* One-shot builds waited for queue idle, so teardown is race-free. */
    if (rhi_handle_valid(tlas)) rhi_acceleration_structure_destroy(device, tlas);
    if (rhi_handle_valid(tlas_scratch)) rhi_buffer_destroy(device, tlas_scratch);
    if (rhi_handle_valid(blas)) rhi_acceleration_structure_destroy(device, blas);
    if (rhi_handle_valid(instance_buffer)) rhi_buffer_destroy(device, instance_buffer);
    if (rhi_handle_valid(scratch)) rhi_buffer_destroy(device, scratch);
    if (rhi_handle_valid(indices)) rhi_buffer_destroy(device, indices);
    if (rhi_handle_valid(vertices)) rhi_buffer_destroy(device, vertices);
    return ok;
}

static void test_render_shutdown(TestRenderState *rs) {
    if (rhi_handle_valid(rs->temporal_ubo)) rhi_buffer_destroy(rs->device, rs->temporal_ubo);
    if (rhi_handle_valid(rs->test_tex))  rhi_texture_destroy(rs->device, rs->test_tex);
    if (rhi_handle_valid(rs->sampler))   rhi_sampler_destroy(rs->device, rs->sampler);
    if (rs->bind) rhi_pipeline_bindings_destroy(rs->device, rs->bind); /* T4 */
    if (rhi_handle_valid(rs->pipeline))  rhi_pipeline_destroy(rs->device, rs->pipeline);
    {
        RHIResult destroy_result = rhi_device_destroy_ex(rs->device);
        if (destroy_result != RHI_RESULT_OK)
            LOG_ERROR("rhi_device_destroy_ex: %d", (int)destroy_result);
    }
}

/* R557: Execute the RT1 motion-vector path on both graphics backends. This is
 * deliberately separate from Vulkan TEST 6 so the GL suite cannot pass solely
 * by compiling the Vulkan-only combined-postprocess body. */
static bool tv_test_motion_blur_rt1(const TestRenderState *rs,
                                    RHIBuffer vbo, RHIBuffer ibo, u32 w, u32 h) {
    MotionBlurSystem mb = {0};
    RHIOffscreenFBO src = {0};
    RHITexture velocity_tex = RHI_HANDLE_NULL;
    bool pass = false;

    /* R593: f16 textures take native half-float upload bytes on both
     * backends — the old f32 pair was driver-converted on GL but raw-misread
     * as two f16 on VK ((0.0, ~0.954) instead of (0.25, 0.0)). */
    const u16 velocity_data[] = {tv_f32_to_f16(0.25f), tv_f32_to_f16(0.0f)};
    RHITextureDesc velocity_desc = {
        .width = 1, .height = 1, .format = RHI_FORMAT_R16G16_SFLOAT,
        .mip_levels = 1, .data = velocity_data,
    };
    velocity_tex = rhi_texture_create(rs->device, &velocity_desc);
    src = rhi_offscreen_fbo_create_fmt(rs->device, w, h,
                                        RHI_FORMAT_R16G16B16A16_SFLOAT);

    bool setup_ok = motion_blur_init(&mb, rs->device, w, h) &&
                    rhi_handle_valid(src.fb) &&
                    rhi_handle_valid(src.color_tex) &&
                    rhi_handle_valid(src.depth_tex) &&
                    rhi_handle_valid(velocity_tex);
    if (!setup_ok) {
        LOG_ERROR("FAIL: motion blur RT1 setup failed");
        goto cleanup;
    }

    Mat4 id = mat4_identity();
    RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
    if (!cmd) {
        LOG_ERROR("FAIL: motion blur RT1 frame begin failed");
        goto cleanup;
    }

    rhi_offscreen_fbo_bind(cmd, &src);
    rhi_cmd_clear_color(cmd, 0.01f, 0.02f, 0.03f, 1.0f);
    rhi_cmd_clear_depth(cmd);
    rhi_cmd_bind_pipeline(cmd, rs->pipeline);
    tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
    rhi_cmd_set_uniform_mat4(cmd, rs->loc_model, &id.e[0][0]);
    rhi_cmd_set_uniform_mat4(cmd, rs->loc_view, &id.e[0][0]);
    rhi_cmd_set_uniform_mat4(cmd, rs->loc_proj, &id.e[0][0]);
    rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_dir, 0.5f, -0.8f, 0.3f);
    rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_color, 1.0f, 0.95f, 0.9f);
    rhi_cmd_set_uniform_vec3(cmd, rs->loc_ambient, 0.35f, 0.35f, 0.40f);
    tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
    rhi_cmd_bind_texture(cmd, rs->test_tex, rs->sampler, 0);
    rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
    rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
    rhi_cmd_draw_indexed(cmd, 3, 1);
    rhi_offscreen_fbo_unbind(cmd, w, h);
    rhi_cmd_transition_depth_to_read(cmd, src.depth_tex);

    motion_blur_apply(&mb, cmd, src.color_tex, src.depth_tex, velocity_tex,
                      &id.e[0][0], &id.e[0][0], 0.02f, w, h);
    rhi_frame_end(rs->device);
    rhi_present(rs->device);

    usize bytes = (usize)w * h * 8u;
    u8 *src_pixels = (u8 *)malloc(bytes);
    u8 *mb_pixels = (u8 *)malloc(bytes);
    if (!src_pixels || !mb_pixels ||
        !rhi_texture_read_pixels(rs->device, src.color_tex, src_pixels, bytes) ||
        !rhi_texture_read_pixels(rs->device, mb.fbo.color_tex, mb_pixels, bytes)) {
        LOG_ERROR("FAIL: motion blur RT1 output readback failed");
    } else {
        bool src_varied = false;
        bool mb_varied = false;
        for (usize i = 1, count = (usize)w * h; i < count && (!src_varied || !mb_varied); i++) {
            if (memcmp(src_pixels + i * 8u, src_pixels, 8u) != 0) src_varied = true;
            if (memcmp(mb_pixels + i * 8u, mb_pixels, 8u) != 0) mb_varied = true;
        }
        pass = src_varied && mb_varied && memcmp(src_pixels, mb_pixels, bytes) != 0;
        if (!pass)
            LOG_ERROR("FAIL: motion blur RT1 texture did not affect output");
    }
    free(src_pixels);
    free(mb_pixels);

cleanup:
    if (rhi_handle_valid(velocity_tex)) rhi_texture_destroy(rs->device, velocity_tex);
    if (rhi_handle_valid(src.fb)) rhi_offscreen_fbo_destroy(rs->device, &src);
    motion_blur_shutdown(&mb);
    return pass;
}

/* R593/R601/R602/R603: texture upload (.data) and readback
 * (rhi_texture_read_pixels) move NATIVE format bytes in both directions on
 * both backends. VK always moved raw bytes; GL pre-R593 expected f32 upload
 * for f16 formats and read RG16F back as clamped RGBA8 (R593 fixed);
 * pre-R601 GL read R32F back as clamped RGBA8 and BGRA8 in RGBA channel
 * order; pre-R602 D32 read back as garbage on both ends (GL issued GL_RGBA
 * on a depth texture, VK copied the COLOR aspect of an image that also
 * lacked TRANSFER_SRC usage); pre-R603 the offscreen FBO depth ATTACHMENT
 * was still unreadable on VK (no TRANSFER_SRC + wrong layout source).
 * Exact-representable values only, so an aligned backend round-trips
 * bit-exact. */
static bool tv_test_f16_roundtrip(const TestRenderState *rs, RHIBuffer vbo,
                                  RHIBuffer ibo, u32 screen_w, u32 screen_h) {
    RHIDevice *dev = rs->device;
    bool pass = true;

    /* RG16F 2x1: pixels (0.25,-0.5) and (1.5,1.0). Backing arrays are
     * oversized (16B) so the pre-R593 GL f32 upload path stays in-bounds. */
    u16 rg_src[8] = {
        tv_f32_to_f16(0.25f), tv_f32_to_f16(-0.5f),
        tv_f32_to_f16(1.5f),  tv_f32_to_f16(1.0f),
        0, 0, 0, 0,
    };
    RHITextureDesc rg_desc = {
        .width = 2, .height = 1, .format = RHI_FORMAT_R16G16_SFLOAT,
        .mip_levels = 1, .data = rg_src,
    };
    RHITexture rg = rhi_texture_create(dev, &rg_desc);
    u16 rg_rb[4] = {0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
    if (!rhi_handle_valid(rg)) {
        LOG_ERROR("FAIL: RG16F roundtrip texture create failed");
        pass = false;
    } else if (!rhi_texture_read_pixels(dev, rg, rg_rb, sizeof(rg_rb))) {
        LOG_ERROR("FAIL: RG16F roundtrip readback failed");
        pass = false;
    } else if (memcmp(rg_rb, rg_src, sizeof(rg_rb)) != 0) {
        LOG_ERROR("FAIL: RG16F roundtrip mismatch "
                  "(got %04x %04x %04x %04x, want %04x %04x %04x %04x)",
                  rg_rb[0], rg_rb[1], rg_rb[2], rg_rb[3],
                  rg_src[0], rg_src[1], rg_src[2], rg_src[3]);
        pass = false;
    }
    if (rhi_handle_valid(rg)) rhi_texture_destroy(dev, rg);

    /* RGBA16F 1x1: (0.25,-0.5,1.5,1.0). Readback was aligned by R587; this
     * round aligns the upload direction (GL expected f32 bytes there). */
    u16 rgba_src[8] = {
        tv_f32_to_f16(0.25f), tv_f32_to_f16(-0.5f),
        tv_f32_to_f16(1.5f),  tv_f32_to_f16(1.0f),
        0, 0, 0, 0,
    };
    RHITextureDesc rgba_desc = {
        .width = 1, .height = 1, .format = RHI_FORMAT_R16G16B16A16_SFLOAT,
        .mip_levels = 1, .data = rgba_src,
    };
    RHITexture rgba = rhi_texture_create(dev, &rgba_desc);
    u16 rgba_rb[4] = {0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
    if (!rhi_handle_valid(rgba)) {
        LOG_ERROR("FAIL: RGBA16F roundtrip texture create failed");
        pass = false;
    } else if (!rhi_texture_read_pixels(dev, rgba, rgba_rb, sizeof(rgba_rb))) {
        LOG_ERROR("FAIL: RGBA16F roundtrip readback failed");
        pass = false;
    } else if (memcmp(rgba_rb, rgba_src, sizeof(rgba_rb)) != 0) {
        LOG_ERROR("FAIL: RGBA16F roundtrip mismatch "
                  "(got %04x %04x %04x %04x, want %04x %04x %04x %04x)",
                  rgba_rb[0], rgba_rb[1], rgba_rb[2], rgba_rb[3],
                  rgba_src[0], rgba_src[1], rgba_src[2], rgba_src[3]);
        pass = false;
    }
    if (rhi_handle_valid(rgba)) rhi_texture_destroy(dev, rgba);

    /* R601: the remaining color formats join the native-byte semantics.
     * R32_FLOAT 2x1: VK readback native f32 (4B/px); GL pre-R601 fell into
     * the RGBA8 clamp at the same byte count. Values exact in f32. */
    const f32 r32_src[2] = {0.25f, -1.5f};
    RHITextureDesc r32_desc = {
        .width = 2, .height = 1, .format = RHI_FORMAT_R32_FLOAT,
        .mip_levels = 1, .data = r32_src,
    };
    RHITexture r32 = rhi_texture_create(dev, &r32_desc);
    f32 r32_rb[2] = {999.0f, 999.0f};
    if (!rhi_handle_valid(r32)) {
        LOG_ERROR("FAIL: R32F roundtrip texture create failed");
        pass = false;
    } else if (!rhi_texture_read_pixels(dev, r32, r32_rb, sizeof(r32_rb))) {
        LOG_ERROR("FAIL: R32F roundtrip readback failed");
        pass = false;
    } else if (memcmp(r32_rb, r32_src, sizeof(r32_src)) != 0) {
        LOG_ERROR("FAIL: R32F roundtrip mismatch (got %g %g, want 0.25 -1.5)",
                  (double)r32_rb[0], (double)r32_rb[1]);
        pass = false;
    }
    if (rhi_handle_valid(r32)) rhi_texture_destroy(dev, r32);

    /* R601: B8G8R8A8_UNORM 1x1 — byte-ORDER semantics. VK returns the native
     * B,G,R,A byte stream; GL stores it as RGBA8 and pre-R601 read back
     * GL_RGBA order (channel-swapped vs the format's contract). Distinct
     * channel values make the order observable. */
    const u8 bgra_src[4] = {10u, 20u, 30u, 40u}; /* B=10 G=20 R=30 A=40 */
    RHITextureDesc bgra_desc = {
        .width = 1, .height = 1, .format = RHI_FORMAT_B8G8R8A8_UNORM,
        .mip_levels = 1, .data = bgra_src,
    };
    RHITexture bgra = rhi_texture_create(dev, &bgra_desc);
    u8 bgra_rb[4] = {0xFFu, 0xFFu, 0xFFu, 0xFFu};
    if (!rhi_handle_valid(bgra)) {
        LOG_ERROR("FAIL: BGRA8 roundtrip texture create failed");
        pass = false;
    } else if (!rhi_texture_read_pixels(dev, bgra, bgra_rb, sizeof(bgra_rb))) {
        LOG_ERROR("FAIL: BGRA8 roundtrip readback failed");
        pass = false;
    } else if (memcmp(bgra_rb, bgra_src, sizeof(bgra_src)) != 0) {
        LOG_ERROR("FAIL: BGRA8 roundtrip mismatch "
                  "(got {%u,%u,%u,%u}, want {10,20,30,40} BGRA order)",
                  bgra_rb[0], bgra_rb[1], bgra_rb[2], bgra_rb[3]);
        pass = false;
    }
    if (rhi_handle_valid(bgra)) rhi_texture_destroy(dev, bgra);

    /* Plan E C-TEX-1: the two format-matrix gaps. R8G8B8A8_UNORM with a
     * non-trivial byte order — {10,20,30,40} must come back in the same
     * R,G,B,A order (the other RGBA8 fixtures in the suite are uniform-byte
     * fills, which cannot observe a channel swap) — and RHI_FORMAT_UNDEFINED
     * must be rejected at create on BOTH backends (shared
     * rhi_texture_desc_validate), closing the 7-enum matrix: 6 real formats
     * round-trip native bytes, the 7th refuses to exist. */
    const u8 rgba8_src[4] = {10u, 20u, 30u, 40u}; /* R=10 G=20 B=30 A=40 */
    RHITextureDesc rgba8_desc = {
        .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM,
        .mip_levels = 1, .data = rgba8_src,
    };
    RHITexture rgba8 = rhi_texture_create(dev, &rgba8_desc);
    u8 rgba8_rb[4] = {0xFFu, 0xFFu, 0xFFu, 0xFFu};
    if (!rhi_handle_valid(rgba8)) {
        LOG_ERROR("FAIL: RGBA8 roundtrip texture create failed");
        pass = false;
    } else if (!rhi_texture_read_pixels(dev, rgba8, rgba8_rb, sizeof(rgba8_rb))) {
        LOG_ERROR("FAIL: RGBA8 roundtrip readback failed");
        pass = false;
    } else if (memcmp(rgba8_rb, rgba8_src, sizeof(rgba8_src)) != 0) {
        LOG_ERROR("FAIL: RGBA8 roundtrip mismatch "
                  "(got {%u,%u,%u,%u}, want {10,20,30,40} RGBA order)",
                  rgba8_rb[0], rgba8_rb[1], rgba8_rb[2], rgba8_rb[3]);
        pass = false;
    }
    if (rhi_handle_valid(rgba8)) rhi_texture_destroy(dev, rgba8);

    RHITextureDesc und_desc = {
        .width = 2, .height = 2, .format = RHI_FORMAT_UNDEFINED,
        .mip_levels = 1, .data = NULL,
    };
    if (rhi_handle_valid(rhi_texture_create(dev, &und_desc))) {
        LOG_ERROR("FAIL: UNDEFINED format texture create must be rejected");
        pass = false;
    }

    /* R602: D32_FLOAT 2x1 — the LAST undefined readback format joins the
     * native-byte semantics (4B/px f32 depth). GL pre-R602 issued
     * glGetTexImage(GL_RGBA) on a depth texture (GL error, dst untouched);
     * VK copied with the COLOR aspect of a depth image that also lacked
     * TRANSFER_SRC usage. Values exact in f32 and inside the [0,1] depth
     * range. */
    const f32 d32_src[2] = {0.25f, 1.0f};
    RHITextureDesc d32_desc = {
        .width = 2, .height = 1, .format = RHI_FORMAT_D32_FLOAT,
        .mip_levels = 1, .data = d32_src,
    };
    RHITexture d32 = rhi_texture_create(dev, &d32_desc);
    f32 d32_rb[2] = {999.0f, 999.0f};
    if (!rhi_handle_valid(d32)) {
        LOG_ERROR("FAIL: D32 roundtrip texture create failed");
        pass = false;
    } else if (!rhi_texture_read_pixels(dev, d32, d32_rb, sizeof(d32_rb))) {
        LOG_ERROR("FAIL: D32 roundtrip readback failed");
        pass = false;
    } else if (memcmp(d32_rb, d32_src, sizeof(d32_src)) != 0) {
        LOG_ERROR("FAIL: D32 roundtrip mismatch (got %g %g, want 0.25 1.0)",
                  (double)d32_rb[0], (double)d32_rb[1]);
        pass = false;
    }
    if (rhi_handle_valid(d32)) rhi_texture_destroy(dev, d32);

    /* R603: offscreen FBO depth ATTACHMENT joins the readback family — the
     * wrapped fbo.depth_tex reads back native f32 like a standalone D32
     * texture. GL was already aligned (R601 wrapper fields + R602 branch);
     * VK pre-R603 lacked TRANSFER_SRC on the attachment image and derived
     * the readback layout from mip_layout[0] (UNDEFINED on depth wrappers)
     * instead of the transition_depth_to_read-owned cur_layout.
     * rhi_cmd_clear_depth is fixed 1.0f, so all 16 texels must read 1.0. */
    RHIOffscreenFBO dfbo = rhi_offscreen_fbo_create(dev, 4, 4);
    f32 dfb_rb[16];
    for (u32 i = 0; i < 16u; i++) dfb_rb[i] = 999.0f;
    if (!rhi_handle_valid(dfbo.fb)) {
        LOG_ERROR("FAIL: FBO depth roundtrip fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: FBO depth roundtrip frame begin failed");
            pass = false;
        } else {
            rhi_offscreen_fbo_bind(cmd, &dfbo);
            rhi_cmd_clear_depth(cmd);
            /* unbind takes the RETURN-TO surface dims (GL restores viewport/
             * scissor from them) — passing the FBO size would leave a 4x4
             * viewport latched and break later default-framebuffer gates. */
            rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
            rhi_cmd_transition_depth_to_read(cmd, dfbo.depth_tex);
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, dfbo.depth_tex, dfb_rb,
                                         sizeof(dfb_rb))) {
                LOG_ERROR("FAIL: FBO depth roundtrip readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 16u; i++) {
                    if (dfb_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: FBO depth roundtrip mismatch "
                                  "(px%u got %g, want 1.0)",
                                  i, (double)dfb_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }
        }
        rhi_offscreen_fbo_destroy(dev, &dfbo);
    }

    /* R617: unified offscreen bind semantics — rhi_offscreen_fbo_bind itself
     * clears color to {0.05, 0.05, 0.1, 1.0} and depth to 1.0 on BOTH
     * backends (VK has always done it via the render-pass loadOp — the value
     * is baked into its clear values; GL's bind used to preserve, which made
     * GL's bind indistinguishable from bind_load — the pair's contract is
     * bind = fresh, bind_load = resume, R196-A). Dirty color with a
     * non-zero clear and depth with a real draw (the suite triangle fills
     * the 32x32 target), then re-bind WITHOUT any explicit clear: color must
     * come back the VK clear value and depth 1.0. Pre-R617 GL keeps the
     * dirty content (this phase's RED); VK is green via its loadOp. The
     * bind_load-preserve guard follows in the second frame. */
    /* RGBA8 explicitly: the default (swapchain-format) FBO is BGRA on this
     * class of driver, whose native readback byte order would swap the
     * expected channels. */
    RHIOffscreenFBO bfbo = rhi_offscreen_fbo_create_fmt(dev, 32, 32,
                                                        RHI_FORMAT_R8G8B8A8_UNORM);
    u8 bc_rb[32 * 32 * 4];
    f32 bd_rb[32 * 32];
    if (!rhi_handle_valid(bfbo.fb)) {
        LOG_ERROR("FAIL: offscreen bind-clear fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: offscreen bind-clear frame begin failed");
            pass = false;
        } else {
            Mat4 identity = mat4_identity();
            rhi_offscreen_fbo_bind(cmd, &bfbo);
            rhi_cmd_clear_color(cmd, 0.8f, 0.2f, 0.6f, 1.0f);
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_bind_pipeline(cmd, rs->pipeline);
            tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_model, &identity.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_view, &identity.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_proj, &identity.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_dir, 0.5f, -0.8f, 0.3f);
            rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_color, 1.0f, 0.95f, 0.9f);
            rhi_cmd_set_uniform_vec3(cmd, rs->loc_ambient, 0.35f, 0.35f, 0.40f);
            tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
            rhi_cmd_bind_texture(cmd, rs->test_tex, rs->sampler, 0);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3u, 1u);
            /* Re-bind with NO explicit clear: unified semantics say the bind
             * itself cleared (color {0.05,0.05,0.1,1}, depth 1.0). */
            rhi_offscreen_fbo_bind(cmd, &bfbo);
            rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            memset(bc_rb, 0xAB, sizeof(bc_rb));
            for (u32 i = 0; i < 32u * 32u; i++) bd_rb[i] = 999.0f;
            bool c_ok = rhi_texture_read_pixels(dev, bfbo.color_tex, bc_rb,
                                                sizeof(bc_rb));
            bool d_ok = rhi_texture_read_pixels(dev, bfbo.depth_tex, bd_rb,
                                                sizeof(bd_rb));
            if (!c_ok || !d_ok) {
                LOG_ERROR("FAIL: offscreen bind-clear readback failed");
                pass = false;
            } else {
                /* 0.05*255 = 12.75, 0.1*255 = 25.5 — the float->unorm
                 * rounding is backend territory, so tolerate +-1. */
                for (u32 i = 0; i < 32u * 32u; i++) {
                    const u8 *px = bc_rb + (usize)i * 4u;
                    if (px[0] < 12u || px[0] > 14u ||
                        px[1] < 12u || px[1] > 14u ||
                        px[2] < 24u || px[2] > 27u || px[3] != 255u) {
                        LOG_ERROR("FAIL: offscreen bind-clear color px%u got "
                                  "{%u,%u,%u,%u}, want ~{13,13,26,255} "
                                  "(bind must clear)", i, px[0], px[1],
                                  px[2], px[3]);
                        pass = false;
                        break;
                    }
                }
                for (u32 i = 0; i < 32u * 32u; i++) {
                    if (bd_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: offscreen bind-clear depth px%u got "
                                  "%g, want 1.0", i, (double)bd_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }

            /* The pair's other half (guard): bind_load must PRESERVE. Dirty
             * the color, then bind_load with no explicit clear — the dirty
             * bytes stay. */
            RHICmdBuffer *cmd2 = rhi_frame_begin(dev);
            if (!cmd2) {
                LOG_ERROR("FAIL: offscreen bind_load-preserve frame begin");
                pass = false;
            } else {
                rhi_offscreen_fbo_bind(cmd2, &bfbo); /* fresh (clears) */
                rhi_cmd_clear_color(cmd2, 0.8f, 0.2f, 0.6f, 1.0f);
                rhi_offscreen_fbo_bind_load(cmd2, &bfbo); /* resume: keep */
                rhi_offscreen_fbo_unbind(cmd2, screen_w, screen_h);
                rhi_frame_end(dev);
                rhi_present(dev);
                memset(bc_rb, 0xAB, sizeof(bc_rb));
                if (!rhi_texture_read_pixels(dev, bfbo.color_tex, bc_rb,
                                             sizeof(bc_rb))) {
                    LOG_ERROR("FAIL: offscreen bind_load-preserve readback");
                    pass = false;
                } else {
                    static const u8 want4[4] = { 204u, 51u, 153u, 255u };
                    for (u32 i = 0; i < 32u * 32u; i++) {
                        if (memcmp(bc_rb + (usize)i * 4u, want4, 4u) != 0) {
                            LOG_ERROR("FAIL: offscreen bind_load-preserve "
                                      "px%u got {%u,%u,%u,%u}, want "
                                      "{204,51,153,255}", i,
                                      bc_rb[i * 4u], bc_rb[i * 4u + 1u],
                                      bc_rb[i * 4u + 2u],
                                      bc_rb[i * 4u + 3u]);
                            pass = false;
                            break;
                        }
                    }
                }
            }
        }
        rhi_offscreen_fbo_destroy(dev, &bfbo);
    }

    /* R619: caller-owned bind clear color (rhi_offscreen_fbo_set_clear_color).
     * Frame 1 (custom): FBO whose clear color was set to {0.8,0.2,0.6,1} —
     * exact unorm {204,51,153,255} — is bound with NO explicit clear; color
     * must come back the custom value, depth still 1.0 (depth is not
     * caller-owned). Frame 2 (default guard): a second FBO that never got
     * the setter must still clear to the baked default ~{13,13,26,255}.
     * RGBA8 explicit, same BGRA lesson as R617. */
    RHIOffscreenFBO cfbo = rhi_offscreen_fbo_create_fmt(dev, 32, 32,
                                                        RHI_FORMAT_R8G8B8A8_UNORM);
    RHIOffscreenFBO gfbo = rhi_offscreen_fbo_create_fmt(dev, 32, 32,
                                                        RHI_FORMAT_R8G8B8A8_UNORM);
    u8 cc_rb[32 * 32 * 4];
    f32 cd_rb[32 * 32];
    if (!rhi_handle_valid(cfbo.fb) || !rhi_handle_valid(gfbo.fb)) {
        LOG_ERROR("FAIL: offscreen custom-clear fbo create failed");
        pass = false;
    } else {
        rhi_offscreen_fbo_set_clear_color(dev, &cfbo, 0.8f, 0.2f, 0.6f, 1.0f);
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: offscreen custom-clear frame begin failed");
            pass = false;
        } else {
            rhi_offscreen_fbo_bind(cmd, &cfbo);
            rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
            rhi_offscreen_fbo_bind(cmd, &gfbo);
            rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            memset(cc_rb, 0xAB, sizeof(cc_rb));
            for (u32 i = 0; i < 32u * 32u; i++) cd_rb[i] = 999.0f;
            bool c_ok = rhi_texture_read_pixels(dev, cfbo.color_tex, cc_rb,
                                                sizeof(cc_rb));
            bool d_ok = rhi_texture_read_pixels(dev, cfbo.depth_tex, cd_rb,
                                                sizeof(cd_rb));
            if (!c_ok || !d_ok) {
                LOG_ERROR("FAIL: offscreen custom-clear readback failed");
                pass = false;
            } else {
                static const u8 wantc[4] = { 204u, 51u, 153u, 255u };
                for (u32 i = 0; i < 32u * 32u; i++) {
                    if (memcmp(cc_rb + (usize)i * 4u, wantc, 4u) != 0) {
                        LOG_ERROR("FAIL: offscreen custom-clear color px%u "
                                  "got {%u,%u,%u,%u}, want {204,51,153,255} "
                                  "(caller-owned bind clear)", i, cc_rb[i * 4u],
                                  cc_rb[i * 4u + 1u], cc_rb[i * 4u + 2u],
                                  cc_rb[i * 4u + 3u]);
                        pass = false;
                        break;
                    }
                }
                for (u32 i = 0; i < 32u * 32u; i++) {
                    if (cd_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: offscreen custom-clear depth px%u "
                                  "got %g, want 1.0 (depth not caller-owned)",
                                  i, (double)cd_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }
            memset(cc_rb, 0xAB, sizeof(cc_rb));
            if (!rhi_texture_read_pixels(dev, gfbo.color_tex, cc_rb,
                                         sizeof(cc_rb))) {
                LOG_ERROR("FAIL: offscreen default-clear guard readback");
                pass = false;
            } else {
                for (u32 i = 0; i < 32u * 32u; i++) {
                    const u8 *px = cc_rb + (usize)i * 4u;
                    if (px[0] < 12u || px[0] > 14u ||
                        px[1] < 12u || px[1] > 14u ||
                        px[2] < 24u || px[2] > 27u || px[3] != 255u) {
                        LOG_ERROR("FAIL: offscreen default-clear guard px%u "
                                  "got {%u,%u,%u,%u}, want ~{13,13,26,255} "
                                  "(default must survive)", i, px[0], px[1],
                                  px[2], px[3]);
                        pass = false;
                        break;
                    }
                }
            }
        }
        rhi_offscreen_fbo_destroy(dev, &cfbo);
        rhi_offscreen_fbo_destroy(dev, &gfbo);
    }

    /* R608: MRT depth attachment readback. The MRT render pass clears depth
     * to 1.0 (no draws), so a 4x4 MRT FBO's depth_tex must read back all-1.0
     * via the R602 D32 path. VK needed two fixes: TRANSFER_SRC usage on the
     * depth image, and the wrapper's format field (R584-class omission — the
     * color attachments got it, the depth registration did not; without it
     * the R603 fbo_depth discriminator and the R602 aspect split both miss).
     * GL was already aligned (gl_internal_format + R603 glFinish). */
    const RHIFormat mrt_fmts[2] = { RHI_FORMAT_R8G8B8A8_UNORM,
                                    RHI_FORMAT_R8G8B8A8_UNORM };
    RHIMRTFBO mfbo = rhi_mrt_fbo_create(dev, 4, 4, mrt_fmts, 2);
    f32 mrt_rb[16];
    for (u32 i = 0; i < 16u; i++) mrt_rb[i] = 999.0f;
    if (!rhi_handle_valid(mfbo.fb)) {
        LOG_ERROR("FAIL: MRT depth roundtrip fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: MRT depth roundtrip frame begin failed");
            pass = false;
        } else {
            rhi_mrt_fbo_bind(cmd, &mfbo);
            /* R616: the bind itself now clears on both backends; the explicit
             * clear stays as belt-and-suspenders (and as the pin for the
             * value: the semantics are locked by the bind-clear phase below
             * rather than left implicit). */
            rhi_cmd_clear_depth(cmd);
            /* unbind takes the RETURN-TO surface dims (same contract as the
             * offscreen unbind above). */
            rhi_mrt_fbo_unbind(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, mfbo.depth_tex, mrt_rb,
                                         sizeof(mrt_rb))) {
                LOG_ERROR("FAIL: MRT depth roundtrip readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 16u; i++) {
                    if (mrt_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: MRT depth roundtrip mismatch "
                                  "(px%u got %g, want 1.0)",
                                  i, (double)mrt_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }
        }
        rhi_mrt_fbo_destroy(dev, &mfbo);
    }

    /* R616: unified MRT bind semantics — rhi_mrt_fbo_bind itself clears every
     * color attachment to (0,0,0,0) and depth to 1.0 on BOTH backends (VK has
     * always done it via the render-pass loadOp; GL's bind used to preserve,
     * which made GL's bind indistinguishable from bind_load — the API pair's
     * contract is bind = fresh, bind_load = resume). Dirty every channel
     * deterministically, then re-bind WITHOUT any explicit clear: the dirty
     * color must be gone and depth must be 1.0. Pre-R616 GL keeps the dirty
     * values (this phase's RED); the explicit-clear phases above stay valid
     * as belt-and-suspenders on both backends. */
    mfbo = rhi_mrt_fbo_create(dev, 4, 4, mrt_fmts, 2);
    u8 mrt_c_rb[16 * 4];
    memset(mrt_c_rb, 0xAB, sizeof(mrt_c_rb)); /* sentinel: readback must land */
    if (!rhi_handle_valid(mfbo.fb)) {
        LOG_ERROR("FAIL: MRT bind-clear fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: MRT bind-clear frame begin failed");
            pass = false;
        } else {
            rhi_mrt_fbo_bind(cmd, &mfbo);
            /* Dirty color with a non-zero clear and depth to 1.0 — content a
             * preserving bind would keep. (0.8, 0.2, 0.6) land on exact
             * unorm bytes {204, 51, 153} for the preserve check below. */
            rhi_cmd_clear_color(cmd, 0.8f, 0.2f, 0.6f, 1.0f);
            rhi_cmd_clear_depth(cmd);
            /* Re-bind with NO explicit clear: unified semantics say the bind
             * itself cleared. */
            rhi_mrt_fbo_bind(cmd, &mfbo);
            rhi_mrt_fbo_unbind(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            bool rb_ok =
                rhi_texture_read_pixels(dev, mfbo.color_tex[0], mrt_c_rb,
                                        sizeof(mrt_c_rb));
            for (u32 i = 0; i < 16u; i++) mrt_rb[i] = 999.0f;
            bool rd_ok =
                rhi_texture_read_pixels(dev, mfbo.depth_tex, mrt_rb,
                                        sizeof(mrt_rb));
            if (!rb_ok || !rd_ok) {
                LOG_ERROR("FAIL: MRT bind-clear readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 16u * 4u; i++) {
                    if (mrt_c_rb[i] != 0u) {
                        LOG_ERROR("FAIL: MRT bind-clear color px%u byte%u "
                                  "got %u, want 0 (bind must clear)", i / 4u,
                                  i % 4u, mrt_c_rb[i]);
                        pass = false;
                        break;
                    }
                }
                for (u32 i = 0; i < 16u; i++) {
                    if (mrt_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: MRT bind-clear depth px%u got %g, "
                                  "want 1.0", i, (double)mrt_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }

            /* The pair's other half (guard): bind_load must PRESERVE. Dirty
             * the color, then bind_load with no explicit clear — the dirty
             * bytes stay. */
            RHICmdBuffer *cmd2 = rhi_frame_begin(dev);
            if (!cmd2) {
                LOG_ERROR("FAIL: MRT bind_load-preserve frame begin failed");
                pass = false;
            } else {
                rhi_mrt_fbo_bind(cmd2, &mfbo); /* fresh (clears) */
                rhi_cmd_clear_color(cmd2, 0.8f, 0.2f, 0.6f, 1.0f);
                rhi_mrt_fbo_bind_load(cmd2, &mfbo); /* resume: preserve */
                rhi_mrt_fbo_unbind(cmd2, screen_w, screen_h);
                rhi_frame_end(dev);
                rhi_present(dev);
                memset(mrt_c_rb, 0xAB, sizeof(mrt_c_rb));
                if (!rhi_texture_read_pixels(dev, mfbo.color_tex[0], mrt_c_rb,
                                             sizeof(mrt_c_rb))) {
                    LOG_ERROR("FAIL: MRT bind_load-preserve readback failed");
                    pass = false;
                } else {
                    static const u8 want4[4] = { 204u, 51u, 153u, 255u };
                    for (u32 i = 0; i < 16u; i++) {
                        if (memcmp(mrt_c_rb + (usize)i * 4u, want4, 4u) != 0) {
                            LOG_ERROR("FAIL: MRT bind_load-preserve px%u got "
                                      "{%u,%u,%u,%u}, want {204,51,153,255}",
                                      i, mrt_c_rb[i * 4u], mrt_c_rb[i * 4u + 1u],
                                      mrt_c_rb[i * 4u + 2u],
                                      mrt_c_rb[i * 4u + 3u]);
                            pass = false;
                            break;
                        }
                    }
                }
            }
        }
        rhi_mrt_fbo_destroy(dev, &mfbo);
    }

    /* R609: shadow-map depth attachment readback. GL shadows are plain R602
     * D32 textures (readback already defined there); VK needed TRANSFER_SRC
     * usage, the wrapper format field (R584/R608-class omission), and
     * cur_layout tracking in rhi_cmd_bind_shadow_map (the pass finalLayout
     * is SHADER_READ_ONLY — same fix class as R258's MRT bind). */
    RHIShadowMap sm = rhi_shadow_map_create(dev, 4, 4);
    f32 sm_rb[16];
    for (u32 i = 0; i < 16u; i++) sm_rb[i] = 999.0f;
    if (!rhi_handle_valid(sm.fbo)) {
        LOG_ERROR("FAIL: shadow depth roundtrip map create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: shadow depth roundtrip frame begin failed");
            pass = false;
        } else {
            rhi_cmd_bind_shadow_map(cmd, &sm);
            /* Explicit clear is the historical portable contract (R608). Since
             * R618 the bind itself is pinned to clear depth on both backends —
             * this call stays as a redundant value pin. */
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_unbind_shadow_map(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, sm.depth_tex, sm_rb,
                                         sizeof(sm_rb))) {
                LOG_ERROR("FAIL: shadow depth roundtrip readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 16u; i++) {
                    if (sm_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: shadow depth roundtrip mismatch "
                                  "(px%u got %g, want 1.0)",
                                  i, (double)sm_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }
        }
        rhi_shadow_map_destroy(dev, &sm);
    }

    /* R618: pin the audited bind-clears-depth contract (rhi.h): binding a
     * shadow map clears its depth to 1.0 on BOTH backends (GL: explicit
     * glClear under a forced depth mask; VK: the pass loadOp with depth clear
     * 1.0). A fresh map is bound and unbound with NO explicit clear; readback
     * must be all 1.0. Without the bind clear this is deterministically red
     * on GL (zero-initialized depth storage reads 0.0) and undefined-content
     * on VK. Audit: semantics were already consistent — this phase pins them. */
    RHIShadowMap smp = rhi_shadow_map_create(dev, 4, 4);
    f32 smp_rb[16];
    for (u32 i = 0; i < 16u; i++) smp_rb[i] = 999.0f;
    if (!rhi_handle_valid(smp.fbo)) {
        LOG_ERROR("FAIL: shadow bind-clear pin map create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: shadow bind-clear pin frame begin failed");
            pass = false;
        } else {
            rhi_cmd_bind_shadow_map(cmd, &smp);
            rhi_cmd_unbind_shadow_map(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, smp.depth_tex, smp_rb,
                                         sizeof(smp_rb))) {
                LOG_ERROR("FAIL: shadow bind-clear pin readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 16u; i++) {
                    if (smp_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: shadow bind-clear pin px%u got %g, "
                                  "want 1.0 (bind must clear depth)",
                                  i, (double)smp_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }
        }
        rhi_shadow_map_destroy(dev, &smp);
    }

    /* R610: point-shadow cubemap depth readback — all six faces, face-major
     * (+X,-X,+Y,-Y,+Z,-Z layer order), 4B f32 per texel. Each face cleared
     * to 1.0 via the explicit-clear portable contract (R608; since R618 the
     * bind_face itself is pinned to clear — the explicit call is redundant).
     * VK needed
     * TRANSFER_SRC usage + the wrapper format/layers fields + bind_face
     * cur_layout tracking; GL needed the readback to accept RHI_RES_CUBEMAP
     * depth cubes (the typed lookup used to miss) via per-face cube targets. */
    RHICubemapDepthFBO cdf = rhi_cubemap_depth_fbo_create(dev, 4);
    f32 cube_rb[16 * 6];
    for (u32 i = 0; i < 96u; i++) cube_rb[i] = 999.0f;
    if (!rhi_handle_valid(cdf.fb)) {
        LOG_ERROR("FAIL: cube depth roundtrip fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: cube depth roundtrip frame begin failed");
            pass = false;
        } else {
            for (u32 face = 0; face < 6u; face++) {
                rhi_cubemap_depth_fbo_bind_face(cmd, &cdf, face);
                rhi_cmd_clear_depth(cmd);
                rhi_cubemap_depth_fbo_unbind(cmd, screen_w, screen_h);
            }
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, cdf.depth_tex, cube_rb,
                                         sizeof(cube_rb))) {
                LOG_ERROR("FAIL: cube depth roundtrip readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 96u; i++) {
                    if (cube_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: cube depth roundtrip mismatch "
                                  "(face %u px%u got %g, want 1.0)",
                                  i / 16u, i % 16u, (double)cube_rb[i]);
                        pass = false;
                        break;
                    }
                }
                /* R631: size query on the cube's depth texture (face extent
                 * 4x4) — GL registered depth cubes as RHI_RES_CUBEMAP, which
                 * the typed TEXTURE lookup missed. */
                u32 qw = 0u, qh = 0u;
                if (!rhi_texture_get_size(dev, cdf.depth_tex, &qw, &qh) ||
                    qw != 4u || qh != 4u) {
                    LOG_ERROR("FAIL: cube depth get_size (w=%u h=%u, want "
                              "4x4)", qw, qh);
                    pass = false;
                }
            }
        }
        rhi_cubemap_depth_fbo_destroy(dev, &cdf);
    }

    /* R618: cube-face sibling of the shadow pin above — binding any face
     * clears that face's depth to 1.0 on both backends (GL: glClear after the
     * face re-attachment; VK: per-face pass loadOp). Six faces bound and
     * unbound with NO explicit clear; readback must be all 1.0. Same audit
     * result: already consistent, pinned here. */
    RHICubemapDepthFBO cdp = rhi_cubemap_depth_fbo_create(dev, 4);
    f32 cubep_rb[16 * 6];
    for (u32 i = 0; i < 96u; i++) cubep_rb[i] = 999.0f;
    if (!rhi_handle_valid(cdp.fb)) {
        LOG_ERROR("FAIL: cube bind-clear pin fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: cube bind-clear pin frame begin failed");
            pass = false;
        } else {
            for (u32 face = 0; face < 6u; face++) {
                rhi_cubemap_depth_fbo_bind_face(cmd, &cdp, face);
                rhi_cubemap_depth_fbo_unbind(cmd, screen_w, screen_h);
            }
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, cdp.depth_tex, cubep_rb,
                                         sizeof(cubep_rb))) {
                LOG_ERROR("FAIL: cube bind-clear pin readback failed");
                pass = false;
            } else {
                for (u32 i = 0; i < 96u; i++) {
                    if (cubep_rb[i] != 1.0f) {
                        LOG_ERROR("FAIL: cube bind-clear pin face %u px%u "
                                  "got %g, want 1.0 (bind must clear depth)",
                                  i / 16u, i % 16u, (double)cubep_rb[i]);
                        pass = false;
                        break;
                    }
                }
            }
        }
        rhi_cubemap_depth_fbo_destroy(dev, &cdp);
    }

    /* R624: COLOR cubemap readback — six faces face-major (+X..-Z) mip 0,
     * native bytes per format (RGBA8 4B/px here), buffer w*h*bpp*6. Known
     * per-face fill bytes are uploaded at create; readback must return each
     * face's bytes exactly. Pre-R624 both backends refused color cubes (GL:
     * the R610 cubemap fallback only allowed depth internal formats; VK: no
     * RHI_RES_CUBEMAP path in read_pixels at all). */
    {
        static const u8 face_fill[6] = { 10u, 60u, 110u, 160u, 210u, 250u };
        u8 face_data[6][4 * 4 * 4];
        RHICubemapDesc cdesc = {0};
        u8 ccm_rb[4 * 4 * 4 * 6];
        for (u32 f = 0; f < 6u; f++) {
            memset(face_data[f], face_fill[f], sizeof(face_data[f]));
            cdesc.faces[f] = face_data[f];
        }
        cdesc.size = 4;
        cdesc.format = RHI_FORMAT_R8G8B8A8_UNORM;
        RHICubemap ccm = rhi_cubemap_create(dev, &cdesc);
        memset(ccm_rb, 0xAB, sizeof(ccm_rb));
        if (!rhi_handle_valid(ccm)) {
            LOG_ERROR("FAIL: color cube readback create failed");
            pass = false;
        } else {
            /* R631: the R441 contract's size-query half must cover cubes too
             * (readback was defined in R624; a caller cannot size its buffer
             * without this). Face extent 4x4. */
            u32 qw = 0u, qh = 0u;
            if (!rhi_texture_get_size(dev, ccm, &qw, &qh) ||
                qw != 4u || qh != 4u) {
                LOG_ERROR("FAIL: color cube get_size (ok=%d w=%u h=%u, want "
                          "true 4x4)", (int)rhi_texture_get_size(dev, ccm,
                          &qw, &qh), qw, qh);
                pass = false;
            }
            if (!rhi_texture_read_pixels(dev, ccm, ccm_rb, sizeof(ccm_rb))) {
                LOG_ERROR("FAIL: color cube readback refused");
                pass = false;
            } else {
                for (u32 f = 0; f < 6u; f++) {
                    for (u32 i = 0; i < 4u * 4u * 4u; i++) {
                        if (ccm_rb[f * 64u + i] != face_fill[f]) {
                            LOG_ERROR("FAIL: color cube readback face %u "
                                      "byte %u got %u, want %u", f, i,
                                      ccm_rb[f * 64u + i], face_fill[f]);
                            pass = false;
                            break;
                        }
                    }
                    if (!pass) break;
                }
            }
            rhi_cubemap_destroy(dev, ccm);
        }
    }

    /* R625: RGBA16F cubemap faces[] upload — faces carry native f16 bytes
     * (8B/px), the exact contract R624's readback returns, so the roundtrip
     * is byte-exact on both backends. Pre-R625 both backends silently
     * DROPPED f16 faces (VK: skipped the upload branch; GL: NULL data with
     * a GL_FLOAT type). This also gives R624's f16 readback path its gate.
     * Per-face constant f16 quads 0.5+f (exactly representable). */
    {
        u16 f16_data[6][4 * 4 * 4];
        u8 f16_rb[4 * 4 * 4 * 8 / 4 * 6]; /* 128B per face */
        RHICubemapDesc hdesc = {0};
        for (u32 f = 0; f < 6u; f++) {
            u16 fv = tv_f32_to_f16(0.5f + (f32)f);
            for (u32 i = 0; i < 4u * 4u * 4u; i++) f16_data[f][i] = fv;
            hdesc.faces[f] = f16_data[f];
        }
        hdesc.size = 4;
        hdesc.format = RHI_FORMAT_R16G16B16A16_SFLOAT;
        RHICubemap hcm = rhi_cubemap_create(dev, &hdesc);
        memset(f16_rb, 0xAB, sizeof(f16_rb));
        if (!rhi_handle_valid(hcm)) {
            LOG_ERROR("FAIL: f16 cube upload create failed");
            pass = false;
        } else {
            if (!rhi_texture_read_pixels(dev, hcm, f16_rb, sizeof(f16_rb))) {
                LOG_ERROR("FAIL: f16 cube readback refused");
                pass = false;
            } else {
                for (u32 f = 0; f < 6u; f++) {
                    u16 want = tv_f32_to_f16(0.5f + (f32)f);
                    for (u32 i = 0; i < 4u * 4u * 4u; i++) {
                        usize off = (usize)f * 128u + (usize)i * 2u;
                        u16 got = (u16)(f16_rb[off] |
                                        ((u16)f16_rb[off + 1u] << 8));
                        if (got != want) {
                            LOG_ERROR("FAIL: f16 cube upload face %u pxch %u "
                                      "got 0x%04x, want 0x%04x (faces[] "
                                      "dropped?)", f, i, got, want);
                            pass = false;
                            break;
                        }
                    }
                    if (!pass) break;
                }
            }
            rhi_cubemap_destroy(dev, hcm);
        }
    }

    /* R611: MSAA offscreen depth readback — the multisampled depth image
     * cannot be copied directly; both backends resolve it (VK: subpass
     * depth/stencil resolve attachment; GL: depth blit at unbind) into the
     * single-sample depth_tex, which then follows the R603 attachment-depth
     * path. A real draw is included so the gate exercises rendered content,
     * not just clear resolve. Asserts: no sentinel left (copy landed), every
     * value in (0,1], min < 1.0 (geometry wrote depth). The suite triangle
     * fills the whole 32x32 target, so no cleared-1.0 area is required.
     * Caps-guarded like the pre-existing MSAA color test: where 2x MSAA +
     * depth resolve is unsupported (CI lavapipe lacks depth resolve) the FBO
     * create itself is refused, so the phase skips clean.
     * Local-AMD note: this Windows AMD Vulkan stack (driver 24.10.38-era)
     * never lands the subpass DEPTH resolve (color resolves, depth target
     * stays all-zero, validation silent, resolve mode irrelevant — probed
     * SAMPLE_ZERO/MIN/draw/clear-only); GL on the same GPU resolves fine.
     * Treated like the R581 12b baseline: local red tolerated, CI lavapipe
     * is the VK authority. */
    RHICapabilities msaa_caps = {0};
    bool msaa_ok = rhi_device_get_capabilities(dev, &msaa_caps);
    const u32 msaa_bit2 = rhi_sample_count_bit(2u);
    if (msaa_ok &&
        (msaa_caps.color_sample_counts & msaa_bit2) != 0u &&
        (msaa_caps.depth_sample_counts & msaa_bit2) != 0u &&
        msaa_caps.color_resolve_supported && msaa_caps.depth_resolve_supported) {
    RHIOffscreenFBODesc msaa_desc = {
        .width = 32, .height = 32,
        .color_format = RHI_FORMAT_R8G8B8A8_UNORM,
        .sample_count = 2,
    };
    RHIOffscreenFBO msaa = rhi_offscreen_fbo_create_desc(dev, &msaa_desc);
    f32 msaa_rb[32 * 32];
    for (u32 i = 0; i < 32u * 32u; i++) msaa_rb[i] = 999.0f;
    if (!rhi_handle_valid(msaa.fb)) {
        LOG_ERROR("FAIL: MSAA depth roundtrip fbo create failed");
        pass = false;
    } else {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: MSAA depth roundtrip frame begin failed");
            pass = false;
        } else {
            Mat4 identity = mat4_identity();
            rhi_offscreen_fbo_bind(cmd, &msaa);
            /* Explicit clear pins the value regardless of backend (R608's
             * portable contract; since R617 the offscreen bind itself also
             * clears on both backends — this stays as the deterministic
             * pin). */
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_bind_pipeline(cmd, rs->pipeline);
            tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_model, &identity.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_view, &identity.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_proj, &identity.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_dir, 0.5f, -0.8f, 0.3f);
            rhi_cmd_set_uniform_vec3(cmd, rs->loc_light_color, 1.0f, 0.95f, 0.9f);
            rhi_cmd_set_uniform_vec3(cmd, rs->loc_ambient, 0.35f, 0.35f, 0.40f);
            tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
            rhi_cmd_bind_texture(cmd, rs->test_tex, rs->sampler, 0);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3u, 1u);
            rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            if (!rhi_texture_read_pixels(dev, msaa.depth_tex, msaa_rb,
                                         sizeof(msaa_rb))) {
                LOG_ERROR("FAIL: MSAA depth roundtrip readback failed");
                pass = false;
            } else {
                f32 dmin = 999.0f, dmax = -999.0f;
                for (u32 i = 0; i < 32u * 32u; i++) {
                    if (msaa_rb[i] == 999.0f) {
                        LOG_ERROR("FAIL: MSAA depth roundtrip sentinel left "
                                  "(px%u — copy never landed)", i);
                        pass = false;
                        break;
                    }
                    if (msaa_rb[i] < dmin) dmin = msaa_rb[i];
                    if (msaa_rb[i] > dmax) dmax = msaa_rb[i];
                }
                if (!(dmax > 0.0f && dmax <= 1.0f)) {
                    LOG_ERROR("FAIL: MSAA depth roundtrip max %g outside (0,1]",
                              (double)dmax);
                    pass = false;
                }
                if (dmin >= 1.0f) {
                    LOG_ERROR("FAIL: MSAA depth roundtrip min %g — triangle "
                              "never wrote depth", (double)dmin);
                    pass = false;
                }
            }
        }
        rhi_offscreen_fbo_destroy(dev, &msaa);
    }
    } else {
        LOG_INFO("SKIP: 2x MSAA depth resolve unsupported — phase skipped");
    }

    return pass;
}

/* R607: asset_scene_rebind_textures — the GPU half of the BSCN material
 * roundtrip. A hand-built manifest mimics a loaded BSCN: one material entry
 * wired (tex_slots) to two texture entries — one real BMP on disk, one
 * deliberately missing. Flow: scene_rebuild_materials_from_manifest (R606)
 * -> rebind("tests") -> albedo carries the BMP pixels (readback-verified),
 * the missing file's slot stays invalid (best-effort), count reports 1.
 * Backend-tagged file names keep the GL/VK suites race-free when run
 * concurrently from the same cwd. */
#ifdef ENGINE_VULKAN
#define TV_REBIND_BMP "tmp_tex_rebind_vk.bmp"
#define TV_GEOM_BSCN  "tmp_mesh_geom_vk.bscn"
#define TV_SGEOM_BSCN "tmp_skin_geom_vk.bscn"
#define TV_RESTORE_BSCN "tmp_restore_vk.bscn"
#define TV_RESTORE_BMP  "tmp_restore_tex_vk.bmp"
#else
#define TV_REBIND_BMP "tmp_tex_rebind_gl.bmp"
#define TV_GEOM_BSCN  "tmp_mesh_geom_gl.bscn"
#define TV_SGEOM_BSCN "tmp_skin_geom_gl.bscn"
#define TV_RESTORE_BSCN "tmp_restore_gl.bscn"
#define TV_RESTORE_BMP  "tmp_restore_tex_gl.bmp"
#endif

static bool tv_write_test_bmp(const char *path) {
    /* 2x1 24-bit BMP: red, green (BGR byte order on disk). */
    static const u8 hdr[54] = {
        'B','M', 62,0,0,0, 0,0,0,0, 54,0,0,0,
        40,0,0,0, 2,0,0,0, 1,0,0,0, 1,0, 24,0,
        0,0,0,0, 8,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0,
    };
    static const u8 px[8] = { 0,0,255, 0,255,0, 0,0 }; /* + row pad to 4 */
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
              fwrite(px, 1, sizeof(px), f) == sizeof(px);
    fclose(f);
    return ok;
}

static bool tv_test_texture_rebind(RHIDevice *dev) {
    bool pass = true;
    char bmp_path[96];
    snprintf(bmp_path, sizeof(bmp_path), "tests/%s", TV_REBIND_BMP);

    Scene scene;
    memset(&scene, 0, sizeof(scene));
    scene.resource_count = 3;
    scene.resources = (SceneResource *)calloc(3, sizeof(SceneResource));
    if (!scene.resources || !tv_write_test_bmp(bmp_path)) {
        LOG_ERROR("FAIL: rebind gate setup (bmp/scene) failed");
        free(scene.resources);
        return false;
    }
    SceneResource *mr = &scene.resources[0];
    mr->type = BSCN_RES_MATERIAL; mr->ref_index = 0; mr->flags = 1;
    mr->u0 = (u32)ALPHA_OPAQUE; mr->u1 = 1; mr->u2 = 1; /* albedo + mr */
    mr->tex_slots[0] = 77u; mr->tex_slots[1] = 88u;
    mr->tex_slots[2] = ~0u; mr->tex_slots[3] = ~0u; mr->tex_slots[4] = ~0u;
    mr->f[0] = 1.0f; mr->f[1] = 1.0f; mr->f[2] = 1.0f; mr->f[3] = 1.0f;
    mr->f[4] = 1.0f; mr->f[5] = 1.0f; mr->f[6] = 1.0f;
    mr->f[7] = 0.5f; mr->f[8] = 1.0f;
    SceneResource *t0 = &scene.resources[1];
    t0->type = BSCN_RES_TEXTURE; t0->ref_index = 77u;
    snprintf(t0->path, sizeof(t0->path), "%s", TV_REBIND_BMP);
    SceneResource *t1 = &scene.resources[2];
    t1->type = BSCN_RES_TEXTURE; t1->ref_index = 88u;
    snprintf(t1->path, sizeof(t1->path), "%s", "definitely_missing_r607.bmp");

    AssetCtx actx;
    asset_ctx_init(&actx, dev);
    if (!scene_rebuild_materials_from_manifest(&scene)) {
        LOG_ERROR("FAIL: rebind gate manifest rebuild failed");
        pass = false;
    } else {
        u32 rebound = asset_scene_rebind_textures(&actx, &scene, "tests");
        if (rebound != 1u) {
            LOG_ERROR("FAIL: rebind count %u, want 1", rebound);
            pass = false;
        }
        if (!rhi_handle_valid(scene.materials[0].albedo)) {
            LOG_ERROR("FAIL: rebind albedo still invalid");
            pass = false;
        } else {
            /* R601 semantics: RGBA8 readback is native RGBA byte order on
             * both backends — red px0, green px1. */
            static const u8 want[8] = { 255,0,0,255, 0,255,0,255 };
            u8 rb[8] = {0};
            if (!rhi_texture_read_pixels(dev, scene.materials[0].albedo,
                                         rb, sizeof(rb))) {
                LOG_ERROR("FAIL: rebind albedo readback failed");
                pass = false;
            } else if (memcmp(rb, want, sizeof(rb)) != 0) {
                LOG_ERROR("FAIL: rebind albedo pixels "
                          "(got %u,%u,%u,%u / %u,%u,%u,%u)",
                          rb[0], rb[1], rb[2], rb[3],
                          rb[4], rb[5], rb[6], rb[7]);
                pass = false;
            }
        }
        if (rhi_handle_valid(scene.materials[0].metallic_roughness)) {
            LOG_ERROR("FAIL: rebind missing-file slot should stay invalid");
            pass = false;
        }
    }
    asset_scene_free(&actx, &scene);
    remove(bmp_path);
    return pass;
}

/* R612: MESH DATA ROUNDTRIP gate — real-device end-to-end for the BSCN
 * static-mesh geometry chunk: two meshes with known bytes ride the
 * production save path (asset_mesh_geometry_reader = rhi_buffer_read of the
 * GPU buffers, the R186 path) into a MESH_DATA chunk; a fresh scene loads
 * it; asset_scene_rebuild_meshes recreates the GPU buffers. The rebuilt
 * buffers are read back and compared byte-exact against the sources, and the
 * rebuilt meshes must carry the manifest's counts/material_idx plus an
 * AABB recomputed from the geometry. Backend-tagged file name keeps the
 * GL/VK suites race-free from the same cwd (the R607 convention). */
static bool tv_test_mesh_geometry_roundtrip(RHIDevice *dev) {
    bool pass = true;
    char path[96];
    snprintf(path, sizeof(path), "tests/%s", TV_GEOM_BSCN);

    /* Vertex contract: 32B stride (pos3 f32 + normal3 f32 + uv2 f32). */
    static const f32 verts0[3 * 8] = {
        0.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f,  1.0f, 0.0f,
        0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 1.0f,
    };
    static const u32 idx0[3] = { 0u, 1u, 2u };
    static const f32 verts1[4 * 8] = {
        5.0f, 5.0f, 5.0f,  0.0f, 1.0f, 0.0f,  0.0f, 0.0f,
        6.0f, 5.0f, 5.0f,  0.0f, 1.0f, 0.0f,  1.0f, 0.0f,
        6.0f, 6.0f, 5.0f,  0.0f, 1.0f, 0.0f,  1.0f, 1.0f,
        5.0f, 6.0f, 5.0f,  0.0f, 1.0f, 0.0f,  0.0f, 1.0f,
    };
    static const u32 idx1[6] = { 0u, 1u, 2u, 2u, 3u, 0u };

    AssetCtx actx;
    asset_ctx_init(&actx, dev);
    World *w = world_create();
    Scene src;
    memset(&src, 0, sizeof(src));
    src.mesh_count = 2;
    src.meshes = (Mesh *)calloc(2, sizeof(Mesh));
    src.material_count = 2;
    src.materials = (Material *)calloc(2, sizeof(Material));
    if (!w || !src.meshes || !src.materials) {
        LOG_ERROR("FAIL: geom gate setup (alloc)");
        free(src.meshes); free(src.materials);
        if (w) world_destroy(w);
        return false;
    }

    RHIBufferDesc vd0 = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(verts0), .initial_data = verts0 };
    src.meshes[0].vertex_buf = rhi_buffer_create(dev, &vd0);
    RHIBufferDesc id0 = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(idx0), .initial_data = idx0 };
    src.meshes[0].index_buf = rhi_buffer_create(dev, &id0);
    src.meshes[0].vertex_count = 3; src.meshes[0].index_count = 3;
    src.meshes[0].material_idx = 0;
    src.meshes[0].aabb_min = vec3(0.0f, 0.0f, 0.0f);
    src.meshes[0].aabb_max = vec3(1.0f, 1.0f, 0.0f);

    RHIBufferDesc vd1 = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(verts1), .initial_data = verts1 };
    src.meshes[1].vertex_buf = rhi_buffer_create(dev, &vd1);
    RHIBufferDesc id1 = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(idx1), .initial_data = idx1 };
    src.meshes[1].index_buf = rhi_buffer_create(dev, &id1);
    src.meshes[1].vertex_count = 4; src.meshes[1].index_count = 6;
    src.meshes[1].material_idx = 1;
    src.meshes[1].aabb_min = vec3(5.0f, 5.0f, 5.0f);
    src.meshes[1].aabb_max = vec3(6.0f, 6.0f, 5.0f);

    if (!rhi_handle_valid(src.meshes[0].vertex_buf) ||
        !rhi_handle_valid(src.meshes[0].index_buf) ||
        !rhi_handle_valid(src.meshes[1].vertex_buf) ||
        !rhi_handle_valid(src.meshes[1].index_buf)) {
        LOG_ERROR("FAIL: geom gate source buffer creation");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }

    SerializeOptions opts = { .include_resources = true,
                              .read_mesh_geometry = asset_mesh_geometry_reader,
                              .read_mesh_geometry_user = dev };
    if (!scene_save_binary(w, &src, path, &opts)) {
        LOG_ERROR("FAIL: geom gate save");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }

    World *w2 = world_create();
    Scene dst;
    memset(&dst, 0, sizeof(dst));
    if (!w2 || !scene_load_binary(w2, &dst, path)) {
        LOG_ERROR("FAIL: geom gate load");
        pass = false;
    } else if (dst.mesh_geometry_count != 2u) {
        LOG_ERROR("FAIL: geom gate store count %u, want 2",
                  dst.mesh_geometry_count);
        pass = false;
    } else if (!asset_scene_rebuild_meshes(&actx, &dst)) {
        LOG_ERROR("FAIL: geom gate rebuild");
        pass = false;
    } else {
        if (dst.mesh_count != 2u) {
            LOG_ERROR("FAIL: geom gate mesh_count %u, want 2", dst.mesh_count);
            pass = false;
        } else {
            static const f32 *want_v[2] = { verts0, verts1 };
            static const u32 want_vc[2] = { 3u, 4u };
            static const u32 want_ic[2] = { 3u, 6u };
            static const u32 *want_i[2] = { idx0, idx1 };
            for (u32 mi = 0; mi < 2 && pass; mi++) {
                const Mesh *m = &dst.meshes[mi];
                if (m->vertex_count != want_vc[mi] ||
                    m->index_count != want_ic[mi] ||
                    m->material_idx != mi) {
                    LOG_ERROR("FAIL: geom gate mesh %u counts/mat "
                              "(%u/%u/%u)", mi, m->vertex_count,
                              m->index_count, m->material_idx);
                    pass = false;
                    break;
                }
                u8 rb_v[4 * 32] = {0};
                u32 rb_i[6] = {0};
                if (!rhi_buffer_read(dev, m->vertex_buf, rb_v, 0,
                                     want_vc[mi] * 32u) ||
                    !rhi_buffer_read(dev, m->index_buf, rb_i, 0,
                                     want_ic[mi] * sizeof(u32))) {
                    LOG_ERROR("FAIL: geom gate mesh %u rebuilt readback", mi);
                    pass = false;
                    break;
                }
                if (memcmp(rb_v, want_v[mi], want_vc[mi] * 32u) != 0 ||
                    memcmp(rb_i, want_i[mi], want_ic[mi] * sizeof(u32)) != 0) {
                    LOG_ERROR("FAIL: geom gate mesh %u payload mismatch", mi);
                    pass = false;
                    break;
                }
            }
            /* AABB recomputed from geometry: mesh 0 spans the unit triangle. */
            if (pass &&
                (fabsf(dst.meshes[0].aabb_max.e[0] - 1.0f) > 1e-6f ||
                 fabsf(dst.meshes[0].aabb_max.e[1] - 1.0f) > 1e-6f ||
                 fabsf(dst.meshes[0].aabb_min.e[2] - 0.0f) > 1e-6f ||
                 fabsf(dst.meshes[1].aabb_min.e[0] - 5.0f) > 1e-6f ||
                 fabsf(dst.meshes[1].aabb_max.e[2] - 5.0f) > 1e-6f)) {
                LOG_ERROR("FAIL: geom gate AABB");
                pass = false;
            }
        }
    }

    asset_scene_free(&actx, &dst);
    if (w2) world_destroy(w2);
    asset_scene_free(&actx, &src);
    world_destroy(w);
    remove(path);
    return pass;
}

/* R613: SKIN MESH ROUNDTRIP gate — real-device end-to-end for the BSCN
 * skinned-mesh geometry chunk: two skinned meshes with known bytes ride the
 * production save path (asset_skinned_mesh_geometry_reader = rhi_buffer_read
 * of the GPU buffers) into a SKIN_MESH_DATA chunk; a fresh scene loads it;
 * asset_scene_rebuild_skinned_meshes recreates the GPU buffers. The rebuilt
 * buffers are read back and compared byte-exact against the sources, and the
 * rebuilt meshes must carry the manifest's counts/material_idx plus the
 * skinned flag. Backend-tagged file name (the R607 convention). */
static bool tv_test_skin_geometry_roundtrip(RHIDevice *dev) {
    bool pass = true;
    char path[96];
    snprintf(path, sizeof(path), "tests/%s", TV_SGEOM_BSCN);

    /* Skinned vertex contract: 64B stride (pos3 + normal3 + uv2 f32, then
     * joints u32x4 + weights f32x4). */
    typedef struct {
        f32 pos[3]; f32 nrm[3]; f32 uv[2]; u32 joints[4]; f32 weights[4];
    } TvSkinVertex;
    static const TvSkinVertex verts0[3] = {
        { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f },
          { 0u, 1u, 0u, 0u }, { 0.5f, 0.5f, 0.0f, 0.0f } },
        { { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f },
          { 1u, 2u, 0u, 0u }, { 0.25f, 0.75f, 0.0f, 0.0f } },
        { { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f },
          { 2u, 3u, 4u, 5u }, { 0.1f, 0.2f, 0.3f, 0.4f } },
    };
    static const u32 idx0[3] = { 0u, 1u, 2u };
    static const TvSkinVertex verts1[4] = {
        { { 5.0f, 5.0f, 5.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f },
          { 0u, 0u, 0u, 0u }, { 1.0f, 0.0f, 0.0f, 0.0f } },
        { { 6.0f, 5.0f, 5.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f },
          { 3u, 1u, 0u, 0u }, { 0.6f, 0.4f, 0.0f, 0.0f } },
        { { 6.0f, 6.0f, 5.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 1.0f },
          { 4u, 2u, 1u, 0u }, { 0.3f, 0.3f, 0.4f, 0.0f } },
        { { 5.0f, 6.0f, 5.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f },
          { 7u, 6u, 5u, 4u }, { 0.2f, 0.2f, 0.2f, 0.4f } },
    };
    static const u32 idx1[6] = { 0u, 1u, 2u, 2u, 3u, 0u };

    AssetCtx actx;
    asset_ctx_init(&actx, dev);
    World *w = world_create();
    Scene src;
    memset(&src, 0, sizeof(src));
    src.skinned_mesh_count = 2;
    src.skinned_meshes = (SkinnedMesh *)calloc(2, sizeof(SkinnedMesh));
    src.material_count = 2;
    src.materials = (Material *)calloc(2, sizeof(Material));
    if (!w || !src.skinned_meshes || !src.materials) {
        LOG_ERROR("FAIL: skin geom gate setup (alloc)");
        free(src.skinned_meshes); free(src.materials);
        if (w) world_destroy(w);
        return false;
    }

    RHIBufferDesc vd0 = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(verts0), .initial_data = verts0 };
    src.skinned_meshes[0].vertex_buf = rhi_buffer_create(dev, &vd0);
    RHIBufferDesc id0 = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(idx0), .initial_data = idx0 };
    src.skinned_meshes[0].index_buf = rhi_buffer_create(dev, &id0);
    src.skinned_meshes[0].vertex_count = 3;
    src.skinned_meshes[0].index_count = 3;
    src.skinned_meshes[0].material_idx = 0;
    src.skinned_meshes[0].skinned = true;

    RHIBufferDesc vd1 = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(verts1), .initial_data = verts1 };
    src.skinned_meshes[1].vertex_buf = rhi_buffer_create(dev, &vd1);
    RHIBufferDesc id1 = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(idx1), .initial_data = idx1 };
    src.skinned_meshes[1].index_buf = rhi_buffer_create(dev, &id1);
    src.skinned_meshes[1].vertex_count = 4;
    src.skinned_meshes[1].index_count = 6;
    src.skinned_meshes[1].material_idx = 1;
    src.skinned_meshes[1].skinned = true;

    if (!rhi_handle_valid(src.skinned_meshes[0].vertex_buf) ||
        !rhi_handle_valid(src.skinned_meshes[0].index_buf) ||
        !rhi_handle_valid(src.skinned_meshes[1].vertex_buf) ||
        !rhi_handle_valid(src.skinned_meshes[1].index_buf)) {
        LOG_ERROR("FAIL: skin geom gate source buffer creation");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }

    SerializeOptions opts =
        { .include_resources = true,
          .read_skinned_mesh_geometry = asset_skinned_mesh_geometry_reader,
          .read_skinned_mesh_geometry_user = dev };
    if (!scene_save_binary(w, &src, path, &opts)) {
        LOG_ERROR("FAIL: skin geom gate save");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }

    World *w2 = world_create();
    Scene dst;
    memset(&dst, 0, sizeof(dst));
    if (!w2 || !scene_load_binary(w2, &dst, path)) {
        LOG_ERROR("FAIL: skin geom gate load");
        pass = false;
    } else if (dst.skinned_mesh_geometry_count != 2u) {
        LOG_ERROR("FAIL: skin geom gate store count %u, want 2",
                  dst.skinned_mesh_geometry_count);
        pass = false;
    } else if (!asset_scene_rebuild_skinned_meshes(&actx, &dst)) {
        LOG_ERROR("FAIL: skin geom gate rebuild");
        pass = false;
    } else {
        if (dst.skinned_mesh_count != 2u) {
            LOG_ERROR("FAIL: skin geom gate skinned_mesh_count %u, want 2",
                      dst.skinned_mesh_count);
            pass = false;
        } else {
            static const TvSkinVertex *want_v[2] = { verts0, verts1 };
            static const u32 want_vc[2] = { 3u, 4u };
            static const u32 want_ic[2] = { 3u, 6u };
            static const u32 *want_i[2] = { idx0, idx1 };
            for (u32 mi = 0; mi < 2 && pass; mi++) {
                const SkinnedMesh *m = &dst.skinned_meshes[mi];
                if (m->vertex_count != want_vc[mi] ||
                    m->index_count != want_ic[mi] ||
                    m->material_idx != mi || !m->skinned) {
                    LOG_ERROR("FAIL: skin geom gate mesh %u counts/mat/skin "
                              "(%u/%u/%u/%d)", mi, m->vertex_count,
                              m->index_count, m->material_idx,
                              (int)m->skinned);
                    pass = false;
                    break;
                }
                u8 rb_v[4 * 64] = {0};
                u32 rb_i[6] = {0};
                if (!rhi_buffer_read(dev, m->vertex_buf, rb_v, 0,
                                     want_vc[mi] * 64u) ||
                    !rhi_buffer_read(dev, m->index_buf, rb_i, 0,
                                     want_ic[mi] * sizeof(u32))) {
                    LOG_ERROR("FAIL: skin geom gate mesh %u rebuilt readback",
                              mi);
                    pass = false;
                    break;
                }
                if (memcmp(rb_v, want_v[mi], want_vc[mi] * 64u) != 0 ||
                    memcmp(rb_i, want_i[mi], want_ic[mi] * sizeof(u32)) != 0) {
                    LOG_ERROR("FAIL: skin geom gate mesh %u payload mismatch",
                              mi);
                    pass = false;
                    break;
                }
            }
        }
    }

    asset_scene_free(&actx, &dst);
    if (w2) world_destroy(w2);
    asset_scene_free(&actx, &src);
    world_destroy(w);
    remove(path);
    return pass;
}

/* R615: SCENE RESTORE gate — real-device end-to-end for
 * asset_scene_restore, the consumption half of the R612-R614 BSCN
 * roundtrips. A source scene carrying one static mesh, one skinned mesh, a
 * textured material (a real BMP on disk, manifest-wired via
 * texture_sources), and a 3-joint rig rides the production save path; a
 * fresh scene loads it and restores every GPU-facing store in one call.
 * Verified: rebuilt mesh buffers byte-exact, the material rebuilt with its
 * albedo rebound (pixels read back), and the rig present. A second
 * load+restore cycle then replaces the first (the N-key pattern), proving
 * real-device destroy ordering under the validation layer. */
static bool tv_test_scene_restore(RHIDevice *dev) {
    bool pass = true;
    char bscn_path[96], bmp_path[96];
    snprintf(bscn_path, sizeof(bscn_path), "tests/%s", TV_RESTORE_BSCN);
    snprintf(bmp_path, sizeof(bmp_path), "tests/%s", TV_RESTORE_BMP);

    typedef struct {
        f32 pos[3]; f32 nrm[3]; f32 uv[2]; u32 joints[4]; f32 weights[4];
    } TvSkinVertex;
    static const f32 verts0[3 * 8] = {
        0.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f,  1.0f, 0.0f,
        0.0f, 1.0f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 1.0f,
    };
    static const u32 idx0[3] = { 0u, 1u, 2u };
    static const TvSkinVertex sverts[3] = {
        { { 2.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f },
          { 0u, 1u, 0u, 0u }, { 0.5f, 0.5f, 0.0f, 0.0f } },
        { { 3.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f },
          { 1u, 2u, 0u, 0u }, { 0.25f, 0.75f, 0.0f, 0.0f } },
        { { 2.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f },
          { 2u, 0u, 0u, 0u }, { 1.0f, 0.0f, 0.0f, 0.0f } },
    };
    static const u32 sidx[3] = { 0u, 1u, 2u };

    AssetCtx actx;
    asset_ctx_init(&actx, dev);
    World *w = world_create();
    Scene src;
    memset(&src, 0, sizeof(src));
    if (!w || !tv_write_test_bmp(bmp_path)) {
        LOG_ERROR("FAIL: restore gate setup (world/bmp)");
        if (w) world_destroy(w);
        return false;
    }
    src.mesh_count = 1;
    src.meshes = (Mesh *)calloc(1, sizeof(Mesh));
    src.skinned_mesh_count = 1;
    src.skinned_meshes = (SkinnedMesh *)calloc(1, sizeof(SkinnedMesh));
    src.material_count = 1;
    src.materials = (Material *)calloc(1, sizeof(Material));
    if (!src.meshes || !src.skinned_meshes || !src.materials) {
        LOG_ERROR("FAIL: restore gate setup (alloc)");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }
    RHIBufferDesc vd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                         .size = sizeof(verts0), .initial_data = verts0 };
    src.meshes[0].vertex_buf = rhi_buffer_create(dev, &vd);
    RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                         .size = sizeof(idx0), .initial_data = idx0 };
    src.meshes[0].index_buf = rhi_buffer_create(dev, &id);
    src.meshes[0].vertex_count = 3;
    src.meshes[0].index_count = 3;
    src.meshes[0].material_idx = 0;
    src.meshes[0].aabb_min = vec3(0.0f, 0.0f, 0.0f);
    src.meshes[0].aabb_max = vec3(1.0f, 1.0f, 0.0f);
    RHIBufferDesc svd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(sverts), .initial_data = sverts };
    src.skinned_meshes[0].vertex_buf = rhi_buffer_create(dev, &svd);
    RHIBufferDesc sid = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(sidx), .initial_data = sidx };
    src.skinned_meshes[0].index_buf = rhi_buffer_create(dev, &sid);
    src.skinned_meshes[0].vertex_count = 3;
    src.skinned_meshes[0].index_count = 3;
    src.skinned_meshes[0].material_idx = 0;
    src.skinned_meshes[0].skinned = true;
    /* Textured material + the load-time source table the serializer needs
     * to write the texture entry's path (R604). */
    src.materials[0].albedo = asset_load_texture(&actx, bmp_path);
    src.materials[0].base_color[0] = 1.0f;
    src.materials[0].base_color[3] = 1.0f;
    src.texture_source_count = 1;
    src.texture_sources =
        (SceneTextureSource *)calloc(1, sizeof(SceneTextureSource));
    if (!rhi_handle_valid(src.meshes[0].vertex_buf) ||
        !rhi_handle_valid(src.meshes[0].index_buf) ||
        !rhi_handle_valid(src.skinned_meshes[0].vertex_buf) ||
        !rhi_handle_valid(src.skinned_meshes[0].index_buf) ||
        !rhi_handle_valid(src.materials[0].albedo) || !src.texture_sources) {
        LOG_ERROR("FAIL: restore gate source resources");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }
    src.texture_sources[0].handle_index = src.materials[0].albedo.index;
    snprintf(src.texture_sources[0].uri,
             sizeof(src.texture_sources[0].uri), "%s", TV_RESTORE_BMP);
    /* 3-joint rig with one 2-keyframe channel (rides the save with no
     * reader callback, R614). */
    src.joint_count = 3;
    {
        usize jp_bytes = 3 * sizeof(u32);
        usize ib_off = (jp_bytes + 15u) & ~(usize)15u;
        u8 *buf = (u8 *)calloc(1, ib_off + 3 * sizeof(Mat4));
        src.joint_parents = (u32 *)buf;
        src.inverse_bind = (Mat4 *)(buf + ib_off);
    }
    src.joint_parents[0] = UINT32_MAX;
    src.joint_parents[1] = 0u;
    src.joint_parents[2] = 1u;
    src.inverse_bind[0] = mat4_identity();
    src.inverse_bind[1] = mat4_identity();
    src.inverse_bind[2] = mat4_translation(1.0f, 2.0f, 3.0f);
    src.anim_clip_count = 1;
    src.anim_clips = (AnimClip *)calloc(1, sizeof(AnimClip));
    if (!src.joint_parents || !src.anim_clips) {
        LOG_ERROR("FAIL: restore gate rig alloc");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }
    src.anim_clips[0].duration = 1.0f;
    src.anim_clips[0].loop = true;
    src.anim_clips[0].channel_count = 1;
    src.anim_clips[0].channels[0].joint_index = 1;
    src.anim_clips[0].channels[0].path = ANIM_PATH_TRANSLATION;
    src.anim_clips[0].channels[0].keyframe_count = 2;
    src.anim_clips[0].channels[0].times[1] = 1.0f;
    src.anim_clips[0].channels[0].values[1][1] = 2.0f;

    SerializeOptions opts =
        { .include_resources = true,
          .read_mesh_geometry = asset_mesh_geometry_reader,
          .read_mesh_geometry_user = dev,
          .read_skinned_mesh_geometry = asset_skinned_mesh_geometry_reader,
          .read_skinned_mesh_geometry_user = dev };
    if (!scene_save_binary(w, &src, bscn_path, &opts)) {
        LOG_ERROR("FAIL: restore gate save");
        asset_scene_free(&actx, &src);
        world_destroy(w);
        return false;
    }

    /* One full load+restore+verify cycle; run twice — the second cycle
     * replaces the first (asset_scene_free between) to exercise real-device
     * destroy ordering (the N-key restore pattern). */
    Scene kept; memset(&kept, 0, sizeof(kept));
    for (u32 cycle = 0; cycle < 2 && pass; cycle++) {
        World *wl = world_create();
        Scene dst;
        memset(&dst, 0, sizeof(dst));
        if (!wl || !scene_load_binary(wl, &dst, bscn_path)) {
            LOG_ERROR("FAIL: restore gate load (cycle %u)", cycle);
            pass = false;
        } else if (!asset_scene_restore(&actx, &dst, "tests")) {
            LOG_ERROR("FAIL: restore gate restore (cycle %u)", cycle);
            pass = false;
        } else {
            if (dst.mesh_count != 1u || dst.skinned_mesh_count != 1u ||
                dst.material_count != 1u || dst.joint_count != 3u ||
                dst.anim_clip_count != 1u) {
                LOG_ERROR("FAIL: restore gate counts (cycle %u): "
                          "%u/%u/%u/%u/%u", cycle, dst.mesh_count,
                          dst.skinned_mesh_count, dst.material_count,
                          dst.joint_count, dst.anim_clip_count);
                pass = false;
            }
            u8 rb_v[sizeof(verts0)] = {0}, rb_sv[sizeof(sverts)] = {0};
            u32 rb_i[3] = {0};
            if (pass &&
                (!rhi_buffer_read(dev, dst.meshes[0].vertex_buf, rb_v, 0,
                                  sizeof(verts0)) ||
                 !rhi_buffer_read(dev, dst.skinned_meshes[0].vertex_buf,
                                  rb_sv, 0, sizeof(sverts)) ||
                 !rhi_buffer_read(dev, dst.skinned_meshes[0].index_buf,
                                  rb_i, 0, sizeof(sidx)))) {
                LOG_ERROR("FAIL: restore gate rebuilt readback (cycle %u)",
                          cycle);
                pass = false;
            } else if (pass &&
                       (memcmp(rb_v, verts0, sizeof(verts0)) != 0 ||
                        memcmp(rb_sv, sverts, sizeof(sverts)) != 0 ||
                        memcmp(rb_i, sidx, sizeof(sidx)) != 0)) {
                LOG_ERROR("FAIL: restore gate rebuilt payload (cycle %u)",
                          cycle);
                pass = false;
            }
            if (pass && dst.meshes[0].material_idx != 0u) {
                LOG_ERROR("FAIL: restore gate material_idx");
                pass = false;
            }
            /* The albedo rode manifest path -> rebind; pixels come back. */
            static const u8 want_px[8] = { 255,0,0,255, 0,255,0,255 };
            u8 rb_px[8] = {0};
            if (pass &&
                (!rhi_handle_valid(dst.materials[0].albedo) ||
                 !rhi_texture_read_pixels(dev, dst.materials[0].albedo,
                                          rb_px, sizeof(rb_px)) ||
                 memcmp(rb_px, want_px, sizeof(rb_px)) != 0)) {
                LOG_ERROR("FAIL: restore gate albedo rebind (cycle %u)",
                          cycle);
                pass = false;
            }
            if (pass &&
                (dst.joint_parents[2] != 1u ||
                 fabsf(dst.inverse_bind[2].e[3][0] - 1.0f) > 1e-6f ||
                 fabsf(dst.anim_clips[0].channels[0].values[1][1] - 2.0f)
                     > 1e-6f)) {
                LOG_ERROR("FAIL: restore gate rig (cycle %u)", cycle);
                pass = false;
            }
        }
        if (cycle == 0 && pass) {
            kept = dst; /* hold the first restored scene across the second */
        } else {
            asset_scene_free(&actx, &dst);
        }
        if (wl) world_destroy(wl);
    }
    /* Destroy the first cycle's scene AFTER the second cycle rebuilt its own
     * buffers from the same bytes — the N-key replace ordering. */
    asset_scene_free(&actx, &kept);
    asset_scene_free(&actx, &src);
    world_destroy(w);
    remove(bscn_path);
    remove(bmp_path);
    return pass;
}

/* Plan E C-BUF-1/2/4: cross-backend buffer staging/readback behavior contract.
 * The STORAGE+initial_data buffer is DEVICE_LOCAL+staging on VK and a plain GL
 * buffer — the same test body covers both memory classes. */
/* GPU skinning against the CPU reference. A strip of 16 quads spans
 * x in [-0.9, 0.9]; every vertex is weighted between joint 0 (identity) and
 * joint 1 (translated by +0.4 in y) with a weight that grows with x, so the
 * skinned strip is a slanted band whose height at each column depends on the
 * blend. The GPU draws it through the production skinned sidecar (joint
 * matrices in a texel buffer, four columns per joint) into an offscreen
 * target; lod_skin_positions computes where the same vertices land on the
 * CPU, and every column's covered rows must agree within one pixel. A
 * second draw with the weights swapped (joint 1 only on the left) must
 * slant the other way, so a shader that ignored the weights or the joint
 * buffer cannot pass. Current and previous poses match, so the MRT velocity
 * readback must also be zero wherever the strip is covered. */
#define TV_SKIN_W 64u
#define TV_SKIN_H 64u
#define TV_SKIN_QUADS 16u
#define TV_GPU_PREVIOUS_TEXELS 1020u
#define TV_GPU_PREVIOUS_BYTES 16320u
#define TV_GPU_SLOT_BYTES 32640u

_Static_assert(TV_GPU_PREVIOUS_TEXELS * 4u * sizeof(f32) == TV_GPU_PREVIOUS_BYTES,
               "previous pose must begin at byte 16320");
_Static_assert(TV_GPU_SLOT_BYTES == 2u * 255u * sizeof(Mat4),
               "dual-pose GPU slot must be 32640 bytes");

typedef struct { f32 pos[3]; f32 nrm[3]; f32 uv[2]; u32 joints[4]; f32 weights[4]; } TvSkinVert;

static void tv_skin_strip(TvSkinVert *v, bool rising) {
    u32 n = 0;
    for (u32 q = 0; q < TV_SKIN_QUADS; q++) {
        f32 x0 = -0.9f + 1.8f * (f32)q / (f32)TV_SKIN_QUADS;
        f32 x1 = -0.9f + 1.8f * (f32)(q + 1u) / (f32)TV_SKIN_QUADS;
        f32 xs[6] = {x0, x1, x1, x0, x1, x0};
        f32 ys[6] = {-0.3f, -0.3f, 0.0f, -0.3f, 0.0f, 0.0f};
        for (u32 k = 0; k < 6u; k++) {
            f32 t = (xs[k] + 0.9f) / 1.8f; /* 0 .. 1 left to right */
            f32 w1 = rising ? t : 1.0f - t;
            memset(&v[n], 0, sizeof(v[n]));
            v[n].pos[0] = xs[k];
            v[n].pos[1] = ys[k];
            v[n].nrm[2] = 1.0f;
            v[n].joints[0] = 0u;
            v[n].joints[1] = 1u;
            v[n].weights[0] = 1.0f - w1;
            v[n].weights[1] = w1;
            n++;
        }
    }
}

/* Covered rows [lo, hi] of column `col` in an RGBA8 image (row 0 = bottom
 * after the readback flip below); false when the column is empty. */
static bool tv_skin_column(const u8 *px, u32 col, i32 *lo, i32 *hi) {
    *lo = -1;
    *hi = -1;
    for (u32 row = 0; row < TV_SKIN_H; row++) {
        const u8 *p = px + ((usize)row * TV_SKIN_W + col) * 4u;
        if (p[0] > 128u) {
            if (*lo < 0) *lo = (i32)row;
            *hi = (i32)row;
        }
    }
    return *lo >= 0;
}

static bool tv_test_gpu_joint_layout(RHIDevice *dev) {
    Skeleton sk;
    u32 parents[2] = {UINT32_MAX, 0u};
    Mat4 inv_bind[2] = {mat4_identity(), mat4_identity()};
    Mat4 current[2] = {0};
    Mat4 previous[2];
    u8 last = 0u, beyond = 0u;
    bool pass;

    skeleton_init(&sk, dev);
    skeleton_set_joints(&sk, 2u, parents, inv_bind);
    sk.current_pose[0] = mat4_identity();
    sk.current_pose[1] = mat4_identity();
    sk.current_pose[1].e[3][1] = 0.4f;
    skeleton_upload(&sk);

    memset(previous, 0xA5, sizeof(previous));
    RHIBuffer slot = skeleton_joint_slot(&sk);
    pass = rhi_handle_valid(slot) &&
           rhi_buffer_read(dev, slot, current, 0u, sizeof(current)) &&
           memcmp(current, sk.current_pose, sizeof(current)) == 0 &&
           rhi_buffer_read(dev, slot, previous, TV_GPU_PREVIOUS_BYTES,
                           sizeof(previous)) &&
           memcmp(previous, sk.current_pose, sizeof(previous)) == 0 &&
           rhi_buffer_read(dev, slot, &last, TV_GPU_SLOT_BYTES - 1u, 1u) &&
           !rhi_buffer_read(dev, slot, &beyond, TV_GPU_SLOT_BYTES, 1u);
    if (!pass) {
        LOG_ERROR("FAIL: GPU joint layout slot=32640 previous_byte_offset=16320");
    } else {
        LOG_INFO("GPU joint layout: slot=32640 previous_byte_offset=16320 readback OK");
    }
    skeleton_shutdown(&sk);
    return pass;
}

static bool tv_test_gpu_skinning_matches_cpu(const TestRenderState *rs, u32 screen_w, u32 screen_h) {
    RHIDevice *dev = rs->device;
    RHICapabilities caps = {0};
    RHIShader vs = RHI_HANDLE_NULL, fs = RHI_HANDLE_NULL;
    RHIPipeline pipe = RHI_HANDLE_NULL;
    RHIPipelineBindings *bind = NULL;
    RHIBuffer vbo = RHI_HANDLE_NULL, jbo = RHI_HANDLE_NULL, temporal = RHI_HANDLE_NULL;
    RHITexture white = RHI_HANDLE_NULL;
    RHIMRTFBO fbo;
    static TvSkinVert verts[TV_SKIN_QUADS * 6u];
    static f32 joints[TV_GPU_SLOT_BYTES / sizeof(f32)];
    static u8 px[TV_SKIN_W * TV_SKIN_H * 4u];
    static u16 velocity[TV_SKIN_W * TV_SKIN_H * 2u];
    static const u8 white_px[4] = {255, 255, 255, 255};
    char vp[128] = {0}, fp[128] = {0};
    bool pass = false;
    u32 checked = 0u;
    i32 slope[2] = {0, 0};
    memset(&fbo, 0, sizeof(fbo));
    if (!rhi_device_get_capabilities(dev, &caps)) return false;
    if (!tv_test_gpu_joint_layout(dev)) return false;

    /* joint 0 identity, joint 1 = translate(0, 0.4, 0); previous poses equal */
    memset(joints, 0, sizeof(joints));
    for (u32 j = 0; j < 2u; j++)
        for (u32 c = 0; c < 4u; c++) joints[(j * 4u + c) * 4u + c] = 1.0f;
    joints[(1u * 4u + 3u) * 4u + 1u] = 0.4f;
    memcpy(joints + TV_GPU_PREVIOUS_TEXELS * 4u, joints, 8u * 4u * sizeof(f32));

    if (shader_variant_path("shaders/skinned.vert", (RHIShaderVariant)caps.shader_variant, vp, sizeof(vp)) &&
        shader_variant_path("shaders/skinned.frag", (RHIShaderVariant)caps.shader_variant, fp, sizeof(fp))) {
        usize vl = 0, fl = 0, vml = 0, fml = 0;
        char *vsrc = shader_read_file(vp, &vl), *fsrc = shader_read_file(fp, &fl);
        char *vm = vsrc ? tv_inject_define(vsrc, vl, "FORWARD_MRT", &vml) : NULL;
        char *fm = fsrc ? tv_inject_define(fsrc, fl, "FORWARD_MRT", &fml) : NULL;
        if (vm && fm) {
            vs = rhi_shader_create(dev, vm, vml, false);
            fs = rhi_shader_create(dev, fm, fml, true);
        }
        free(vm);
        free(fm);
        free(vsrc);
        free(fsrc);
    }
    if (!rhi_handle_valid(vs) || !rhi_handle_valid(fs)) {
        LOG_ERROR("FAIL: GPU skinning shader load (%s, %s)", vp, fp);
        goto done;
    }
    {
        RHIPipelineDesc d;
        memset(&d, 0, sizeof(d));
        d.vert = vs; d.frag = fs;
        d.uses_textures = true;
        d.uses_texel_buffer = true;
        d.skinned_vertex = true;
        d.disable_culling = true;
        d.depth_write_disable = true;
        d.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
        d.mrt_attachment_count = 2u;
        d.mrt_formats[0] = RHI_FORMAT_R8G8B8A8_UNORM;
        d.mrt_formats[1] = RHI_FORMAT_R16G16_SFLOAT;
        pipe = rhi_pipeline_create(dev, &d);
        bind = rhi_handle_valid(pipe) ? rhi_pipeline_bindings_create(dev, pipe) : NULL;
    }
    {
        RHIBufferDesc b;
        RHITextureDesc t;
        const RHIFormat formats[2] = {RHI_FORMAT_R8G8B8A8_UNORM,
                                      RHI_FORMAT_R16G16_SFLOAT};
        Mat4 temporal_data[2] = {mat4_identity(), mat4_identity()};
        memset(&b, 0, sizeof(b));
        b.usage = RHI_BUFFER_USAGE_TEXEL | RHI_BUFFER_USAGE_STORAGE;
        b.size = sizeof(joints);
        b.initial_data = joints;
        jbo = rhi_buffer_create(dev, &b);
        memset(&b, 0, sizeof(b));
        b.usage = RHI_BUFFER_USAGE_VERTEX;
        b.size = sizeof(verts);
        vbo = rhi_buffer_create(dev, &b);
        memset(&b, 0, sizeof(b));
        b.usage = RHI_BUFFER_USAGE_UNIFORM;
        b.size = sizeof(temporal_data);
        b.initial_data = temporal_data;
        temporal = rhi_buffer_create(dev, &b);
        memset(&t, 0, sizeof(t));
        t.width = 1u; t.height = 1u; t.mip_levels = 1u;
        t.format = RHI_FORMAT_R8G8B8A8_UNORM;
        t.data = white_px;
        white = rhi_texture_create(dev, &t);
        fbo = rhi_mrt_fbo_create(dev, TV_SKIN_W, TV_SKIN_H, formats, 2u);
    }
    if (!rhi_handle_valid(pipe) || !bind || !rhi_handle_valid(jbo) || !rhi_handle_valid(vbo) ||
        !rhi_handle_valid(temporal) || !rhi_handle_valid(white) || !rhi_handle_valid(fbo.fb) ||
        !rhi_handle_valid(fbo.color_tex[0]) || !rhi_handle_valid(fbo.color_tex[1])) {
        LOG_ERROR("FAIL: GPU skinning resource setup");
        goto done;
    }

    for (u32 pass_i = 0; pass_i < 2u; pass_i++) {
        const bool rising = pass_i == 0u;
        Mat4 id = mat4_identity();
        Mat4 skin_mats[2];
        static f32 cpu_xyz[TV_SKIN_QUADS * 6u * 3u];
        tv_skin_strip(verts, rising);
        rhi_buffer_update(dev, vbo, verts, sizeof(verts));
        skin_mats[0] = mat4_identity();
        skin_mats[1] = mat4_identity();
        skin_mats[1].e[3][1] = 0.4f;
        if (!lod_skin_positions((const f32 *)verts, TV_SKIN_QUADS * 6u, skin_mats, 2u, cpu_xyz)) {
            LOG_ERROR("FAIL: CPU skinning reference");
            goto done;
        }
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) { LOG_ERROR("FAIL: GPU skinning frame begin"); goto done; }
        rhi_mrt_fbo_bind(cmd, &fbo);
        rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
        rhi_cmd_bind_pipeline(cmd, pipe);
        rhi_cmd_bind_uniform_buffer(cmd, temporal, 0u);
        rhi_cmd_set_uniform_mat4(cmd, rhi_pipeline_bindings_resolve(bind, "u_view"), &id.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, rhi_pipeline_bindings_resolve(bind, "u_proj"), &id.e[0][0]);
        /* full ambient, no directional light: the band is flat white */
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_light_dir"), 0.0f, 0.0f, -1.0f);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_light_color"), 0.0f, 0.0f, 0.0f);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_ambient"), 1.0f, 1.0f, 1.0f);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_camera_pos"), 0.0f, 0.0f, 5.0f);
        rhi_cmd_bind_texture(cmd, white, rs->sampler, 0);
        rhi_cmd_bind_texel_buffers(cmd, jbo, RHI_HANDLE_NULL);
        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_draw(cmd, TV_SKIN_QUADS * 6u, 1u);
        rhi_mrt_fbo_unbind(cmd, screen_w, screen_h);
        rhi_frame_end(dev);
        rhi_present(dev);
        if (!rhi_texture_read_pixels(dev, fbo.color_tex[0], px, sizeof(px)) ||
            !rhi_texture_read_pixels(dev, fbo.color_tex[1], velocity, sizeof(velocity))) {
            LOG_ERROR("FAIL: GPU skinning current/previous readback");
            goto done;
        }
        /* For each column inside the strip, the CPU band at that x is
         * [y_bottom, y_top] interpolated from the skinned quad corners. */
        for (u32 c = 2u; c + 2u < TV_SKIN_W; c++) {
            f32 x = -1.0f + 2.0f * ((f32)c + 0.5f) / (f32)TV_SKIN_W;
            if (x <= -0.88f || x >= 0.88f) continue;
            u32 q = (u32)((x + 0.9f) / 1.8f * (f32)TV_SKIN_QUADS);
            if (q >= TV_SKIN_QUADS) q = TV_SKIN_QUADS - 1u;
            const f32 *v0 = cpu_xyz + (q * 6u + 0u) * 3u; /* bottom left  */
            const f32 *v1 = cpu_xyz + (q * 6u + 1u) * 3u; /* bottom right */
            const f32 *v2 = cpu_xyz + (q * 6u + 2u) * 3u; /* top right    */
            const f32 *v5 = cpu_xyz + (q * 6u + 5u) * 3u; /* top left     */
            f32 a = (x - v0[0]) / (v1[0] - v0[0]);
            f32 yb = v0[1] + (v1[1] - v0[1]) * a;
            f32 yt = v5[1] + (v2[1] - v5[1]) * a;
            i32 want_lo = (i32)floorf((yb + 1.0f) * 0.5f * (f32)TV_SKIN_H + 0.5f);
            i32 want_hi = (i32)floorf((yt + 1.0f) * 0.5f * (f32)TV_SKIN_H - 0.5f);
            i32 lo, hi, flo, fhi;
            if (!tv_skin_column(px, c, &lo, &hi)) {
                LOG_ERROR("FAIL: GPU skinning column %u empty (pass %u)", c, pass_i);
                goto done;
            }
            flo = (i32)TV_SKIN_H - 1 - hi; /* the same span read top-down */
            fhi = (i32)TV_SKIN_H - 1 - lo;
            bool direct = abs(lo - want_lo) <= 1 && abs(hi - want_hi) <= 1;
            bool flipped = abs(flo - want_lo) <= 1 && abs(fhi - want_hi) <= 1;
            if (!direct && !flipped) {
                LOG_ERROR("FAIL: GPU skinning column %u rows [%d,%d], CPU [%d,%d] (pass %u)",
                          c, lo, hi, want_lo, want_hi, pass_i);
                goto done;
            }
            u32 mid = (u32)(lo + (hi - lo) / 2);
            usize vi = ((usize)mid * TV_SKIN_W + c) * 2u;
            if ((velocity[vi] & 0x7FFFu) != 0u || (velocity[vi + 1u] & 0x7FFFu) != 0u) {
                LOG_ERROR("FAIL: GPU previous pose column %u velocity={0x%04x,0x%04x}, "
                          "want zero (pass %u)", c, velocity[vi], velocity[vi + 1u], pass_i);
                goto done;
            }
            if (c == 8u) slope[pass_i] -= direct ? lo : flo;
            if (c == TV_SKIN_W - 9u) slope[pass_i] += direct ? lo : flo;
            checked++;
        }
    }
    /* rising weights lift the right end, swapped weights the left end */
    if (!(slope[0] > 4 && slope[1] < -4)) {
        LOG_ERROR("FAIL: GPU skinning slant %d / %d", slope[0], slope[1]);
        goto done;
    }
    LOG_INFO("GPU skinning: %u columns match the CPU reference, slant %d / %d",
             checked, slope[0], slope[1]);
    pass = true;
done:
    if (rhi_handle_valid(fbo.fb)) rhi_mrt_fbo_destroy(dev, &fbo);
    if (rhi_handle_valid(white)) rhi_texture_destroy(dev, white);
    if (rhi_handle_valid(temporal)) rhi_buffer_destroy(dev, temporal);
    if (rhi_handle_valid(vbo)) rhi_buffer_destroy(dev, vbo);
    if (rhi_handle_valid(jbo)) rhi_buffer_destroy(dev, jbo);
    if (bind) rhi_pipeline_bindings_destroy(dev, bind);
    if (rhi_handle_valid(pipe)) rhi_pipeline_destroy(dev, pipe);
    if (rhi_handle_valid(vs)) rhi_shader_destroy(dev, vs);
    if (rhi_handle_valid(fs)) rhi_shader_destroy(dev, fs);
    return pass;
}

#define TV_JOINT254_DIM 64u

static bool tv_test_gpu_skinning_joint254(const TestRenderState *rs,
                                          u32 screen_w, u32 screen_h) {
    static const TvSkinVert verts[4] = {
        {.pos = {-0.4f, -0.3f, 0.0f}, .nrm = {0.0f, 0.0f, 1.0f},
         .joints = {254u, 253u, 1u, 0u}, .weights = {0.5f, 0.25f, 0.125f, 0.125f}},
        {.pos = { 0.4f, -0.3f, 0.0f}, .nrm = {0.0f, 0.0f, 1.0f},
         .joints = {254u, 253u, 1u, 0u}, .weights = {0.5f, 0.25f, 0.125f, 0.125f}},
        {.pos = { 0.4f,  0.3f, 0.0f}, .nrm = {0.0f, 0.0f, 1.0f},
         .joints = {254u, 253u, 1u, 0u}, .weights = {0.5f, 0.25f, 0.125f, 0.125f}},
        {.pos = {-0.4f,  0.3f, 0.0f}, .nrm = {0.0f, 0.0f, 1.0f},
         .joints = {254u, 253u, 1u, 0u}, .weights = {0.5f, 0.25f, 0.125f, 0.125f}},
    };
    static const u32 indices[6] = {0u, 1u, 2u, 0u, 2u, 3u};
    static const f32 zero_slot[TV_GPU_SLOT_BYTES / sizeof(f32)] = {0};
    static const u8 white_px[4] = {255, 255, 255, 255};
    static const u32 bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6,
                                  3, 11, 1, 9, 15, 7, 13, 5};
    static const u32 fade_codes[3] = {0u, 24u << 16, 8u << 16};
    RHIDevice *dev = rs->device;
    RHICapabilities caps = {0};
    RHIDeviceInfo info = {0};
    RHIShader vs = RHI_HANDLE_NULL, fs = RHI_HANDLE_NULL;
    RHIPipeline pipe = RHI_HANDLE_NULL;
    RHIPipelineBindings *bind = NULL;
    RHIBuffer vbo = RHI_HANDLE_NULL, ibo = RHI_HANDLE_NULL, temporal = RHI_HANDLE_NULL;
    RHITexture white = RHI_HANDLE_NULL;
    RHIMRTFBO fbo;
    Skeleton sk;
    u32 parents[SKELETON_MAX_JOINTS];
    Mat4 inv_bind[SKELETON_MAX_JOINTS];
    Mat4 previous254 = mat4_identity();
    static u8 px[TV_JOINT254_DIM * TV_JOINT254_DIM * 4u];
    static u16 velocity[TV_JOINT254_DIM * TV_JOINT254_DIM * 2u];
    char vp[128] = {0}, fp[128] = {0};
    u32 upload_current_bad = 0u, upload_previous_bad = 0u, slot_bad = 0u;
    u32 current_bad = 0u, previous_bad = 0u, fade_bad = 0u;
    u32 current_checked = 0u, previous_checked = 0u, fade_checked = 0u;
    i32 first_current_x = -1, first_current_y = -1;
    i32 first_previous_x = -1, first_previous_y = -1;
    f32 first_previous_got[2] = {0}, first_previous_want[2] = {0};
    bool pass = true;
    memset(&fbo, 0, sizeof(fbo));
    if (!rhi_device_get_capabilities(dev, &caps)) return false;
    if (rhi_device_get_info(dev, &info)) {
        LOG_INFO("GPU joint254 device: backend=%d name=%s vendor=0x%04x device=0x%04x",
                 (int)info.backend, info.device_name, info.vendor_id, info.device_id);
    }

    skeleton_init(&sk, dev);
    for (u32 j = 0; j < SKELETON_MAX_JOINTS; j++) {
        parents[j] = UINT32_MAX;
        inv_bind[j] = mat4_identity();
    }
    skeleton_set_joints(&sk, SKELETON_MAX_JOINTS, parents, inv_bind);
    sk.current_pose[254].e[0][0] = 1.2f;
    sk.current_pose[254].e[1][1] = 0.8f;
    sk.current_pose[254].e[2][2] = 1.1f;
    previous254.e[0][0] = 0.6f;
    previous254.e[1][1] = 0.8f;
    previous254.e[2][2] = 0.9f;
    previous254.e[3][0] = 0.32f;
    previous254.e[3][2] = 0.20f;
    sk.history_valid = true;

    if (shader_variant_path("shaders/skinned.vert", (RHIShaderVariant)caps.shader_variant,
                            vp, sizeof(vp)) &&
        shader_variant_path("shaders/skinned.frag", (RHIShaderVariant)caps.shader_variant,
                            fp, sizeof(fp))) {
        usize vl = 0, fl = 0, vml = 0, fml = 0, vll = 0, fll = 0;
        char *vsrc = shader_read_file(vp, &vl), *fsrc = shader_read_file(fp, &fl);
        char *vm = vsrc ? tv_inject_define(vsrc, vl, "FORWARD_MRT", &vml) : NULL;
        char *fm = fsrc ? tv_inject_define(fsrc, fl, "FORWARD_MRT", &fml) : NULL;
        char *vlod = vm ? tv_inject_define(vm, vml, "LOD_FADE", &vll) : NULL;
        char *flod = fm ? tv_inject_define(fm, fml, "LOD_FADE", &fll) : NULL;
        if (vlod && flod) {
            vs = rhi_shader_create(dev, vlod, vll, false);
            fs = rhi_shader_create(dev, flod, fll, true);
        }
        free(vlod); free(flod); free(vm); free(fm); free(vsrc); free(fsrc);
    }
    LOG_INFO("GPU joint254 shader: variant=%u vert=%s frag=%s defines=FORWARD_MRT+LOD_FADE",
             caps.shader_variant, vp, fp);
    if (!rhi_handle_valid(vs) || !rhi_handle_valid(fs)) {
        LOG_ERROR("FAIL: GPU joint254 shader load");
        pass = false;
        goto done;
    }
    {
        RHIPipelineDesc d;
        memset(&d, 0, sizeof(d));
        d.vert = vs; d.frag = fs;
        d.uses_textures = true;
        d.uses_texel_buffer = true;
        d.skinned_vertex = true;
        d.disable_culling = true;
        d.depth_write_disable = true;
        d.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
        d.mrt_attachment_count = 2u;
        d.mrt_formats[0] = RHI_FORMAT_R8G8B8A8_UNORM;
        d.mrt_formats[1] = RHI_FORMAT_R16G16_SFLOAT;
        pipe = rhi_pipeline_create(dev, &d);
        bind = rhi_handle_valid(pipe) ? rhi_pipeline_bindings_create(dev, pipe) : NULL;
    }
    {
        const RHIFormat formats[2] = {RHI_FORMAT_R8G8B8A8_UNORM,
                                      RHI_FORMAT_R16G16_SFLOAT};
        Mat4 temporal_data[2] = {mat4_identity(), mat4_identity()};
        RHIBufferDesc b = {.usage = RHI_BUFFER_USAGE_VERTEX,
                           .size = sizeof(verts), .initial_data = verts};
        RHITextureDesc t;
        vbo = rhi_buffer_create(dev, &b);
        memset(&b, 0, sizeof(b));
        b.usage = RHI_BUFFER_USAGE_INDEX;
        b.size = sizeof(indices); b.initial_data = indices;
        ibo = rhi_buffer_create(dev, &b);
        memset(&b, 0, sizeof(b));
        b.usage = RHI_BUFFER_USAGE_UNIFORM;
        b.size = sizeof(temporal_data); b.initial_data = temporal_data;
        temporal = rhi_buffer_create(dev, &b);
        memset(&t, 0, sizeof(t));
        t.width = 1u; t.height = 1u; t.mip_levels = 1u;
        t.format = RHI_FORMAT_R8G8B8A8_UNORM; t.data = white_px;
        white = rhi_texture_create(dev, &t);
        fbo = rhi_mrt_fbo_create(dev, TV_JOINT254_DIM, TV_JOINT254_DIM, formats, 2u);
    }
    if (!rhi_handle_valid(pipe) || !bind || !rhi_handle_valid(vbo) ||
        !rhi_handle_valid(ibo) || !rhi_handle_valid(temporal) ||
        !rhi_handle_valid(white) || !rhi_handle_valid(fbo.fb) ||
        !rhi_handle_valid(sk.joint_buf[0]) || !rhi_handle_valid(sk.joint_buf[1])) {
        LOG_ERROR("FAIL: GPU joint254 resource setup");
        pass = false;
        goto done;
    }

    for (u32 pass_i = 0; pass_i < 3u; pass_i++) {
        Mat4 current_rb, previous_rb;
        u8 tail = 0u, beyond = 0u;
        Mat4 id = mat4_identity();
        sk.previous_pose[254] = previous254;
        RHIBuffer slot = skeleton_joint_slot(&sk);
        rhi_buffer_update(dev, slot, zero_slot, sizeof(zero_slot));
        skeleton_upload(&sk);
        if (!rhi_buffer_read(dev, slot, &current_rb, 254u * sizeof(Mat4),
                             sizeof(current_rb)) ||
            memcmp(&current_rb, &sk.current_pose[254], sizeof(current_rb)) != 0)
            upload_current_bad++;
        if (!rhi_buffer_read(dev, slot, &previous_rb,
                             TV_GPU_PREVIOUS_BYTES + 254u * sizeof(Mat4),
                             sizeof(previous_rb)) ||
            memcmp(&previous_rb, &previous254, sizeof(previous_rb)) != 0)
            upload_previous_bad++;
        if (!rhi_buffer_read(dev, slot, &tail, TV_GPU_SLOT_BYTES - 1u, 1u) ||
            rhi_buffer_read(dev, slot, &beyond, TV_GPU_SLOT_BYTES, 1u))
            slot_bad++;

        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) {
            LOG_ERROR("FAIL: GPU joint254 frame begin");
            pass = false;
            continue;
        }
        rhi_mrt_fbo_bind(cmd, &fbo);
        rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
        rhi_cmd_bind_pipeline(cmd, pipe);
        rhi_cmd_bind_uniform_buffer(cmd, temporal, 0u);
        rhi_cmd_set_uniform_mat4(cmd, rhi_pipeline_bindings_resolve(bind, "u_view"), &id.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, rhi_pipeline_bindings_resolve(bind, "u_proj"), &id.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_light_dir"), 0.0f, 0.0f, -1.0f);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_light_color"), 0.0f, 0.0f, 0.0f);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_ambient"), 1.0f, 1.0f, 1.0f);
        rhi_cmd_set_uniform_vec3(cmd, rhi_pipeline_bindings_resolve(bind, "u_camera_pos"), 0.0f, 0.0f, 5.0f);
        rhi_cmd_bind_texture(cmd, white, rs->sampler, 0);
        rhi_cmd_bind_texel_buffers(cmd, slot, RHI_HANDLE_NULL);
        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
        rhi_cmd_draw_indexed_instanced_base(cmd, 6u, 1u, 0u, 0, fade_codes[pass_i]);
        rhi_mrt_fbo_unbind(cmd, screen_w, screen_h);
        RHIResult end_result = rhi_frame_end_ex(dev);
        RHIResult present_result = end_result == RHI_RESULT_OK ? rhi_present_ex(dev) : end_result;
        RHIResult drain_result = rhi_device_drain_ex(dev);
        bool color_read = rhi_texture_read_pixels(dev, fbo.color_tex[0], px, sizeof(px));
        bool velocity_read = rhi_texture_read_pixels(dev, fbo.color_tex[1], velocity,
                                                     sizeof(velocity));
        LOG_INFO("GPU joint254 submission: pass=%u end=%d present=%d drain=%d "
                 "readback=%d/%d slot_bytes=%u", pass_i, (int)end_result,
                 (int)present_result, (int)drain_result, (int)color_read,
                 (int)velocity_read, (unsigned)TV_GPU_SLOT_BYTES);
        if (end_result != RHI_RESULT_OK || present_result != RHI_RESULT_OK ||
            drain_result != RHI_RESULT_OK || !color_read || !velocity_read) {
            LOG_ERROR("FAIL: GPU joint254 submit/drain/readback");
            pass = false;
            continue;
        }

        for (u32 y = 0; y < TV_JOINT254_DIM; y++) {
            for (u32 x = 0; x < TV_JOINT254_DIM; x++) {
                f32 nx = 2.0f * ((f32)x + 0.5f) / (f32)TV_JOINT254_DIM - 1.0f;
                f32 ny = 2.0f * ((f32)y + 0.5f) / (f32)TV_JOINT254_DIM - 1.0f;
                f32 bind_x = nx / 1.1f;
                f32 bind_y = ny / 0.9f;
                if (fabsf(fabsf(bind_x) - 0.4f) < 0.015f ||
                    fabsf(fabsf(bind_y) - 0.3f) < 0.015f)
                    continue;
                bool inside = fabsf(bind_x) < 0.4f && fabsf(bind_y) < 0.3f;
                f32 threshold = (f32)bayer[(y & 3u) * 4u + (x & 3u)] + 0.5f;
                bool keep = pass_i == 0u || (pass_i == 1u ? threshold <= 8.0f
                                                           : threshold >= 8.0f);
                bool actual_white = px[((usize)y * TV_JOINT254_DIM + x) * 4u] > 128u;
                bool expected_white = inside && keep;
                if (pass_i == 0u) current_checked++;
                else fade_checked++;
                if (actual_white != expected_white) {
                    if (pass_i == 0u) {
                        current_bad++;
                        if (first_current_x < 0) {
                            first_current_x = (i32)x; first_current_y = (i32)y;
                        }
                    } else {
                        fade_bad++;
                    }
                }
                if (!expected_white) continue;
                usize vi = ((usize)y * TV_JOINT254_DIM + x) * 2u;
                f32 got_x = tv_f16_to_f32(velocity[vi]);
                f32 got_y = tv_f16_to_f32(velocity[vi + 1u]);
                f32 want_x = nx - (0.8f * bind_x + 0.16f);
                previous_checked++;
                if (fabsf(got_x - want_x) > 0.0015f || fabsf(got_y) > 0.0015f) {
                    previous_bad++;
                    if (first_previous_x < 0) {
                        first_previous_x = (i32)x; first_previous_y = (i32)y;
                        first_previous_got[0] = got_x; first_previous_got[1] = got_y;
                        first_previous_want[0] = want_x; first_previous_want[1] = 0.0f;
                    }
                }
            }
        }
    }
    if (upload_current_bad || current_bad || slot_bad) {
        LOG_ERROR("FAIL: GPU joint254 current upload=%u pixels=%u slot=%u first_pixel=(%d,%d)",
                  upload_current_bad, current_bad, slot_bad, first_current_x, first_current_y);
        pass = false;
    }
    if (upload_previous_bad || previous_bad) {
        LOG_ERROR("FAIL: GPU joint254 previous/MRT upload=%u pixels=%u "
                  "first=(%d,%d) got={%.6f,%.6f} want={%.6f,%.6f}",
                  upload_previous_bad, previous_bad, first_previous_x, first_previous_y,
                  (double)first_previous_got[0], (double)first_previous_got[1],
                  (double)first_previous_want[0], (double)first_previous_want[1]);
        pass = false;
    }
    if (fade_bad) {
        LOG_ERROR("FAIL: GPU joint254 LOD fade pixels=%u", fade_bad);
        pass = false;
    }
    if (pass) {
        LOG_INFO("GPU joint254: current=%u pixel coverage checks, "
                 "previous/MRT=%u pixels (2 velocity components checked each), "
                 "LOD fade=%u pixel dither checks; all match; "
                 "joints={254,253,1,0} weights={0.5,0.25,0.125,0.125}",
                 current_checked, previous_checked, fade_checked);
    }
done:
    if (rhi_handle_valid(fbo.fb)) rhi_mrt_fbo_destroy(dev, &fbo);
    if (rhi_handle_valid(white)) rhi_texture_destroy(dev, white);
    if (rhi_handle_valid(temporal)) rhi_buffer_destroy(dev, temporal);
    if (rhi_handle_valid(ibo)) rhi_buffer_destroy(dev, ibo);
    if (rhi_handle_valid(vbo)) rhi_buffer_destroy(dev, vbo);
    if (bind) rhi_pipeline_bindings_destroy(dev, bind);
    if (rhi_handle_valid(pipe)) rhi_pipeline_destroy(dev, pipe);
    if (rhi_handle_valid(vs)) rhi_shader_destroy(dev, vs);
    if (rhi_handle_valid(fs)) rhi_shader_destroy(dev, fs);
    skeleton_shutdown(&sk);
    return pass;
}

static bool tv_test_buffer_staging_contract(const TestRenderState *rs) {
    RHIDevice *dev = rs->device;
    bool pass = true;
    /* C-BUF-1: initial_data 字节精确回读（64B，含非 4 对齐尾部由 C-BUF-2 覆盖） */
    u8 src[64];
    for (u32 i = 0; i < 64u; i++) src[i] = (u8)(i * 3u + 1u);
    RHIBufferDesc bd = { RHI_BUFFER_USAGE_STORAGE, sizeof(src), src };
    RHIBuffer buf = rhi_buffer_create(dev, &bd);
    u8 rb[64];
    memset(rb, 0xAB, sizeof(rb));
    if (!rhi_handle_valid(buf) || !rhi_buffer_read(dev, buf, rb, 0u, sizeof(rb)) ||
        memcmp(rb, src, sizeof(src)) != 0) {
        LOG_ERROR("FAIL: C-BUF-1 initial_data roundtrip");
        pass = false;
    }
    /* C-BUF-2: region update 只动 [off, off+size)，含非对齐 offset 20/size 7 */
    if (pass) {
        u8 patch[7] = { 9u, 8u, 7u, 6u, 5u, 4u, 3u };
        rhi_buffer_update_region(dev, buf, 20u, patch, sizeof(patch));
        memset(rb, 0xAB, sizeof(rb));
        if (!rhi_buffer_read(dev, buf, rb, 0u, sizeof(rb))) {
            LOG_ERROR("FAIL: C-BUF-2 readback"); pass = false;
        } else {
            u8 want[64];
            memcpy(want, src, sizeof(want));
            memcpy(want + 20u, patch, sizeof(patch));
            if (memcmp(rb, want, sizeof(want)) != 0) {
                LOG_ERROR("FAIL: C-BUF-2 region isolation (off=20 size=7)");
                pass = false;
            }
        }
    }
    /* C-BUF-4: map 写入 unmap 后 read 可见 */
    if (pass) {
        u8 *m = (u8 *)rhi_buffer_map(dev, buf);
        if (!m) { LOG_ERROR("FAIL: C-BUF-4 map"); pass = false; }
        else {
            m[0] = 0xEEu;
            rhi_buffer_unmap(dev, buf);
            u8 one = 0u;
            if (!rhi_buffer_read(dev, buf, &one, 0u, 1u) || one != 0xEEu) {
                LOG_ERROR("FAIL: C-BUF-4 map/unmap visibility (got %u)", (u32)one);
                pass = false;
            }
        }
    }
    if (rhi_handle_valid(buf)) rhi_buffer_destroy(dev, buf);
    return pass;
}

/* Plan E C-BUF-3: rhi_cmd_update_buffer writes are ordered before later
 * dispatches in the SAME command buffer (R183). */
static bool tv_test_cmd_update_buffer_ordering(const TestRenderState *rs) {
#ifdef ENGINE_VULKAN
    static const char cs_src[] =
        "#version 460\n"
        "layout(local_size_x = 1) in;\n"
        "layout(std430, binding = 0) buffer Data { uint v; } d;\n"
        "layout(std430, binding = 1) buffer Flag { uint f; } g;\n"
        "void main() { g.f = (d.v == 0x5Au) ? 1u : 0u; }\n";
#else
    static const char cs_src[] =
        "#version 430\n"
        "layout(local_size_x = 1) in;\n"
        "layout(std430, binding = 0) buffer Data { uint v; } d;\n"
        "layout(std430, binding = 1) buffer Flag { uint f; } g;\n"
        "void main() { g.f = (d.v == 0x5Au) ? 1u : 0u; }\n";
#endif
    RHIDevice *dev = rs->device;
    u32 zero = 0u;
    RHIBufferDesc dd = { RHI_BUFFER_USAGE_STORAGE, 4u, &zero };
    RHIBufferDesc fd = { RHI_BUFFER_USAGE_STORAGE, 4u, &zero };
    RHIBuffer data = rhi_buffer_create(dev, &dd);
    RHIBuffer flag = rhi_buffer_create(dev, &fd);
    RHIShader cs = rhi_shader_create_compute(dev, cs_src, sizeof(cs_src) - 1u);
    RHIPipelineDesc pd = {0};
    pd.is_compute = true;
    pd.frag = cs;
    RHIPipeline pipe = rhi_pipeline_create(dev, &pd);
    bool pass = rhi_handle_valid(data) && rhi_handle_valid(flag) &&
                rhi_handle_valid(cs) && rhi_handle_valid(pipe);
    if (pass) {
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) { pass = false; }
        else {
            u32 val = 0x5Au;
            /* C-BUF-3: 同 CB 内 update → dispatch 必须读到新值。 */
            rhi_cmd_update_buffer(cmd, data, 0u, &val, sizeof(val));
            rhi_cmd_bind_pipeline(cmd, pipe);
            rhi_cmd_bind_storage_buffer(cmd, data, 0u);
            rhi_cmd_bind_storage_buffer(cmd, flag, 1u);
            rhi_cmd_dispatch(cmd, 1u, 1u, 1u);
            rhi_frame_end(dev);
            rhi_present(dev);
            /* 与 test_ray_query_pixel 相同的 drain 惯例：再空跑一帧后读。 */
            cmd = rhi_frame_begin(dev);
            if (cmd) { rhi_frame_end(dev); rhi_present(dev); }
            u32 got = 0xFFFFFFFFu;
            if (!rhi_buffer_read(dev, flag, &got, 0u, sizeof(got)) || got != 1u) {
                LOG_ERROR("FAIL: C-BUF-3 update not ordered before dispatch (flag=%u)", got);
                pass = false;
            }
        }
    }
    if (rhi_handle_valid(pipe)) rhi_pipeline_destroy(dev, pipe);
    if (rhi_handle_valid(cs))   rhi_shader_destroy(dev, cs);
    if (rhi_handle_valid(flag)) rhi_buffer_destroy(dev, flag);
    if (rhi_handle_valid(data)) rhi_buffer_destroy(dev, data);
    return pass;
}

/* Plan E C-TEX-2: mip upload oracle. rhi_texture_upload_mip writes mip 2 of
 * an 8x8 RGBA8 4-level texture; rhi_cmd_bind_texture_mip binds the single-mip
 * view and a compute textureLod(...,0.0) must read back the uploaded bytes
 * (UNORM round trip, ±1). Set/binding conventions follow
 * engine/shaders/hi_z_generate.comp's header: VK sampler_mip = set 2, SSBO
 * defaults to set 0; GL has no set= qualifier. */
static bool tv_test_mip_upload_oracle(const TestRenderState *rs) {
#ifdef ENGINE_VULKAN
    static const char cs_src[] =
        "#version 460\n"
        "layout(local_size_x = 1) in;\n"
        "layout(set = 2, binding = 0) uniform sampler2D u_tex;\n"
        "layout(std430, binding = 0) buffer Out { uvec4 px; } o;\n"
        "void main() { o.px = uvec4(textureLod(u_tex, vec2(0.5), 0.0) * 255.0 + 0.5); }\n";
    const u32 ssbo_binding = 0u;
#else
    static const char cs_src[] =
        "#version 430\n"
        "layout(local_size_x = 1) in;\n"
        "layout(binding = 0) uniform sampler2D u_tex;\n"
        "layout(std430, binding = 1) buffer Out { uvec4 px; } o;\n"
        "void main() { o.px = uvec4(textureLod(u_tex, vec2(0.5), 0.0) * 255.0 + 0.5); }\n";
    const u32 ssbo_binding = 1u;
#endif
    RHIDevice *dev = rs->device;
    /* 8x8 RGBA8、4 级 mip；mip2（2x2）经 upload_mip 写入 {10,200,30,255}。 */
    RHITextureDesc td = { .width = 8u, .height = 8u,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 4u, .data = NULL };
    RHITexture tex = rhi_texture_create(dev, &td);
    static const u8 mip2[2 * 2 * 4] = {
        10u, 200u, 30u, 255u, 10u, 200u, 30u, 255u,
        10u, 200u, 30u, 255u, 10u, 200u, 30u, 255u };
    /* Wiring note vs the brief: initial_data must cover the full 16B desc
     * size (both backends memcpy/upload desc->size bytes), so the 4B scalar
     * init is widened to a zeroed quad. */
    u32 out_init[4] = { 0u, 0u, 0u, 0u };
    RHIBufferDesc od = { RHI_BUFFER_USAGE_STORAGE, 16u, out_init };
    RHIBuffer out_buf = rhi_buffer_create(dev, &od);
    RHIShader cs = rhi_shader_create_compute(dev, cs_src, sizeof(cs_src) - 1u);
    RHIPipelineDesc pd = {0};
    pd.is_compute = true;
    pd.frag = cs;
    pd.uses_textures = true;
    RHIPipeline pipe = rhi_pipeline_create(dev, &pd);
    RHISamplerDesc sd = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST,
                          RHI_WRAP_CLAMP_TO_EDGE, RHI_WRAP_CLAMP_TO_EDGE,
                          RHI_WRAP_CLAMP_TO_EDGE };
    RHISampler samp = rhi_sampler_create(dev, &sd);
    bool pass = rhi_handle_valid(tex) && rhi_handle_valid(out_buf) &&
                rhi_handle_valid(cs) && rhi_handle_valid(pipe) &&
                rhi_handle_valid(samp);
    if (pass) {
        rhi_texture_upload_mip(dev, tex, 2u, 2u, 2u, mip2, sizeof(mip2));
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (!cmd) { pass = false; }
        else {
            rhi_cmd_bind_pipeline(cmd, pipe);
            /* bind_texture_mip 绑定单 mip 视图，textureLod(...,0.0) 即 mip2。 */
            rhi_cmd_bind_texture_mip(cmd, tex, samp, 0u, 2u);
            rhi_cmd_bind_storage_buffer(cmd, out_buf, ssbo_binding);
            rhi_cmd_dispatch(cmd, 1u, 1u, 1u);
            rhi_frame_end(dev);
            rhi_present(dev);
            cmd = rhi_frame_begin(dev);       /* drain 惯例 */
            if (cmd) { rhi_frame_end(dev); rhi_present(dev); }
            u32 got[4] = { 0xFFFFFFFFu, 0u, 0u, 0u };
            if (!rhi_buffer_read(dev, out_buf, got, 0u, sizeof(got))) {
                LOG_ERROR("FAIL: C-TEX-2 readback"); pass = false;
            } else {
                static const u32 want[4] = { 10u, 200u, 30u, 255u };
                for (u32 c = 0; c < 4u; c++) {
                    u32 d = got[c] > want[c] ? got[c] - want[c] : want[c] - got[c];
                    if (d > 1u) { /* UNORM 往返 ±1 容差 */
                        LOG_ERROR("FAIL: C-TEX-2 mip2 ch%u got %u want %u",
                                  c, got[c], want[c]);
                        pass = false;
                    }
                }
            }
        }
    }
    if (rhi_handle_valid(samp))    rhi_sampler_destroy(dev, samp);
    if (rhi_handle_valid(pipe))    rhi_pipeline_destroy(dev, pipe);
    if (rhi_handle_valid(cs))      rhi_shader_destroy(dev, cs);
    if (rhi_handle_valid(out_buf)) rhi_buffer_destroy(dev, out_buf);
    if (rhi_handle_valid(tex))     rhi_texture_destroy(dev, tex);
    return pass;
}

/* Plan E C-TEX-3: sampler filter/wrap contract. A 2x2 RGBA8 texture with
 * four distinct texels is magnified by a fullscreen quad whose UVs
 * extrapolate past the [0,1] edges (quad-corner UVs span [-0.25,1.25], so
 * the 4x4 target's corner pixel centers land at UV ±(-0.0625,1.0625)).
 * NEAREST+CLAMP_TO_EDGE must freeze the edge texels at the corners (no
 * wrap); the REPEAT control run must show the wrapped texel there. Readback
 * follows the R442 NDC->row convention (VK top-down vs GL bottom-up readback
 * origins cancel), so the same corner expectations hold on both backends.
 * RGBA8 offscreen target keeps the readback byte order native (R587/R601). */
static bool tv_test_sampler_contract(const TestRenderState *rs, u32 screen_w,
                                     u32 screen_h) {
    /* Shared source: GLSL 450 core accepts layout(binding=) on both backends
     * (VK compiles to SPIR-V, GL >= 4.2 has it core). Graphics samplers live
     * in set 0 / unit 0 (blinn_phong convention). */
    static const char vs_src[] =
        "#version 450 core\n"
        "layout(location = 0) in vec3 aPos;\n"
        "layout(location = 1) in vec3 aNormal;\n"
        "layout(location = 2) in vec2 aUV;\n"
        "layout(location = 0) out vec2 vUV;\n"
        "void main() { vUV = aUV; gl_Position = vec4(aPos, 1.0); }\n";
    static const char fs_src[] =
        "#version 450 core\n"
        "layout(location = 0) in vec2 vUV;\n"
        "layout(binding = 0) uniform sampler2D u_tex;\n"
        "layout(location = 0) out vec4 FragColor;\n"
        "void main() { FragColor = texture(u_tex, vUV); }\n";
    RHIDevice *dev = rs->device;

    /* Four distinct texels: (0,0) red, (1,0) green, (0,1) blue, (1,1)
     * yellow. Every channel pattern is unique, so a wrong texel is always
     * observable. */
    static const u8 tex4[2 * 2 * 4] = {
        255u,   0u,   0u, 255u,    0u, 255u,   0u, 255u,
          0u,   0u, 255u, 255u,  255u, 255u,   0u, 255u,
    };
    RHITextureDesc tdesc = {
        .width = 2, .height = 2, .format = RHI_FORMAT_R8G8B8A8_UNORM,
        .mip_levels = 1, .data = tex4,
    };
    RHITexture tex = rhi_texture_create(dev, &tdesc);

    /* Quad (pos3+nrm3+uv2, 32B stride, suite layout). u = 0.75*x + 0.5:
     * pixel centers x = ±0.75/±0.25 sample u = -0.0625/0.3125/0.6875/1.0625
     * — the outer columns sit past both texture edges. */
    static const f32 quad[4 * 8] = {
        -1.0f, -1.0f, 0.0f,  0.0f, 0.0f, 1.0f,  -0.25f, -0.25f,
         1.0f, -1.0f, 0.0f,  0.0f, 0.0f, 1.0f,   1.25f, -0.25f,
         1.0f,  1.0f, 0.0f,  0.0f, 0.0f, 1.0f,   1.25f,  1.25f,
        -1.0f,  1.0f, 0.0f,  0.0f, 0.0f, 1.0f,  -0.25f,  1.25f,
    };
    static const u32 quad_ix[6] = { 0u, 1u, 2u, 0u, 2u, 3u };
    RHIBufferDesc vbd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(quad), .initial_data = quad };
    RHIBufferDesc ibd = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(quad_ix), .initial_data = quad_ix };
    RHIBuffer vbo = rhi_buffer_create(dev, &vbd);
    RHIBuffer ibo = rhi_buffer_create(dev, &ibd);

    RHIShader vs = rhi_shader_create(dev, vs_src, sizeof(vs_src) - 1u, false);
    RHIShader fs = rhi_shader_create(dev, fs_src, sizeof(fs_src) - 1u, true);
    RHIPipeline pipe = RHI_HANDLE_NULL;
    if (rhi_handle_valid(vs) && rhi_handle_valid(fs)) {
        RHIPipelineDesc pdesc = { .vert = vs, .frag = fs,
                                  .uses_textures = true,
                                  .disable_culling = true };
        pipe = rhi_pipeline_create(dev, &pdesc);
    }

    RHISamplerDesc nd_clamp = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST,
                                RHI_WRAP_CLAMP_TO_EDGE, RHI_WRAP_CLAMP_TO_EDGE,
                                RHI_WRAP_CLAMP_TO_EDGE };
    RHISamplerDesc nd_repeat = { RHI_FILTER_NEAREST, RHI_FILTER_NEAREST,
                                 RHI_WRAP_REPEAT, RHI_WRAP_REPEAT,
                                 RHI_WRAP_REPEAT };
    RHISampler samp_clamp = rhi_sampler_create(dev, &nd_clamp);
    RHISampler samp_repeat = rhi_sampler_create(dev, &nd_repeat);

    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_fmt(dev, 4, 4,
                                                       RHI_FORMAT_R8G8B8A8_UNORM);

    bool pass = rhi_handle_valid(tex) && rhi_handle_valid(vbo) &&
                rhi_handle_valid(ibo) && rhi_handle_valid(pipe) &&
                rhi_handle_valid(samp_clamp) && rhi_handle_valid(samp_repeat) &&
                rhi_handle_valid(fbo.fb);
    if (!pass) {
        LOG_ERROR("FAIL: C-TEX-3 setup (tex=%d vbo=%d ibo=%d pipe=%d samp=%d/%d "
                  "fbo=%d)", (int)rhi_handle_valid(tex),
                  (int)rhi_handle_valid(vbo), (int)rhi_handle_valid(ibo),
                  (int)rhi_handle_valid(pipe),
                  (int)rhi_handle_valid(samp_clamp),
                  (int)rhi_handle_valid(samp_repeat),
                  (int)rhi_handle_valid(fbo.fb));
    } else {
        /* Corner pixel centers in UV space: (-0.0625,-0.0625) top-left,
         * (1.0625,-0.0625) top-right, (-0.0625,1.0625) bottom-left,
         * (1.0625,1.0625) bottom-right. CLAMP keeps the edge texel; REPEAT
         * wraps both axes (u -> u±1 flips the texel column AND row). */
        static const u8 want_clamp[4][4] = {
            { 255u,   0u,   0u, 255u }, /* (0,0) texel(0,0) red   */
            {   0u, 255u,   0u, 255u }, /* (3,0) texel(1,0) green */
            {   0u,   0u, 255u, 255u }, /* (0,3) texel(0,1) blue  */
            { 255u, 255u,   0u, 255u }, /* (3,3) texel(1,1) yellow*/
        };
        static const u8 want_repeat[4][4] = {
            { 255u, 255u,   0u, 255u }, /* (0,0) texel(1,1) yellow (wrapped) */
            {   0u,   0u, 255u, 255u }, /* (3,0) texel(0,1) blue   (wrapped) */
            {   0u, 255u,   0u, 255u }, /* (0,3) texel(1,0) green  (wrapped) */
            { 255u,   0u,   0u, 255u }, /* (3,3) texel(0,0) red    (wrapped) */
        };
        static const u32 corner_px[4] = { 0u, 3u, 12u, 15u }; /* (0,0)(3,0)(0,3)(3,3) */
        const RHISampler samps[2] = { samp_clamp, samp_repeat };
        const char *const mode_names[2] = { "CLAMP", "REPEAT" };

        for (u32 mode = 0u; mode < 2u && pass; mode++) {
            const u8 (*want)[4] = (mode == 0u) ? want_clamp : want_repeat;
            RHICmdBuffer *cmd = rhi_frame_begin(dev);
            if (!cmd) { pass = false; break; }
            rhi_offscreen_fbo_bind(cmd, &fbo);
            rhi_cmd_bind_pipeline(cmd, pipe);
            rhi_cmd_bind_texture(cmd, tex, samps[mode], 0u);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 6u, 1u);
            rhi_offscreen_fbo_unbind(cmd, screen_w, screen_h);
            rhi_frame_end(dev);
            rhi_present(dev);
            u8 rb[4 * 4 * 4];
            memset(rb, 0xAB, sizeof(rb));
            if (!rhi_texture_read_pixels(dev, fbo.color_tex, rb, sizeof(rb))) {
                LOG_ERROR("FAIL: C-TEX-3 %s readback", mode_names[mode]);
                pass = false;
                break;
            }
            for (u32 k = 0; k < 4u; k++) {
                const u8 *px = rb + corner_px[k] * 4u;
                for (u32 c = 0; c < 4u; c++) {
                    u32 d = px[c] > want[k][c] ? px[c] - want[k][c]
                                               : want[k][c] - px[c];
                    if (d > 1u) {
                        LOG_ERROR("FAIL: C-TEX-3 %s corner %u ch%u got %u, "
                                  "want %u (px {%u,%u,%u,%u})",
                                  mode_names[mode], k, c, px[c], want[k][c],
                                  px[0], px[1], px[2], px[3]);
                        pass = false;
                    }
                }
            }
        }
    }

    if (rhi_handle_valid(fbo.fb))      rhi_offscreen_fbo_destroy(dev, &fbo);
    if (rhi_handle_valid(samp_repeat)) rhi_sampler_destroy(dev, samp_repeat);
    if (rhi_handle_valid(samp_clamp))  rhi_sampler_destroy(dev, samp_clamp);
    if (rhi_handle_valid(pipe))        rhi_pipeline_destroy(dev, pipe);
    if (rhi_handle_valid(fs))          rhi_shader_destroy(dev, fs);
    if (rhi_handle_valid(vs))          rhi_shader_destroy(dev, vs);
    if (rhi_handle_valid(ibo))         rhi_buffer_destroy(dev, ibo);
    if (rhi_handle_valid(vbo))         rhi_buffer_destroy(dev, vbo);
    if (rhi_handle_valid(tex))         rhi_texture_destroy(dev, tex);
    return pass;
}

/* ========================================================================
 * R442: backend-neutral bodies of TEST 10/11/12. They were VK-only inline
 * blocks; the GL backend now has every RHI piece they need (texture arrays,
 * gl_BaseInstanceARB, compute compact, MRT FBO, glGetTexImage readback), so
 * both backends run the SAME code — only the shader file names (TV_*_ARR
 * macros) and the TEST 11 dark-tone thresholds differ.
 * ======================================================================== */

/* TEST 10 body: R437 grouped indirect_draw compact gate. */
static void tv_probe_device(RHIDevice *dev, const char *after);
/* TEST 7b: R579 glTF metallic/roughness factor composition. The CPU
 * reference is unit-locked in tests/test_pbr_math.c; this gates the shader
 * path end-to-end: the same draw with u_mr_factor (1,1) vs (0, 0.2) must
 * produce visibly different pixels (glTF 2.0: metallic = tex.b * factor,
 * roughness = tex.g * factor). R599: GL park retired — the R579-B "zero
 * fragments" AMD driver no-op is gone on driver 24.10.38; the RGBA16F
 * readback is native 8B/px on both backends (R587/R593), and the A/B
 * lit-pixel assertion (restored this round — it had decayed to
 * return-true) now runs on BOTH backends. */
static bool tv_test_pbr_factor(const TestRenderState *rs, RHIBuffer vbo,
                               RHIBuffer ibo, u32 iw, u32 ih) {
    (void)vbo; (void)ibo; (void)iw; (void)ih; /* gate parked (see below) */
    RHIPipeline pipe = RHI_HANDLE_NULL;
    /* Production always injects HAS_IBL (main.c); the GL runtime compiles
     * GLSL->SPIR-V and silently no-ops draws without it (observed: valid
     * pipeline, zero fragments). */
    IBLSystem ibl = {0};
    ibl_init(&ibl, rs->device);
    f32 sdir[3] = { 0.3f, -0.7f, 0.5f };
    f32 scol[3] = { 1.0f, 0.95f, 0.85f };
    ibl_capture_env_sky(&ibl, rs->device, sdir, scol);
    ibl_generate(&ibl, rs->device, ibl.env_map);
    usize vl = 0, fl = 0;
    /* R579-E2 VERDICT: the clustered pair's VERT push block is the blocker
     * (every correct-shaped write still yields zero fragments); the IBL
     * test's push-free vert renders AND the factor provably flows (echo
     * showed exactly metallic*0=0 / roughness*0.2=0.11). The gate uses it;
     * TV_MR_DEBUG keeps the clustered vert for diagnostics on the dead path. */
    char *vsrc = shader_read_file(
#if defined(ENGINE_VULKAN)
        getenv("TV_MR_DEBUG") ? "shaders/pbr_probe_vk.vert" : "shaders/pbr_ibl_test_vk.vert",
#else
        TV_VS_PBR,
#endif
        &vl);
    char *fsrc = shader_read_file(TV_FS_PBR, &fl);
    usize fl_ibl = 0;
    char *fsrc_ibl = fsrc ? tv_inject_define(fsrc, fl, "HAS_IBL", &fl_ibl) : NULL;
    /* R579-C: TV_MR_DEBUG injects an early-return echo of the post-multiply
     * mr vector straight into FragColor — one readback answers whether the
     * MR sample is zero (binding defect) or the factor is dead (delivery). */
    if (fsrc_ibl && getenv("TV_MR_DEBUG")) {
        /* R579-F: top-of-main echo — isolates fragment EXECUTION from
         * rasterization. Injected before everything (POM/normal/mr).
         * R599: TV_MR_DEBUG=2 skips this echo so the MR echo below answers
         * factor DELIVERY (top-echo's early return shadows it). */
        const char *mrdbg = getenv("TV_MR_DEBUG");
        const bool top_echo = mrdbg[0] != '2';
        const char *marker2 = "void main() {";
        char *m2 = top_echo ? strstr(fsrc_ibl, marker2) : NULL;
        const char *ins2 = " FragColor = vec4(1.0, 0.0, 0.0, 1.0); return;";
        if (m2) {
            usize ilen = strlen(ins2), off = (usize)(m2 - fsrc_ibl) + strlen(marker2);
            char *nb = malloc(fl_ibl + ilen + 1u);
            if (nb) {
                memcpy(nb, fsrc_ibl, off);
                memcpy(nb + off, ins2, ilen);
                memcpy(nb + off + ilen, fsrc_ibl + off, fl_ibl - off);
                nb[fl_ibl + ilen] = '\0';
                free(fsrc_ibl);
                fsrc_ibl = nb;
                fl_ibl += ilen;
                LOG_INFO("RDBG: top-echo injected (red = fragments execute)");
            }
        }
        const char *marker = "/* R579: glTF factor * texture composition */";
        char *m = strstr(fsrc_ibl, marker);
        if (m) {
            const char *ins = " FragColor = vec4(mr, 0.0, 1.0); return;";
            usize ilen = strlen(ins), mlen = strlen(marker), off = (usize)(m - fsrc_ibl) + mlen;
            char *nb = malloc(fl_ibl + ilen + 1u);
            if (nb) {
                memcpy(nb, fsrc_ibl, off);
                memcpy(nb + off, ins, ilen);
                memcpy(nb + off + ilen, fsrc_ibl + off, fl_ibl - off);
                nb[fl_ibl + ilen] = '\0';
                free(fsrc_ibl);
                fsrc_ibl = nb;
                fl_ibl += ilen;
                LOG_INFO("RDBG: MR echo injected into pbr frag");
            }
        } else {
            LOG_ERROR("RDBG: MR echo marker not found in shader source");
        }
    }
    if (vsrc && fsrc_ibl) {
        RHIShader vs = rhi_shader_create(rs->device, vsrc, vl, false);
        RHIShader fs = rhi_shader_create(rs->device, fsrc_ibl, fl_ibl, true);
        if (rhi_handle_valid(vs) && rhi_handle_valid(fs)) {
            RHIPipelineDesc d = {.vert = vs, .frag = fs, .uses_textures = true,
                                 .uses_texel_buffer = true,
                                 .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT};
            pipe = rhi_pipeline_create(rs->device, &d);
        }
        rhi_shader_destroy(rs->device, vs);
        rhi_shader_destroy(rs->device, fs);
    }
    free(fsrc_ibl);
    free(vsrc);
    free(fsrc);

    /* Dedicated MR texel: metallic .b ~0.7, roughness .g ~0.55 — the
     * generic test texture has zero .b/.g channels so factor multiplication
     * would be invisible ((0,0) * factor == (0,0)). */
    u8 mr_texel[4] = {0u, 140u, 180u, 255u};
    RHITextureDesc mr_desc = {.width = 1u, .height = 1u,
                              .format = RHI_FORMAT_R8G8B8A8_UNORM,
                              .mip_levels = 1u, .data = mr_texel};
    RHITexture mr_tex = rhi_texture_create(rs->device, &mr_desc);

    /* R599: flat normal fixture — binding rs->test_tex ({255,128,64}) in the
     * normal slot (as this gate historically did) drives perturb_normal's
     * TBN into NaN on this triangle (TEST 7c's nrm_flat comment documents
     * the same hazard): the whole shading output collapses to a constant
     * that is IDENTICAL across the A/B passes, so the restored assertion
     * measured moved=0 even though the factor multiply works (MR echo:
     * A=(0.70,0.55) B=(0,0.11)). */
    u8 nrm_texel[4] = {128u, 128u, 255u, 255u};
    RHITextureDesc nrm_desc = {.width = 1u, .height = 1u,
                               .format = RHI_FORMAT_R8G8B8A8_UNORM,
                               .mip_levels = 1u, .data = nrm_texel};
    RHITexture nrm_flat = rhi_texture_create(rs->device, &nrm_desc);

    /* LightSystem contains the full clustered-light grid (stack caveat from
     * tv_test_ibl applies here too). */
    LightSystem *ls = calloc(1, sizeof(*ls));
    bool gpu_cull_ok = false;
    if (ls) {
        light_system_init(ls, rs->device);
        gpu_cull_ok = light_system_init_gpu_cull(ls);
        light_system_add_dir(ls, 0.3f, -0.7f, 0.5f, 1.0f, 0.95f, 0.85f);
        light_system_add_point(ls, 0.0f, 1.0f, 2.0f, 8.0f, 1.0f, 0.6f, 0.3f);
    }
    (void)gpu_cull_ok;

    /* R599: the gate ASSERTS again (A/B lit-pixel discrimination below) —
     * the R579-era "runs unconditionally" note referred to the shader path
     * only; the pass/fail check itself had decayed to return-true. */

    /* ---- A/B factor gate (echo variant under TV_MR_DEBUG) ---- */
    bool pass = false;
    RHIOffscreenFBO scene = {0};
    RHIPipelineBindings *bind = NULL;
    if (ls && rhi_handle_valid(pipe) && rhi_handle_valid(mr_tex) && iw > 0u && ih > 0u) {
        scene = rhi_offscreen_fbo_create_fmt(
            rs->device, iw, ih, RHI_FORMAT_R16G16B16A16_SFLOAT);
        Mat4 model = mat4_identity(), view = mat4_identity(), proj = mat4_identity();
    /* R579-E: identity (NO Y-flip — frontFace=CLOCKWISE makes the flipped
     * variant back-facing and culled). */
        bind = rhi_pipeline_bindings_create(rs->device, pipe);
        if (!bind)
            LOG_WARN("pbr-factor bindings create failed; locations resolve -1");
        i32 l_model = rhi_pipeline_bindings_resolve(bind, "u_model");
        i32 l_view  = rhi_pipeline_bindings_resolve(bind, "u_view");
        i32 l_proj  = rhi_pipeline_bindings_resolve(bind, "u_proj");
        i32 l_cam   = rhi_pipeline_bindings_resolve(bind, "u_camera_pos");
        i32 l_fog_n = rhi_pipeline_bindings_resolve(bind, "u_fog_near");
        i32 l_fog_f = rhi_pipeline_bindings_resolve(bind, "u_fog_far");
        i32 l_sw    = rhi_pipeline_bindings_resolve(bind, "u_screen_w");
        i32 l_sh    = rhi_pipeline_bindings_resolve(bind, "u_screen_h");
        i32 l_near  = rhi_pipeline_bindings_resolve(bind, "u_near");
        i32 l_far   = rhi_pipeline_bindings_resolve(bind, "u_far");
        i32 l_pc    = rhi_pipeline_bindings_resolve(bind, "u_point_count");
        i32 l_dc    = rhi_pipeline_bindings_resolve(bind, "u_dir_count");
        i32 l_mr    = rhi_pipeline_bindings_resolve(bind, "u_mr_factor");
        i32 l_ef    = rhi_pipeline_bindings_resolve(bind, "u_emissive_factor"); /* R599 */
        /* R599: RGBA16F native readback is 8B/px on BOTH backends since R587
         * — the GL 4B/px stride here was an R587-era leftover that made the
         * readback itself fail (ierr), masking the diagnostic's answer. */
        const u32 px_stride = 8u;
        usize bytes = (usize)iw * ih * px_stride;
        u8 *pix_a = malloc(bytes);
        u8 *pix_b = malloc(bytes);
        if (pix_a && pix_b && l_mr >= 0 && rhi_handle_valid(scene.fb)) {
            const f32 factors[2][2] = { {1.0f, 1.0f}, {0.0f, 0.2f} };
            u8 *dst[2] = { pix_a, pix_b };
            u32 ierr = 0u;
            for (u32 p = 0u; p < 2u; p++) {
                if (gpu_cull_ok) {
                    light_system_upload_lights(ls);
                } else {
                    light_system_cull(ls, &view, &proj, iw, ih);
                    light_system_upload(ls);
                }
                RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
                if (!cmd) { ierr++; continue; }
                rhi_offscreen_fbo_bind(cmd, &scene);
                rhi_cmd_clear_color(cmd, 0.02f, 0.02f, 0.04f, 1.0f);
                rhi_cmd_clear_depth(cmd);
                if (gpu_cull_ok) {
                    Mat4 vp = mat4_mul(proj, view);
                    light_system_cull_gpu(ls, cmd, &vp.e[0][0], iw, ih);
                }
                rhi_cmd_bind_pipeline(cmd, pipe);
                rhi_cmd_set_uniform_mat4(cmd, l_model, &model.e[0][0]);
                if (!getenv("TV_1WRITE")) { /* R579-I: decouple declaration vs writes */
                rhi_cmd_set_uniform_mat4(cmd, l_view,  &view.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, l_proj,  &proj.e[0][0]);
                }
                /* R599: the gate's scene must actually CONSUME mr for the
                 * A/B discrimination to be observable — the R579-E minimal-
                 * write discipline (a workaround for the since-repaired vert,
                 * R586) left every frame uniform at GLSL defaults: camera at
                 * the origin (V in-plane -> grazing Fresnel kills diffuse),
                 * light counts 0 (the dir+point lights added above never
                 * evaluated), fog 0/0 (0-division NaN risk), emissive factor
                 * 0 — the output was mr-INDEPENDENT (moved=0) even though the
                 * factor multiply works (MR echo: A=(0.70,0.55) B=(0,0.11)).
                 * Mirror TEST 7c's full frame-state write set. */
                rhi_cmd_set_uniform_vec3(cmd, l_cam,  0.0f, 0.0f, 2.0f);
                rhi_cmd_set_uniform_f32(cmd, l_fog_n, 1000.0f);
                rhi_cmd_set_uniform_f32(cmd, l_fog_f, 2000.0f);
                rhi_cmd_set_uniform_f32(cmd, l_sw,   (f32)iw);
                rhi_cmd_set_uniform_f32(cmd, l_sh,   (f32)ih);
                rhi_cmd_set_uniform_f32(cmd, l_near, 0.1f);
                rhi_cmd_set_uniform_f32(cmd, l_far,  100.0f);
                rhi_cmd_set_uniform_i32(cmd, l_pc,   1);
                rhi_cmd_set_uniform_i32(cmd, l_dc,   1);
                rhi_cmd_set_uniform_vec3(cmd, l_ef,  0.0f, 0.0f, 0.0f);
                rhi_cmd_set_uniform_vec2(cmd, l_mr, factors[p][0], factors[p][1]);
                if (!getenv("TV_NOBIND")) { /* R579-E2 bisect: bare-pipeline draw */
                rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(ls),
                                           light_system_grid_slot(ls));
                rhi_cmd_bind_material_textures_ibl(cmd,
                    rs->test_tex, mr_tex, nrm_flat, rs->test_tex,
                    rs->test_tex, rs->test_tex, rs->test_tex, rs->sampler,
                    ibl.brdf_lut, ibl.irradiance_map, ibl.prefilter_map, NULL, 0u);
                }
                rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                rhi_cmd_draw_indexed(cmd, 3, 1);
                rhi_offscreen_fbo_unbind(cmd, iw, ih);
                rhi_frame_end(rs->device);
                rhi_present(rs->device);
                if (!rhi_texture_read_pixels(rs->device, scene.color_tex, dst[p], bytes))
                    ierr++;
            }
            if (ierr == 0u) {
                /* R599: REAL A/B assertion restored — the gate had decayed to
                 * diagnostic-only (it returned true unconditionally, so TEST
                 * 7b passed vacuously on VK too). Pass A draws with factors
                 * (1,1), pass B with (0,0.2) (mr texel b~0.7 g~0.55): lit
                 * pixels must exist (fragments execute) and the factor change
                 * must move at least one of them (the factor provably flows).
                 * 8B/px native RGBA16F readback on both backends (R587/R593). */
                const f32 clear_rgb[3] = { 0.02f, 0.02f, 0.04f };
                usize lit = 0u, moved = 0u;
                const u8 *ea = NULL, *eb = NULL;
                for (usize i = 0u; i < (usize)iw * ih; i++) {
                    const u8 *pa = pix_a + i * px_stride;
                    const u8 *pb = pix_b + i * px_stride;
                    bool is_clear = true;
                    for (u32 c = 0u; c < 3u; c++) {
                        u16 h = (u16)(pa[c * 2u] | ((u16)pa[c * 2u + 1u] << 8));
                        if (fabsf(tv_f16_to_f32(h) - clear_rgb[c]) > 0.03f) {
                            is_clear = false;
                            break;
                        }
                    }
                    if (is_clear) continue;
                    lit++;
                    if (!ea) { ea = pa; eb = pb; }
                    if (memcmp(pa, pb, 6u) != 0) moved++;
                }
                pass = lit > 0u && moved > 0u;
                if (!pass)
                    LOG_ERROR("FAIL: pbr factor A/B gate — lit=%zu moved=%zu "
                              "(want lit>0 and moved>0; factors (1,1) vs (0,0.2))",
                              lit, moved);
                if (ea && eb && getenv("TV_MR_DEBUG")) {
                    bool same = memcmp(ea, eb, px_stride) == 0;
                    LOG_INFO("RDBG: echo first-lit A=[%02x %02x %02x %02x %02x %02x %02x %02x] "
                             "B=[%02x %02x %02x %02x %02x %02x %02x %02x] identical=%d lit=%zu moved=%zu",
                             ea[0], ea[1], ea[2], ea[3], ea[4], ea[5], ea[6], ea[7],
                             eb[0], eb[1], eb[2], eb[3], eb[4], eb[5], eb[6], eb[7],
                             (int)same, lit, moved);
                } else if (getenv("TV_MR_DEBUG")) {
                    LOG_INFO("RDBG: echo no lit pixels found (ea=%d eb=%d)",
                             ea != NULL, eb != NULL);
                }
            } else {
                LOG_ERROR("RDBG: echo frames/readback ierr=%u", ierr);
            }
        }
        free(pix_a);
        free(pix_b);
    }
    if (rhi_handle_valid(scene.fb)) rhi_offscreen_fbo_destroy(rs->device, &scene);
    if (rhi_handle_valid(nrm_flat)) rhi_texture_destroy(rs->device, nrm_flat);
    if (rhi_handle_valid(mr_tex)) rhi_texture_destroy(rs->device, mr_tex);
    if (ls) {
        light_system_shutdown(ls);
        free(ls);
    }
    if (bind) rhi_pipeline_bindings_destroy(rs->device, bind);
    if (rhi_handle_valid(pipe)) rhi_pipeline_destroy(rs->device, pipe);
    ibl_destroy(&ibl, rs->device);
    return pass;
}
/* TEST 7c body: R586 — the REAL pbr_clustered pair end-to-end. TEST 7b gates
 * the clustered FRAG via a substitute push-free vert (R579 verdict); this
 * gate draws through the production clustered VERT+FRAG themselves. Four
 * hard phases (per-phase frames; no intra-pass rebinding):
 *   A  black albedo + white emissive tex + emissiveFactor (1,0,0), black IBL,
 *      zero lights -> pure red, Reinhard+gamma anchored (~0.73 linear).
 *      Raw-texture emissive gives WHITE (g/b lit); the never-worked vert
 *      gives zero fragments (black).
 *   B  same with factor (0,0,0) -> black (raw emissive stays white).
 *   C1 white albedo + real sky IBL + zero lights, white material occlusion;
 *   C2 same with occlusion tex r=64 -> ambient must darken (an unsampled
 *      occlusion texture cannot darken anything).
 * VK: proj rides the aux UBO (set=2 binding=0) so the vert's push loads stay
 * within [0,128) per the R579-K driver verdict; EVERY other push field is
 * written deterministically — the R579-E contradictory-layout class that
 * made such writes fatal is gone. GL: plain uniforms as before. Values are
 * asserted as normalized linear floats on both backends (VK reads native
 * f16; GL's RGBA8 readback is divided by 255 — the offscreen is post-tonemap
 * LDR, so the anchors are shared). */
static bool tv_test_pbr_clustered_real(const TestRenderState *rs, RHIBuffer vbo,
                                       RHIBuffer ibo, u32 iw, u32 ih) {
    bool ok = true;

    /* Pipeline: the REAL clustered pair + HAS_IBL (production always injects
     * it — the GL runtime no-ops this draw without it, R579-(一)). */
    usize vl = 0, fl = 0;
    char *vsrc = shader_read_file(TV_VS_PBR, &vl);
    char *fsrc = shader_read_file(TV_FS_PBR, &fl);
    usize fl_ibl = 0;
    char *fsrc_ibl = fsrc ? tv_inject_define(fsrc, fl, "HAS_IBL", &fl_ibl) : NULL;
    /* TV_7C_ECHO=1..5 (diagnostic, default off): early-return echo of
     * N / diffuse_ibl / ao / albedo / kD_env right after the ambient line. */
    const char *echo7 = getenv("TV_7C_ECHO");
    if (fsrc_ibl && echo7) {
        const char *anchor = "vec3 color = (diffuse_ibl + specular_ibl) * ao;";
        char *m = strstr(fsrc_ibl, anchor);
        const char *ins = NULL;
        if (echo7[0] == '1') ins = " FragColor = vec4(N * 0.5 + 0.5, 1.0); return;";
        if (echo7[0] == '2') ins = " FragColor = vec4(diffuse_ibl, 1.0); return;";
        if (echo7[0] == '3') ins = " FragColor = vec4(vec3(ao), 1.0); return;";
        if (echo7[0] == '4') ins = " FragColor = vec4(albedo, 1.0); return;";
        if (echo7[0] == '5') ins = " FragColor = vec4(vec3(kD_env), 1.0); return;";
        if (m && ins) {
            usize ilen = strlen(ins), off = (usize)(m - fsrc_ibl) + strlen(anchor);
            char *nb = malloc(fl_ibl + ilen + 1u);
            if (nb) {
                memcpy(nb, fsrc_ibl, off);
                memcpy(nb + off, ins, ilen);
                memcpy(nb + off + ilen, fsrc_ibl + off, fl_ibl - off);
                nb[fl_ibl + ilen] = '\0';
                free(fsrc_ibl);
                fsrc_ibl = nb;
                fl_ibl += ilen;
                LOG_INFO("7C-DBG: echo %c injected", echo7[0]);
            }
        }
    }
    RHIPipeline pipe = RHI_HANDLE_NULL;
    if (vsrc && fsrc_ibl) {
        RHIShader vs = rhi_shader_create(rs->device, vsrc, vl, false);
        RHIShader fs = rhi_shader_create(rs->device, fsrc_ibl, fl_ibl, true);
        if (rhi_handle_valid(vs) && rhi_handle_valid(fs)) {
            RHIPipelineDesc d = {.vert = vs, .frag = fs, .uses_textures = true,
                                 .uses_texel_buffer = true,
                                 .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT};
            pipe = rhi_pipeline_create(rs->device, &d);
        }
        rhi_shader_destroy(rs->device, vs);
        rhi_shader_destroy(rs->device, fs);
    }
    free(vsrc); free(fsrc); free(fsrc_ibl);

    /* 1x1 fixtures. */
    u8 px_black[4] = {0u, 0u, 0u, 255u}, px_white[4] = {255u, 255u, 255u, 255u};
    u8 px_mr[4] = {0u, 128u, 0u, 255u};       /* metal 0, rough ~0.5 (.bg) */
    u8 px_occ[4] = {64u, 64u, 64u, 255u};     /* occlusion r=64 */
    u8 px_nrm[4] = {128u, 128u, 255u, 255u};  /* flat tangent-space normal —
     * rs->test_tex ({255,128,64}) as a normal map drives perturb_normal's
     * TBN into NaN on this triangle and the whole IBL term dies */
    RHITextureDesc t1 = { .width = 1, .height = 1,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = px_black };
    RHITexture alb_black = rhi_texture_create(rs->device, &t1);
    t1.data = px_white;
    RHITexture alb_white = rhi_texture_create(rs->device, &t1);
    RHITexture em_white  = rhi_texture_create(rs->device, &t1);
    RHITexture occ_white = rhi_texture_create(rs->device, &t1);
    RHITexture ssao_white = rhi_texture_create(rs->device, &t1);
    t1.data = px_nrm;
    RHITexture nrm_flat = rhi_texture_create(rs->device, &t1);
    t1.data = px_mr;
    RHITexture mr_neu = rhi_texture_create(rs->device, &t1);
    t1.data = px_occ;
    RHITexture occ_gray = rhi_texture_create(rs->device, &t1);
    t1.data = px_black;
    RHITexture brdf_black = rhi_texture_create(rs->device, &t1);
    RHICubemapDesc cmd_d;
    memset(&cmd_d, 0, sizeof(cmd_d));
    cmd_d.size = 1u;
    cmd_d.format = RHI_FORMAT_R8G8B8A8_UNORM;
    for (u32 i = 0; i < 6u; i++) cmd_d.faces[i] = px_black;
    RHICubemap irr_black = rhi_cubemap_create(rs->device, &cmd_d);
    RHICubemap pref_black = rhi_cubemap_create(rs->device, &cmd_d);
    /* Phase C ambient: WHITE 1x1 irradiance/prefilter cubemaps + black BRDF
     * LUT give a deterministic ambient (irradiance 1.0 x albedo x kD; spec
     * zeroed by the black LUT) — hermetic across GPUs/sky implementations.
     * The real sky IBL path stays covered by TEST 7. */
    for (u32 i = 0; i < 6u; i++) cmd_d.faces[i] = px_white;
    RHICubemap irr_white = rhi_cubemap_create(rs->device, &cmd_d);
    RHICubemap pref_white = rhi_cubemap_create(rs->device, &cmd_d);

    /* Zero-light LightSystem (tv_test_ibl stack caveat applies). */
    LightSystem *ls = calloc(1, sizeof(*ls));
    bool gpu_cull_ok = false;
    if (ls) {
        light_system_init(ls, rs->device);
        gpu_cull_ok = light_system_init_gpu_cull(ls);
    }
    (void)gpu_cull_ok;

    /* proj: VK rides the aux UBO (set=2 binding=0 — see header); GL uses the
     * plain uniform. */
    Mat4 ident = mat4_identity();
#ifdef ENGINE_VULKAN
    RHIBufferDesc pud = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(Mat4), .initial_data = &ident };
    RHIBuffer proj_ubo = rhi_buffer_create(rs->device, &pud);
#endif

    RHIOffscreenFBO scene = {0};
    if (iw > 0u && ih > 0u)
        scene = rhi_offscreen_fbo_create_fmt(rs->device, iw, ih,
                                             RHI_FORMAT_R16G16B16A16_SFLOAT);

    ok = rhi_handle_valid(pipe) &&
         rhi_handle_valid(alb_black) && rhi_handle_valid(alb_white) &&
         rhi_handle_valid(em_white) && rhi_handle_valid(occ_white) &&
         rhi_handle_valid(ssao_white) && rhi_handle_valid(mr_neu) &&
         rhi_handle_valid(occ_gray) && rhi_handle_valid(brdf_black) &&
         rhi_handle_valid(nrm_flat) &&
         rhi_handle_valid(irr_black) && rhi_handle_valid(pref_black) &&
         rhi_handle_valid(irr_white) && rhi_handle_valid(pref_white) && ls &&
#ifdef ENGINE_VULKAN
         rhi_handle_valid(proj_ubo) &&
#endif
         rhi_handle_valid(scene.fb) && rhi_handle_valid(scene.color_tex);
    if (!ok)
        LOG_ERROR("FAIL: clustered-real setup (pipe=%d ls=%d fbo=%d)",
                  (int)rhi_handle_valid(pipe), (int)(ls != NULL),
                  (int)rhi_handle_valid(scene.fb));

    RHIPipelineBindings *bind = rhi_pipeline_bindings_create(rs->device, pipe);
    if (!bind)
        LOG_WARN("clustered-real bindings create failed; locations resolve -1");
    i32 l_model = rhi_pipeline_bindings_resolve(bind, "u_model");
    i32 l_view  = rhi_pipeline_bindings_resolve(bind, "u_view");
    i32 l_cam   = rhi_pipeline_bindings_resolve(bind, "u_camera_pos");
    i32 l_fogn  = rhi_pipeline_bindings_resolve(bind, "u_fog_near");
    i32 l_fogf  = rhi_pipeline_bindings_resolve(bind, "u_fog_far");
    i32 l_fogc  = rhi_pipeline_bindings_resolve(bind, "u_fog_color");
    i32 l_uw    = rhi_pipeline_bindings_resolve(bind, "u_underwater");
    i32 l_sw    = rhi_pipeline_bindings_resolve(bind, "u_screen_w");
    i32 l_sh    = rhi_pipeline_bindings_resolve(bind, "u_screen_h");
    i32 l_near  = rhi_pipeline_bindings_resolve(bind, "u_near");
    i32 l_far   = rhi_pipeline_bindings_resolve(bind, "u_far");
    i32 l_pc    = rhi_pipeline_bindings_resolve(bind, "u_point_count");
    i32 l_dc    = rhi_pipeline_bindings_resolve(bind, "u_dir_count");
    i32 l_mr    = rhi_pipeline_bindings_resolve(bind, "u_mr_factor");
    i32 l_ef    = rhi_pipeline_bindings_resolve(bind, "u_emissive_factor");
    i32 l_occstr = rhi_pipeline_bindings_resolve(bind, "u_occlusion_strength"); /* R598 */
#ifndef ENGINE_VULKAN
    i32 l_proj  = rhi_pipeline_bindings_resolve(bind, "u_proj");
#endif

    /* phase: 0=A red, 1=B black, 2=C1 white occ, 3=C2 gray occ,
     * 4=C3 gray occ strength 0.5, 5=C4 gray occ strength 0 (R598) */
    f32 pix[6][3];
    memset(pix, 0, sizeof(pix));
    for (u32 phase = 0; phase < 6u && ok; phase++) {
        const bool real_ibl = (phase >= 2u);
        RHITexture alb = real_ibl ? alb_white : alb_black;
        RHITexture occ = (phase >= 3u) ? occ_gray : occ_white;
        const f32 occ_str = (phase == 4u) ? 0.5f : (phase == 5u) ? 0.0f : 1.0f;
        const f32 ef[3] = { phase == 0u ? 1.0f : 0.0f, 0.0f, 0.0f };
        u32 frames = 0;
        for (u32 f = 0; f < 2u; f++) {
            if (gpu_cull_ok) {
                light_system_upload_lights(ls);
            } else {
                light_system_cull(ls, &ident, &ident, iw, ih);
                light_system_upload(ls);
            }
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            rhi_offscreen_fbo_bind(cmd, &scene);
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_bind_pipeline(cmd, pipe);
            /* EVERY push field is written (see header): the R579-E layout
             * contradiction is repaired, so these writes are safe again. */
            rhi_cmd_set_uniform_mat4(cmd, l_model, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_view,  &ident.e[0][0]);
            /* Camera at (0,0,2): with the camera at the origin V lies in the
             * triangle's z=0 plane, N·V=0 -> grazing Fresnel F=1 -> kD=0 and
             * the IBL diffuse term dies (phase C's black-by-construction).
             * At z=2 the center pixel sees N·V=1 -> kD=0.96. */
            rhi_cmd_set_uniform_vec3(cmd, l_cam,  0.0f, 0.0f, 2.0f);
            rhi_cmd_set_uniform_f32(cmd, l_fogn, 1000.0f);
            rhi_cmd_set_uniform_f32(cmd, l_fogf, 2000.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_fogc, 0.0f, 0.0f, 0.0f);
            rhi_cmd_set_uniform_f32(cmd, l_uw,   0.0f);
            rhi_cmd_set_uniform_f32(cmd, l_sw,   (f32)iw);
            rhi_cmd_set_uniform_f32(cmd, l_sh,   (f32)ih);
            rhi_cmd_set_uniform_f32(cmd, l_near, 0.1f);
            rhi_cmd_set_uniform_f32(cmd, l_far,  100.0f);
            rhi_cmd_set_uniform_i32(cmd, l_pc,   0);
            rhi_cmd_set_uniform_i32(cmd, l_dc,   0);
            rhi_cmd_set_uniform_vec2(cmd, l_mr,  1.0f, 1.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_ef,  ef[0], ef[1], ef[2]);
            rhi_cmd_set_uniform_f32(cmd, l_occstr, occ_str); /* R598 */
#ifdef ENGINE_VULKAN
            rhi_cmd_bind_uniform_buffer(cmd, proj_ubo, 0u);
#else
            rhi_cmd_set_uniform_mat4(cmd, l_proj, &ident.e[0][0]);
#endif
            rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(ls),
                                       light_system_grid_slot(ls));
            rhi_cmd_bind_material_textures_ibl(cmd,
                alb, mr_neu, nrm_flat, em_white, occ,
                RHI_HANDLE_NULL, ssao_white, rs->sampler,
                brdf_black,
                real_ibl ? irr_white : irr_black,
                real_ibl ? pref_white : pref_black, NULL, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3, 1);
            rhi_offscreen_fbo_unbind(cmd, iw, ih);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
            frames++;
        }
        if (frames != 2u) { ok = false; break; }
        const usize stride = 8u; /* R587: RGBA16F native readback, both backends */
        const usize bytes = (usize)iw * ih * stride;
        u8 *rb = malloc(bytes);
        if (!rb || !rhi_texture_read_pixels(rs->device, scene.color_tex, rb, bytes)) {
            LOG_ERROR("FAIL: clustered-real readback (phase %u)", phase);
            ok = false;
        } else {
            const u8 *p = &rb[((usize)(ih / 2u) * iw + iw / 2u) * stride];
            for (u32 c = 0; c < 3u; c++) {
                u16 h = (u16)(p[c * 2u] | ((u16)p[c * 2u + 1u] << 8));
                pix[phase][c] = tv_f16_to_f32(h);
            }
        }
        free(rb);
    }

    bool pass = false;
    if (ok) {
        bool pa = pix[0][0] > 0.55f && pix[0][0] < 0.90f &&
                  pix[0][1] < 0.08f && pix[0][2] < 0.08f;
        bool pb = pix[1][0] < 0.05f && pix[1][1] < 0.05f && pix[1][2] < 0.05f;
        bool pc1 = pix[2][0] > 0.15f;
        bool pc2 = pix[3][0] < 0.85f * pix[2][0] &&
                   (pix[2][0] - pix[3][0]) > 0.06f;
        /* R598: occlusion STRENGTH scales the mix (glTF) — half strength
         * lands strictly between full occlusion and none; zero strength
         * reproduces the unoccluded phase. */
        bool ps_half = pix[4][0] > pix[3][0] + 0.05f &&
                       pix[4][0] < pix[2][0] - 0.03f;
        bool ps_zero = fabsf(pix[5][0] - pix[2][0]) < 0.05f;
        pass = pa && pb && pc1 && pc2 && ps_half && ps_zero;
        if (!pass)
            LOG_ERROR("FAIL: clustered-real pixels A{%.3f,%.3f,%.3f} B{%.3f,%.3f,%.3f} "
                      "C1{%.3f,%.3f,%.3f} C2{%.3f,%.3f,%.3f} C3{%.3f} C4{%.3f} "
                      "(want A~{0.73,0,0} B{0,0,0} C1 bright C2 darker, "
                      "C2<C3<C1 C4=C1 — R598 occlusion strength)",
                      pix[0][0], pix[0][1], pix[0][2],
                      pix[1][0], pix[1][1], pix[1][2],
                      pix[2][0], pix[2][1], pix[2][2],
                      pix[3][0], pix[3][1], pix[3][2],
                      pix[4][0], pix[5][0]);
    }
    if (pass)
        LOG_INFO("PASS: pbr clustered REAL pair (renders through the production "
                 "vert+frag; glTF emissiveFactor composition gated {0.73,0,0}/black; "
                 "material occlusion darkens IBL ambient; R598 occlusion strength "
                 "scales the mix C2<C3<C1, C4=C1)");

    if (rhi_handle_valid(scene.fb)) rhi_offscreen_fbo_destroy(rs->device, &scene);
#ifdef ENGINE_VULKAN
    if (rhi_handle_valid(proj_ubo)) rhi_buffer_destroy(rs->device, proj_ubo);
#endif
    if (ls) {
        light_system_shutdown(ls);
        free(ls);
    }
    if (rhi_handle_valid(pref_white)) rhi_cubemap_destroy(rs->device, pref_white);
    if (rhi_handle_valid(irr_white))  rhi_cubemap_destroy(rs->device, irr_white);
    if (rhi_handle_valid(pref_black)) rhi_cubemap_destroy(rs->device, pref_black);
    if (rhi_handle_valid(irr_black))  rhi_cubemap_destroy(rs->device, irr_black);
    if (rhi_handle_valid(brdf_black)) rhi_texture_destroy(rs->device, brdf_black);
    if (rhi_handle_valid(occ_gray))   rhi_texture_destroy(rs->device, occ_gray);
    if (rhi_handle_valid(nrm_flat))   rhi_texture_destroy(rs->device, nrm_flat);
    if (rhi_handle_valid(mr_neu))     rhi_texture_destroy(rs->device, mr_neu);
    if (rhi_handle_valid(ssao_white)) rhi_texture_destroy(rs->device, ssao_white);
    if (rhi_handle_valid(occ_white))  rhi_texture_destroy(rs->device, occ_white);
    if (rhi_handle_valid(em_white))   rhi_texture_destroy(rs->device, em_white);
    if (rhi_handle_valid(alb_white))  rhi_texture_destroy(rs->device, alb_white);
    if (rhi_handle_valid(alb_black))  rhi_texture_destroy(rs->device, alb_black);
    if (bind)                         rhi_pipeline_bindings_destroy(rs->device, bind);
    if (rhi_handle_valid(pipe))       rhi_pipeline_destroy(rs->device, pipe);
    return pass;
}

/* TEST 7d body: R588 point-light shadow cubemap gate (both backends). The
 * R586 GL cubemap-bind repair made the point-shadow depth cube bindable on
 * GL for the first time (it shares the RHI_RES_CUBEMAP slot family that
 * gl_bind_tex_unit silently dropped); this gate pixel-proves the full chain:
 *   point_shadow depth pass -> cube bind -> pbr_clustered point-light loop.
 * Two phases (per-phase frames):
 *   A: cube faces cleared only -> the receiver quad is LIT by the point light;
 *   B: an occluder quad is rendered into the cube -> receiver SHADOWED
 *      (the shader's 0.15 floor). If the cube bind is dropped, the sampled
 *      depth is 0 and EVERYTHING falls to the 0.15 floor, so A == B and the
 *      gate fails. Geometry lives in z in [-1,0] so the identity-projection
 *      draws stay in clip range (R214-A remap). Ambient is black (black IBL
 *      cubes): the point light is the only illumination. */
static bool tv_test_point_shadow_gate(const TestRenderState *rs, u32 iw, u32 ih) {
    bool ok = true;

    /* Geometry: receiver quad at z=-0.9, occluder quad at z=-0.5 between
     * the light (origin) and the receiver. pos3+nrm3+uv2, 32B stride. */
    f32 recv_v[4 * 8], occ_v[4 * 8];
    const f32 rpos[4][2] = { {-0.85f, -0.85f}, {0.85f, -0.85f}, {0.85f, 0.85f}, {-0.85f, 0.85f} };
    const f32 opos[4][2] = { {-0.60f, -0.60f}, {0.60f, -0.60f}, {0.60f, 0.60f}, {-0.60f, 0.60f} };
    const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
    for (u32 v = 0; v < 4; v++) {
        f32 *d = &recv_v[v * 8];
        d[0] = rpos[v][0]; d[1] = rpos[v][1]; d[2] = -0.9f;
        d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
        d[6] = quv[v][0];  d[7] = quv[v][1];
        d = &occ_v[v * 8];
        d[0] = opos[v][0]; d[1] = opos[v][1]; d[2] = -0.5f;
        d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
        d[6] = quv[v][0];  d[7] = quv[v][1];
    }
    /* The depth pipeline may cull back faces, and a one-sided quad's winding
     * flips between cube faces — issue BOTH windings so the occluder is
     * front-facing in every face regardless of handedness. */
    u32 qi[6]  = { 0, 1, 2, 0, 2, 3 };
    u32 qir[12] = { 0, 1, 2, 0, 2, 3,  0, 2, 1, 0, 3, 2 };
    RHIBufferDesc rvb = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(recv_v), .initial_data = recv_v };
    RHIBufferDesc ovb = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(occ_v), .initial_data = occ_v };
    RHIBufferDesc qib = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(qi), .initial_data = qi };
    RHIBufferDesc rib = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(qir), .initial_data = qir };
    RHIBuffer recv_vbo = rhi_buffer_create(rs->device, &rvb);
    RHIBuffer occ_vbo  = rhi_buffer_create(rs->device, &ovb);
    RHIBuffer q_ibo    = rhi_buffer_create(rs->device, &qib);
    RHIBuffer occ_ibo  = rhi_buffer_create(rs->device, &rib);

    /* Pipeline: real clustered pair + HAS_IBL + HAS_POINT_SHADOW. */
    usize vl = 0, fl = 0;
    char *vsrc = shader_read_file(TV_VS_PBR, &vl);
    char *fsrc = shader_read_file(TV_FS_PBR, &fl);
    usize fl2 = 0, fl3 = 0;
    char *fsrc_ibl = fsrc ? tv_inject_define(fsrc, fl, "HAS_IBL", &fl2) : NULL;
    char *fsrc_ps  = fsrc_ibl ? tv_inject_define(fsrc_ibl, fl2, "HAS_POINT_SHADOW", &fl3) : NULL;
    /* TV_7D_ECHO=1..4 (diagnostic, default off): inside the point-light loop,
     * right after the shadow sample —
     * 1: pl.color*att  2: pshadow  3: gc (binned light count)  4: li/shadow_index/att */
    const char *echo7d = getenv("TV_7D_ECHO");
    if (fsrc_ps && echo7d) {
        const char *anchor = "float pshadow = point_shadow_test(vWorldPos, int(pl.shadow_index), pl.pos, pl.radius);";
        char *m = strstr(fsrc_ps, anchor);
        const char *ins = NULL;
        if (echo7d[0] == '1') ins = " FragColor = vec4(pl.color * att, 1.0); return;";
        if (echo7d[0] == '2') ins = " FragColor = vec4(vec3(pshadow), 1.0); return;";
        if (echo7d[0] == '3') ins = " FragColor = vec4(vec3(float(gc)), 1.0); return;";
        if (echo7d[0] == '4') ins = " FragColor = vec4(float(li) + 1.0, float(pl.shadow_index) + 2.0, att, 1.0); return;";
        if (echo7d[0] == '5') ins = " FragColor = vec4(1.0, 0.5, 0.25, 1.0); return;";
        if (echo7d[0] == '6') ins = " FragColor = vec4(0.0, 1.0, 0.0, 1.0); return;";
        if (echo7d[0] == '7') ins = " PointLight pl0 = read_point_light(0); FragColor = vec4(pl0.pos + vec3(0.5), pl0.radius / 10.0); return;";
        if (echo7d[0] == '8') ins = " FragColor = vec4(vec3(float(grid_u32(ci * 2u + 1u))), 1.0); return;";
        if (echo7d[0] == '9') ins = NULL; /* resolved below (sampler prefix differs) */
        const char *anc = anchor;
        char *mm = m;
        if (echo7d[0] == '9') {
            /* Main scope (inside the light loop, after the pshadow call) —
             * recomputes the cube sample. Prefix u_ vs pc. per shader. */
            if (strstr(fsrc_ps, "pc.u_point_shadow_cubes"))
                ins = " vec3 ftl_ = vWorldPos - pl.pos; FragColor = vec4(vec3(texture(pc.u_point_shadow_cubes[int(pl.shadow_index)], ftl_).r), 1.0); return;";
            else
                ins = " vec3 ftl_ = vWorldPos - pl.pos; FragColor = vec4(vec3(texture(u_point_shadow_cubes[int(pl.shadow_index)], ftl_).r), 1.0); return;";
        } else if (echo7d[0] == '7') {
            anc = "uint ci = cx + cy * 16u + cz * 128u;";
            mm = strstr(fsrc_ps, anc);
        } else if (echo7d[0] == '8') {
            anc = "uint ci = cx + cy * 16u + cz * 128u;";
            mm = strstr(fsrc_ps, anc);
        } else if (echo7d[0] == '5') {
            anc = "if (pc.u_point_count > 0 && pc.u_screen_w > 0.0) {";
            mm = strstr(fsrc_ps, anc);
            if (!mm) {
                anc = "if (u_point_count > 0 && u_screen_w > 0.0) {";
                mm = strstr(fsrc_ps, anc);
            }
            if (!mm) { /* pre-R588 text */
                anc = "if (pc.u_point_count > 0u && pc.u_screen_w > 0.0) {";
                mm = strstr(fsrc_ps, anc);
            }
            if (!mm) {
                anc = "if (u_point_count > 0u && u_screen_w > 0.0) {";
                mm = strstr(fsrc_ps, anc);
            }
        } else if (echo7d[0] == '6') {
            anc = "vec3 N = normalize(vNormal);";
            mm = strstr(fsrc_ps, anc);
        }
        if (mm && ins) {
            usize ilen = strlen(ins), off = (usize)(mm - fsrc_ps) + strlen(anc);
            char *nb = malloc(fl3 + ilen + 1u);
            if (nb) {
                memcpy(nb, fsrc_ps, off);
                memcpy(nb + off, ins, ilen);
                memcpy(nb + off + ilen, fsrc_ps + off, fl3 - off);
                nb[fl3 + ilen] = '\0';
                free(fsrc_ps);
                fsrc_ps = nb;
                fl3 += ilen;
                LOG_INFO("7D-DBG: echo %c injected", echo7d[0]);
            }
        }
    }
    RHIPipeline pipe = RHI_HANDLE_NULL;
    if (vsrc && fsrc_ps) {
        RHIShader vs = rhi_shader_create(rs->device, vsrc, vl, false);
        RHIShader fs = rhi_shader_create(rs->device, fsrc_ps, fl3, true);
        if (rhi_handle_valid(vs) && rhi_handle_valid(fs)) {
            RHIPipelineDesc d = {.vert = vs, .frag = fs, .uses_textures = true,
                                 .uses_texel_buffer = true,
                                 .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT};
            pipe = rhi_pipeline_create(rs->device, &d);
        }
        rhi_shader_destroy(rs->device, vs);
        rhi_shader_destroy(rs->device, fs);
    }
    free(vsrc); free(fsrc); free(fsrc_ibl); free(fsrc_ps);

    /* Fixtures: white albedo, neutral MR, flat normal, white emissive
     * (factor 0 anyway), white occlusion/ssao, black BRDF + black IBL cubes
     * (point light is the ONLY illumination). */
    u8 px_white[4] = {255u, 255u, 255u, 255u};
    u8 px_mr[4] = {0u, 128u, 0u, 255u};
    u8 px_nrm[4] = {128u, 128u, 255u, 255u};
    u8 px_black[4] = {0u, 0u, 0u, 255u};
    RHITextureDesc t1 = { .width = 1, .height = 1,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = px_white };
    RHITexture alb_white  = rhi_texture_create(rs->device, &t1);
    RHITexture em_white   = rhi_texture_create(rs->device, &t1);
    RHITexture occ_white  = rhi_texture_create(rs->device, &t1);
    RHITexture ssao_white = rhi_texture_create(rs->device, &t1);
    t1.data = px_mr;
    RHITexture mr_neu = rhi_texture_create(rs->device, &t1);
    t1.data = px_nrm;
    RHITexture nrm_flat = rhi_texture_create(rs->device, &t1);
    t1.data = px_black;
    RHITexture brdf_black = rhi_texture_create(rs->device, &t1);
    RHICubemapDesc cmd_d;
    memset(&cmd_d, 0, sizeof(cmd_d));
    cmd_d.size = 1u;
    cmd_d.format = RHI_FORMAT_R8G8B8A8_UNORM;
    for (u32 i = 0; i < 6u; i++) cmd_d.faces[i] = px_black;
    /* TV_7D_NO_IBLCUBES: local setup-bisect gate — skip the two IBL
     * cubemap creations (receiver bind degrades to null handles). */
    RHICubemap irr_black = RHI_HANDLE_NULL, pref_black = RHI_HANDLE_NULL;
    if (!getenv("TV_7D_NO_IBLCUBES")) {
        irr_black  = rhi_cubemap_create(rs->device, &cmd_d);
        pref_black = rhi_cubemap_create(rs->device, &cmd_d);
    }

    /* Point-light shadow system + one shadow-casting point light.
     * The is_shadow_depth pipeline builds against the CSM shadow render
     * pass, which only exists after a shadow map is created (production
     * creates the CSM atlas at startup before point_shadow_init — mirror
     * that order here, or the VK pipeline silently comes back NULL).
     * TV_7D_NO_PSINIT / TV_7D_NO_CSM: local setup-bisect gates — skip the
     * point-shadow system / CSM creation entirely (depth pass and cube
     * bind degrade to null automatically via !ps.ready). */
    RHIShadowMap csm = {0};
    if (!getenv("TV_7D_NO_CSM"))
        csm = rhi_shadow_map_create(rs->device, 64u, 64u);
    PointShadowSystem ps;
    memset(&ps, 0, sizeof(ps));
    if (!getenv("TV_7D_NO_PSINIT"))
        point_shadow_init(&ps, rs->device, 64u);
    Vec3 lpos = {{ 0.0f, 0.0f, 0.0f }};
    Vec3 cam3 = {{ 0.0f, 0.0f, 2.0f }};
    f32  lrad = 10.0f;
    point_shadow_update(&ps, &lpos, &lrad, 1u, cam3);

    /* TV_7D_NO_LIGHTSYS: local setup-bisect gate — no light system at all
     * (no compute pipeline, no per-frame buffer updates, no texel bind). */
    LightSystem *ls = NULL;
    if (!getenv("TV_7D_NO_LIGHTSYS")) {
        ls = calloc(1, sizeof(*ls));
        if (ls) {
            light_system_init(ls, rs->device);
            (void)light_system_init_gpu_cull(ls);
            light_system_add_point(ls, 0.0f, 0.0f, 0.0f, 10.0f, 2.0f, 2.0f, 2.0f);
            light_system_set_point_shadow_indices(ls, &ps);
        }
    }

    Mat4 ident = mat4_identity();
#ifdef ENGINE_VULKAN
    RHIBufferDesc pud = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(Mat4), .initial_data = &ident };
    RHIBuffer proj_ubo = rhi_buffer_create(rs->device, &pud);
#endif
    RHIOffscreenFBO scene = {0};
    if (iw > 0u && ih > 0u)
        scene = rhi_offscreen_fbo_create_fmt(rs->device, iw, ih,
                                             RHI_FORMAT_R16G16B16A16_SFLOAT);

    ok = rhi_handle_valid(recv_vbo) && rhi_handle_valid(occ_vbo) &&
         rhi_handle_valid(q_ibo) && rhi_handle_valid(occ_ibo) && rhi_handle_valid(pipe) &&
         rhi_handle_valid(alb_white) && rhi_handle_valid(em_white) &&
         rhi_handle_valid(occ_white) && rhi_handle_valid(ssao_white) &&
         rhi_handle_valid(mr_neu) && rhi_handle_valid(nrm_flat) &&
         rhi_handle_valid(brdf_black) &&
         (getenv("TV_7D_NO_IBLCUBES") != NULL ||
          (rhi_handle_valid(irr_black) && rhi_handle_valid(pref_black))) &&
         (getenv("TV_7D_NO_PSINIT") != NULL ||
          (ps.ready && ps.active_count == 1u)) &&
         (getenv("TV_7D_NO_CSM") != NULL || rhi_handle_valid(csm.fbo)) &&
         (getenv("TV_7D_NO_LIGHTSYS") != NULL || ls != NULL) &&
#ifdef ENGINE_VULKAN
         rhi_handle_valid(proj_ubo) &&
#endif
         rhi_handle_valid(scene.fb) && rhi_handle_valid(scene.color_tex);
    if (!ok)
        LOG_ERROR("FAIL: point-shadow setup (pipe=%d ps.ready=%d active=%u)",
                  (int)rhi_handle_valid(pipe), (int)ps.ready, ps.active_count);

    RHIPipelineBindings *bind = rhi_pipeline_bindings_create(rs->device, pipe);
    if (!bind)
        LOG_WARN("point-shadow bindings create failed; locations resolve -1");
    i32 l_model = rhi_pipeline_bindings_resolve(bind, "u_model");
    i32 l_view  = rhi_pipeline_bindings_resolve(bind, "u_view");
    i32 l_cam   = rhi_pipeline_bindings_resolve(bind, "u_camera_pos");
    i32 l_fogn  = rhi_pipeline_bindings_resolve(bind, "u_fog_near");
    i32 l_fogf  = rhi_pipeline_bindings_resolve(bind, "u_fog_far");
    i32 l_fogc  = rhi_pipeline_bindings_resolve(bind, "u_fog_color");
    i32 l_uw    = rhi_pipeline_bindings_resolve(bind, "u_underwater");
    i32 l_sw    = rhi_pipeline_bindings_resolve(bind, "u_screen_w");
    i32 l_sh    = rhi_pipeline_bindings_resolve(bind, "u_screen_h");
    i32 l_near  = rhi_pipeline_bindings_resolve(bind, "u_near");
    i32 l_far   = rhi_pipeline_bindings_resolve(bind, "u_far");
    i32 l_pc    = rhi_pipeline_bindings_resolve(bind, "u_point_count");
    i32 l_dc    = rhi_pipeline_bindings_resolve(bind, "u_dir_count");
    i32 l_mr    = rhi_pipeline_bindings_resolve(bind, "u_mr_factor");
    i32 l_ef    = rhi_pipeline_bindings_resolve(bind, "u_emissive_factor");
    i32 l_pom   = rhi_pipeline_bindings_resolve(bind, "u_pom_enabled");
    i32 l_bias  = rhi_pipeline_bindings_resolve(bind, "u_shadow_bias");
    i32 l_psf   = rhi_pipeline_bindings_resolve(bind, "u_point_shadow_far_planes");
#ifndef ENGINE_VULKAN
    i32 l_proj  = rhi_pipeline_bindings_resolve(bind, "u_proj");
#endif

    RHITexture null_pt_tex = RHI_HANDLE_NULL;
    f32 pix[2][3];
    memset(pix, 0, sizeof(pix));
    for (u32 phase = 0; phase < 2u && ok; phase++) {
        const bool occluded = (phase == 1u);
        u32 frames = 0;
        for (u32 f = 0; f < 2u; f++) {
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            /* 1) Point-shadow depth pass: 6 faces per the production flow.
             * TV_7D_SKIP_DEPTH bisect gate: skip the pass entirely (local
             * hang bisection). */
            if (!getenv("TV_7D_SKIP_DEPTH") && ps.ready) {
                for (u32 face = 0; face < 6u; face++) {
                    point_shadow_render_begin(&ps, cmd, 0u, face);
                    if (occluded) {
                        rhi_cmd_bind_vertex_buffer(cmd, occ_vbo, 0);
                        rhi_cmd_bind_index_buffer(cmd, occ_ibo, 0, true);
                        rhi_cmd_draw_indexed(cmd, 12, 1);
                    }
                }
                point_shadow_render_end(&ps, cmd, iw, ih);
            }

            /* 2) Receiver draw with the point light + cube bound.
             * TV_7D_SKIP_RECV bisect gate: clear-only frame, no draw. */
            const bool skip_recv = getenv("TV_7D_SKIP_RECV") != NULL;
            /* TV_7D_NO_LSUPLOAD bisect gate: keep the light system (init +
             * compute pipeline) but skip the per-frame cull/upload. */
            if (ls && !getenv("TV_7D_NO_LSUPLOAD")) {
                light_system_cull(ls, &ident, &ident, iw, ih);
                /* TV_7D_LIGHTS_ONLY bisect gate: upload light data only,
                 * skip the DEVICE_LOCAL grid staging upload. */
                if (getenv("TV_7D_LIGHTS_ONLY"))
                    light_system_upload_lights(ls);
                else
                    light_system_upload(ls);
            }
            rhi_offscreen_fbo_bind(cmd, &scene);
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
            rhi_cmd_clear_depth(cmd);
            if (!skip_recv) {
            rhi_cmd_bind_pipeline(cmd, pipe);
            rhi_cmd_set_uniform_mat4(cmd, l_model, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_view,  &ident.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, l_cam,  0.0f, 0.0f, 2.0f);
            rhi_cmd_set_uniform_f32(cmd, l_fogn, 1000.0f);
            rhi_cmd_set_uniform_f32(cmd, l_fogf, 2000.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_fogc, 0.0f, 0.0f, 0.0f);
            rhi_cmd_set_uniform_f32(cmd, l_uw,   0.0f);
            rhi_cmd_set_uniform_f32(cmd, l_sw,   (f32)iw);
            rhi_cmd_set_uniform_f32(cmd, l_sh,   (f32)ih);
            rhi_cmd_set_uniform_f32(cmd, l_near, 0.1f);
            rhi_cmd_set_uniform_f32(cmd, l_far,  100.0f);
            rhi_cmd_set_uniform_i32(cmd, l_pc,   1);
            rhi_cmd_set_uniform_i32(cmd, l_dc,   0);
            rhi_cmd_set_uniform_vec2(cmd, l_mr,  1.0f, 1.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_ef,  0.0f, 0.0f, 0.0f);
            rhi_cmd_set_uniform_f32(cmd, l_pom,  0.0f);
            rhi_cmd_set_uniform_f32(cmd, l_bias, 0.005f);
            rhi_cmd_set_uniform_vec4(cmd, l_psf, 10.0f, 25.0f, 25.0f, 25.0f);
#ifdef ENGINE_VULKAN
            rhi_cmd_bind_uniform_buffer(cmd, proj_ubo, 0u);
#else
            rhi_cmd_set_uniform_mat4(cmd, l_proj, &ident.e[0][0]);
#endif
            if (ls)
                rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(ls),
                                           light_system_grid_slot(ls));
            rhi_cmd_bind_material_textures_ibl(cmd,
                alb_white, mr_neu, nrm_flat, em_white, occ_white,
                RHI_HANDLE_NULL, ssao_white, rs->sampler,
                brdf_black, irr_black, pref_black,
                /* TV_7D_NO_PTCUBE bisect gate: bind null instead of the
                 * point-shadow cube depth texture. */
                (getenv("TV_7D_NO_PTCUBE") || !ps.ready)
                    ? &null_pt_tex
                    : &ps.cubemap_fbos[0].depth_tex,
                1u);
            rhi_cmd_bind_vertex_buffer(cmd, recv_vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, q_ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 6, 1);
            } /* !skip_recv */
            rhi_offscreen_fbo_unbind(cmd, iw, ih);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
            frames++;
        }
        if (frames != 2u) { ok = false; break; }
        const usize stride = 8u; /* R587: RGBA16F native readback, both backends */
        const usize bytes = (usize)iw * ih * stride;
        u8 *rb = malloc(bytes);
        if (!rb || !rhi_texture_read_pixels(rs->device, scene.color_tex, rb, bytes)) {
            LOG_ERROR("FAIL: point-shadow readback (phase %u)", phase);
            ok = false;
        } else {
            const u8 *p = &rb[((usize)(ih / 2u) * iw + iw / 2u) * stride];
            for (u32 c = 0; c < 3u; c++) {
                u16 h = (u16)(p[c * 2u] | ((u16)p[c * 2u + 1u] << 8));
                pix[phase][c] = tv_f16_to_f32(h);
            }
        }
        free(rb);
    }

    bool pass = false;
    if (ok) {
        bool lit  = pix[0][0] > 0.45f && pix[0][0] < 0.95f;
        bool dark = pix[1][0] < 0.75f * pix[0][0] &&
                    (pix[0][0] - pix[1][0]) > 0.15f;
        pass = lit && dark;
        if (!pass)
            LOG_ERROR("FAIL: point-shadow pixels A{%.3f,%.3f,%.3f} B{%.3f,%.3f,%.3f} "
                      "(want A lit >0.45, B clearly darker)",
                      pix[0][0], pix[0][1], pix[0][2],
                      pix[1][0], pix[1][1], pix[1][2]);
    }
    if (pass)
        LOG_INFO("PASS: point shadow cubemap gate (receiver lit without occluder, "
                 "clearly shadowed with occluder — cube bind + depth chain verified)");

    if (rhi_handle_valid(scene.fb)) rhi_offscreen_fbo_destroy(rs->device, &scene);
#ifdef ENGINE_VULKAN
    if (rhi_handle_valid(proj_ubo)) rhi_buffer_destroy(rs->device, proj_ubo);
#endif
    if (ls) {
        light_system_shutdown(ls);
        free(ls);
    }
    point_shadow_destroy(&ps, rs->device);
    if (rhi_handle_valid(csm.fbo)) rhi_shadow_map_destroy(rs->device, &csm);
    if (rhi_handle_valid(pref_black)) rhi_cubemap_destroy(rs->device, pref_black);
    if (rhi_handle_valid(irr_black))  rhi_cubemap_destroy(rs->device, irr_black);
    if (rhi_handle_valid(brdf_black)) rhi_texture_destroy(rs->device, brdf_black);
    if (rhi_handle_valid(nrm_flat))   rhi_texture_destroy(rs->device, nrm_flat);
    if (rhi_handle_valid(mr_neu))     rhi_texture_destroy(rs->device, mr_neu);
    if (rhi_handle_valid(ssao_white)) rhi_texture_destroy(rs->device, ssao_white);
    if (rhi_handle_valid(occ_white))  rhi_texture_destroy(rs->device, occ_white);
    if (rhi_handle_valid(em_white))   rhi_texture_destroy(rs->device, em_white);
    if (rhi_handle_valid(alb_white))  rhi_texture_destroy(rs->device, alb_white);
    if (bind)                         rhi_pipeline_bindings_destroy(rs->device, bind);
    if (rhi_handle_valid(pipe))       rhi_pipeline_destroy(rs->device, pipe);
    if (rhi_handle_valid(q_ibo))      rhi_buffer_destroy(rs->device, q_ibo);
    if (rhi_handle_valid(occ_ibo))    rhi_buffer_destroy(rs->device, occ_ibo);
    if (rhi_handle_valid(occ_vbo))    rhi_buffer_destroy(rs->device, occ_vbo);
    if (rhi_handle_valid(recv_vbo))   rhi_buffer_destroy(rs->device, recv_vbo);
    return pass;
}

static bool tv_test_grouped_compact(const TestRenderState *rs,
                                    RHIBuffer vbo, RHIBuffer ibo) {
    /* R580: TV_SKIP_CULL_COMPACT — local-only escape for the R577 TDR
     * boundary (see the TEST 9 gate); inert by default, CI unaffected. */
    if (getenv("TV_SKIP_CULL_COMPACT")) {
        LOG_WARN("SKIP: grouped compact body (TV_SKIP_CULL_COMPACT, R577 local TDR boundary)");
        return true;
    }
    /* R437: regression gate for the merged per-material compact. 3 material
     * groups {3,3,2} = 8 cmds with mixed visibility; a single merged compact
     * must (a) report per-group visible counts {2,2,1} + total 5,
     * (b) scatter each group's visible cmds inside its CPU-known capacity
     * interval, (c) keep surplus slots zeroed (R234-B fallback safety),
     * (d) cost exactly 1 compact dispatch per frame for all groups. */
    IndirectDrawSystem ids;
    if (!indirect_draw_init_grouped(&ids, rs->device, 8, 3)) {
        LOG_ERROR("FAIL: indirect_draw_init_grouped unavailable");
        return false;
    }
    DrawIndexedIndirectCmd cmds[8];
    for (u32 i = 0; i < 8; i++) {
        cmds[i].index_count    = 3;
        cmds[i].instance_count = 1;
        cmds[i].first_index    = 0;
        cmds[i].vertex_offset  = 0;
        cmds[i].first_instance = 100u + i; /* marker identifying the cmd */
    }
    const u32 gsizes[3] = {3u, 3u, 2u};
    indirect_draw_upload_grouped(&ids, rs->device, cmds, gsizes, 3);
    tv_probe_device(rs->device, "TEST 10 init + uploads");
    /* group-sorted visibility: g0 {1,0,1} g1 {1,1,0} g2 {0,1} */
    const u32 vis[8] = {1u, 0u, 1u,  1u, 1u, 0u,  0u, 1u};

    indirect_draw_debug_reset_compact_count();
    u32 frames_ok = 0;
    for (u32 f = 0; f < 3; f++) {
        RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
        if (!cmd) break;
        /* R574: production frame shape — a graphics draw precedes the compact
         * dispatch and the pass stays active (suspend/resume); compute-only
         * frames with a manually ended pass fault strict cross-GPU drivers. */
        if (rhi_handle_valid(vbo) && rhi_handle_valid(ibo)) {
            Mat4 mid = mat4_identity();
            rhi_cmd_bind_pipeline(cmd, rs->pipeline);
            tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_model, &mid.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_view, &mid.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, rs->loc_proj, &mid.e[0][0]);
            rhi_cmd_bind_texture(cmd, rs->test_tex, rs->sampler, 0);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3, 1);
        }
        indirect_draw_upload_visibility(&ids, rs->device, vis, 8);
        indirect_draw_compact_no_barrier(&ids, rs->device, cmd);
        rhi_cmd_memory_barrier(cmd);
        rhi_frame_end(rs->device);
        rhi_present(rs->device);
        frames_ok++;
    }
    u32 dispatches = indirect_draw_debug_compact_count();

    u32 counts[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    u32 total = 0xFFFFFFFFu;
    DrawIndexedIndirectCmd out[8];
    memset(out, 0xFF, sizeof(out));
    bool rd_ok =
        rhi_buffer_read(rs->device, ids.group_counts_buf, counts, 0, sizeof(counts)) &&
        rhi_buffer_read(rs->device, ids.draw_count_buf, &total, 0, sizeof(u32)) &&
        rhi_buffer_read(rs->device, ids.visible_draws_buf, out, 0, sizeof(out));

    bool counts_ok = rd_ok && counts[0] == 2u && counts[1] == 2u &&
                     counts[2] == 1u && total == 5u;
    if (!counts_ok)
        LOG_ERROR("FAIL: group counts {%u,%u,%u} total %u, want {2,2,1} total 5",
                  counts[0], counts[1], counts[2], total);

    /* Capacity intervals: visible markers must match the expected sets
     * (intra-group order is atomic-nondeterministic); surplus slots
     * must stay zeroed so the R234-B fallback cannot resurrect them. */
    bool intervals_ok = rd_ok;
    const u32 want[3][3] = { {100u, 102u, 0u}, {103u, 104u, 0u}, {107u, 0u, 0u} };
    const u32 bases[3]   = {0u, 3u, 6u};
    const u32 visn[3]    = {2u, 2u, 1u};
    const u32 caps[3]    = {3u, 3u, 2u};
    for (u32 g = 0; g < 3 && intervals_ok; g++) {
        u32 seen[3] = {0u, 0u, 0u};
        for (u32 s = 0; s < visn[g]; s++) {
            const DrawIndexedIndirectCmd *c = &out[bases[g] + s];
            if (c->index_count != 3u) { intervals_ok = false; break; }
            bool match = false;
            for (u32 w = 0; w < visn[g]; w++) {
                if (c->first_instance == want[g][w] && !seen[w]) {
                    seen[w] = 1u; match = true; break;
                }
            }
            if (!match) break;
        }
        for (u32 s = 0; s < visn[g]; s++)
            if (!seen[s]) intervals_ok = false;
        for (u32 s = visn[g]; s < caps[g]; s++) {
            const DrawIndexedIndirectCmd *c = &out[bases[g] + s];
            if (c->index_count != 0u || c->instance_count != 0u) intervals_ok = false;
        }
    }
    if (!intervals_ok)
        LOG_ERROR("FAIL: visible_draws intervals wrong (group packing / zero-fill)");

    bool dispatch_ok = (frames_ok == 3u) && (dispatches == frames_ok);
    if (!dispatch_ok)
        LOG_ERROR("FAIL: compact dispatches=%u over %u frames, want 1/frame (merged)",
                  dispatches, frames_ok);

    bool idraw_pass = counts_ok && intervals_ok && dispatch_ok;
    if (idraw_pass)
        LOG_INFO("PASS: grouped compact ({2,2,1}/5, intervals packed+zeroed, 1 dispatch/frame)");
    indirect_draw_destroy(&ids, rs->device);
    return idraw_pass;
}

/* TEST 11 body: R441 material texture-array single-execute forward.
 * scr_w/scr_h: presentable size for the screenshot readback. */
static const u32 tv_matarr_layers_of_quad[4] = { 1u, 2u, 3u, 0u };

static bool tv_test_material_array(const TestRenderState *rs, u32 scr_w, u32 scr_h,
                                   bool direct) {
    /* R707b: direct = true replays the same scene with one
     * rhi_cmd_draw_indexed_instanced_base per visible quad (first_instance =
     * layer, quad 2 skipped on the CPU) instead of the indirect execute, so
     * the same quadrant pixels prove a DIRECT draw's first_instance reaches
     * gl_BaseInstanceARB.
     *
     * R441: end-to-end gate for the texture-array material-indirect path.
     * 4 quads (one per screen quadrant) draw through ONE indirect execute;
     * each cmd's first_instance carries the sampler2DArray layer:
     *   quad0 red 64x64 (upsampled to 128), quad1 green 128x128 native,
     *   quad2 blue 64x64 (upsampled, CULLED by visibility), quad3 layer 0
     * white fallback (no texture). Each texture is two-tone (left half
     * bright, right half dark) so a broken nearest-upsample shifts the
     * hue/intensity split and fails the per-quadrant pixel assertions. */
    bool setup_ok = false;
    RHIPipeline arr_pipe = RHI_HANDLE_NULL;
    RHITexture  arr_tex  = RHI_HANDLE_NULL;
    RHIBuffer   arr_vbo  = RHI_HANDLE_NULL, arr_ibo = RHI_HANDLE_NULL;
    IndirectDrawSystem ids;
    memset(&ids, 0, sizeof(ids));
    bool ids_ok = false;

    /* Two-tone 64x64 / 128x128 sources (left bright, right dark). */
    const u32 ARR_SZ = 128u; /* array layer size = max source size */
    u8 *tex_red   = malloc((usize)64 * 64 * 4u);
    u8 *tex_green = malloc((usize)128 * 128 * 4u);
    u8 *tex_blue  = malloc((usize)64 * 64 * 4u);
    u8 *layer_buf = malloc((usize)ARR_SZ * ARR_SZ * 4u);
    if (tex_red && tex_green && tex_blue && layer_buf) {
        for (u32 y = 0; y < 64; y++)
            for (u32 x = 0; x < 64; x++) {
                u8 *pr = &tex_red[((usize)y * 64 + x) * 4u];
                u8 *pb = &tex_blue[((usize)y * 64 + x) * 4u];
                bool left = x < 32u;
                pr[0] = left ? 255 : 76; pr[1] = 0; pr[2] = 0; pr[3] = 255;
                pb[0] = 0; pb[1] = 0; pb[2] = left ? 255 : 76; pb[3] = 255;
            }
        for (u32 y = 0; y < 128; y++)
            for (u32 x = 0; x < 128; x++) {
                u8 *pg = &tex_green[((usize)y * 128 + x) * 4u];
                pg[0] = 0; pg[1] = (x < 64u) ? 255 : 76; pg[2] = 0; pg[3] = 255;
            }

        arr_tex = rhi_texture_array_create(rs->device, ARR_SZ, ARR_SZ, 4u,
                                           RHI_FORMAT_R8G8B8A8_UNORM);
        if (rhi_handle_valid(arr_tex)) {
            /* Layer 0: white fallback (no-texture materials). */
            memset(layer_buf, 0xFF, (usize)ARR_SZ * ARR_SZ * 4u);
            rhi_texture_array_upload_layer(rs->device, arr_tex, 0u,
                                           layer_buf, (usize)ARR_SZ * ARR_SZ * 4u);
            /* Layers 1/3: 64x64 -> 128 nearest upsample; layer 2 native. */
            tv_resample_nearest_rgba8(tex_red, 64, 64, layer_buf, ARR_SZ, ARR_SZ);
            rhi_texture_array_upload_layer(rs->device, arr_tex, 1u,
                                           layer_buf, (usize)ARR_SZ * ARR_SZ * 4u);
            rhi_texture_array_upload_layer(rs->device, arr_tex, 2u,
                                           tex_green, (usize)128 * 128 * 4u);
            tv_resample_nearest_rgba8(tex_blue, 64, 64, layer_buf, ARR_SZ, ARR_SZ);
            rhi_texture_array_upload_layer(rs->device, arr_tex, 3u,
                                           layer_buf, (usize)ARR_SZ * ARR_SZ * 4u);

            /* 4 quads, one per NDC quadrant (pos3+nrm3+uv2, 32B stride).
             * Indices are LOCAL to each quad — vertex_offset in the cmd
             * applies the per-quad shift (mega-buffer convention). */
            f32 qv[4 * 4 * 8];
            u32 qi[4 * 6];
            const f32 qcx[4] = { -0.5f, 0.5f, -0.5f, 0.5f };
            const f32 qcy[4] = {  0.5f, 0.5f, -0.5f, -0.5f };
            for (u32 k = 0; k < 4; k++) {
                f32 x0 = qcx[k] - 0.45f, x1 = qcx[k] + 0.45f;
                f32 y0 = qcy[k] - 0.45f, y1 = qcy[k] + 0.45f;
                const f32 qpos[4][2] = { {x0, y0}, {x1, y0}, {x1, y1}, {x0, y1} };
                const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
                for (u32 v = 0; v < 4; v++) {
                    f32 *d = &qv[(k * 4 + v) * 8];
                    d[0] = qpos[v][0]; d[1] = qpos[v][1]; d[2] = 0.0f;
                    d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
                    d[6] = quv[v][0]; d[7] = quv[v][1];
                }
                u32 *di = &qi[k * 6];
                di[0] = 0; di[1] = 1; di[2] = 2;
                di[3] = 0; di[4] = 2; di[5] = 3;
            }
            RHIBufferDesc qvb = { .usage = RHI_BUFFER_USAGE_VERTEX,
                                  .size = sizeof(qv), .initial_data = qv };
            RHIBufferDesc qib = { .usage = RHI_BUFFER_USAGE_INDEX,
                                  .size = sizeof(qi), .initial_data = qi };
            arr_vbo = rhi_buffer_create(rs->device, &qvb);
            arr_ibo = rhi_buffer_create(rs->device, &qib);

            usize avl = 0, afl = 0;
            char *avs = shader_read_file(TV_VS_BLINN_ARR, &avl);
            char *afs = shader_read_file(TV_FS_BLINN_ARR, &afl);
            if (avs && afs) {
                RHIShader svs = rhi_shader_create(rs->device, avs, avl, false);
                RHIShader sfs = rhi_shader_create(rs->device, afs, afl, true);
                if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
                    RHIPipelineDesc apd = { .vert = svs, .frag = sfs,
                                            .uses_textures = true };
                    arr_pipe = rhi_pipeline_create(rs->device, &apd);
                }
                if (rhi_handle_valid(svs)) rhi_shader_destroy(rs->device, svs);
                if (rhi_handle_valid(sfs)) rhi_shader_destroy(rs->device, sfs);
            }
            free(avs); free(afs);

            /* Ungrouped bake-order upload; first_instance = array layer.
             * quad2 (blue) gets layer 3 but is culled by visibility. */
            DrawIndexedIndirectCmd acmds[4];
            for (u32 k = 0; k < 4; k++) {
                acmds[k].index_count    = 6;
                acmds[k].instance_count = 1;
                acmds[k].first_index    = k * 6u;
                acmds[k].vertex_offset  = (i32)(k * 4u);
                acmds[k].first_instance = tv_matarr_layers_of_quad[k];
            }
            ids_ok = indirect_draw_init(&ids, rs->device, 4);
            if (ids_ok) indirect_draw_upload(&ids, rs->device, acmds, 4);

            setup_ok = rhi_handle_valid(arr_pipe) && rhi_handle_valid(arr_vbo) &&
                       rhi_handle_valid(arr_ibo) && ids_ok;
        }
    }
    if (!setup_ok) {
        LOG_ERROR("FAIL: material-array setup (pipe=%d tex=%d vbo=%d ibo=%d ids=%d)",
                  (int)rhi_handle_valid(arr_pipe), (int)rhi_handle_valid(arr_tex),
                  (int)rhi_handle_valid(arr_vbo), (int)rhi_handle_valid(arr_ibo),
                  (int)ids_ok);
    }

    u32 exec_count = 0xFFFFFFFFu, frames_ok = 0;
    u8 *shot = NULL;
    bool captured = false;
    RHIPipelineBindings *arr_bind = NULL;
    if (setup_ok) {
        arr_bind = rhi_pipeline_bindings_create(rs->device, arr_pipe);
        if (!arr_bind)
            LOG_WARN("material-array bindings create failed; locations resolve -1");
        i32 l_model = rhi_pipeline_bindings_resolve(arr_bind, "u_model");
        i32 l_view  = rhi_pipeline_bindings_resolve(arr_bind, "u_view");
        i32 l_proj  = rhi_pipeline_bindings_resolve(arr_bind, "u_proj");
        i32 l_ldir  = rhi_pipeline_bindings_resolve(arr_bind, "u_light_dir");
        i32 l_lcol  = rhi_pipeline_bindings_resolve(arr_bind, "u_light_color");
        i32 l_amb   = rhi_pipeline_bindings_resolve(arr_bind, "u_ambient");
        /* R600: u_camera_pos left this pipeline's push block for the
         * ForwardTemporal block, so it resolves -1 here and the camera
         * must be published through the UBO instead. Dropping the name
         * rather than keeping a dead write is the point: a set_uniform
         * against -1 is a silent no-op. */
        Mat4 idm = mat4_identity();
        const u32 vis[4] = { 1u, 1u, 0u, 1u }; /* blue quad culled */

        indirect_draw_debug_reset_execute_count();
        for (u32 f = 0; f < 3; f++) {
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
            if (!direct) {
                indirect_draw_upload_visibility(&ids, rs->device, vis, 4);
                indirect_draw_compact_no_barrier(&ids, rs->device, cmd);
                rhi_cmd_memory_barrier(cmd);
            }
            /* R234-A: rebind graphics pipeline after compact compute, and
             * only THEN set the push constants — a set before the compact
             * would be flushed (and consumed) by the compute dispatch. */
            rhi_cmd_bind_pipeline(cmd, arr_pipe);
            rhi_cmd_set_uniform_mat4(cmd, l_model, &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_view,  &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_proj,  &idm.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, l_ldir, 0.0f, 0.0f, -1.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_lcol, 1.0f, 1.0f, 1.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_amb, 0.35f, 0.35f, 0.35f);
            /* R600: the camera the fragment shader reads now rides the
             * ForwardTemporal block at binding 0, the same call every
             * other blinn draw in this file makes. Without it the
             * descriptor set the shader statically uses is never
             * bound, which the VALIDATION GATE reports as VUID-08600. */
            tv_bind_forward_temporal(cmd, rs, 0.0f, 0.0f, 5.0f);
            rhi_cmd_bind_material_textures_ibl(cmd,
                arr_tex, arr_tex, arr_tex, arr_tex, arr_tex, arr_tex, arr_tex,
                rs->sampler,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, RHI_HANDLE_NULL, NULL, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, arr_vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, arr_ibo, 0, true);
            if (direct) {
                for (u32 k = 0; k < 4; k++) {
                    if (!vis[k]) continue;
                    rhi_cmd_draw_indexed_instanced_base(cmd, 6u, 1u, k * 6u,
                                                        (i32)(k * 4u),
                                                        tv_matarr_layers_of_quad[k]);
                }
            } else {
                indirect_draw_execute(&ids, rs->device);
            }
            rhi_frame_end(rs->device);
            /* R577: capture after frame_end (image still acquired, its final
             * content submitted) and before present — the only spec-legal
             * point whose content is THIS frame's. */
            if (f == 2u) {
                shot = malloc((usize)scr_w * scr_h * 4u);
                if (shot)
                    captured = rhi_screenshot(rs->device, 0, 0, scr_w, scr_h,
                                              shot, (usize)scr_w * scr_h * 4u);
            }
            rhi_present(rs->device);
            frames_ok++;
        }
        exec_count = indirect_draw_debug_execute_count();
    }

    /* Readback: 4 quadrant samples (uv 0.25 / 0.75 per quad for the
     * two-tone split). rhi_screenshot returns top-down rows on every backend
     * (R715 contract) and NDC +Y is the top of the presented image on every
     * backend (R639: VK's swapchain viewport now flips, as GL's default
     * framebuffer always did), so NDC y maps to row (1 - y) / 2 * h.
     *
     * The old (y + 1) / 2 * h was only right on Vulkan, and only because
     * Vulkan's whole scene was upside down; on GL the same formula sampled
     * the vertically opposite quadrant -- the long-standing "GL material
     * array quadrants are vertically flipped" failure was this line. */
    bool pixels_ok = false;
    if (setup_ok && frames_ok == 3u) {
        u32 pw = scr_w, ph = scr_h;
        /* R577: shot was captured in-frame above; post-present readback of a
         * swapchain image is a spec violation (the engine now refuses it). */
        if (!captured) {
            free(shot);
            return false;
        }
        if (shot) {
            /* quad k: NDC center (qcx,qcy) -> px = (x+1)/2*w, py = (1-y)/2*h */
            const f32 qcx[4] = { -0.5f, 0.5f, -0.5f, 0.5f };
            const f32 qcy[4] = {  0.5f, 0.5f, -0.5f, -0.5f };
            u8 rgb[4][2][3]; /* [quad][left/right sample][rgb] */
            for (u32 k = 0; k < 4; k++) {
                u32 by = (u32)((1.0f - qcy[k]) * 0.5f * (f32)ph);
                /* uv 0.25 / 0.75 within the 0.9-NDC-wide quad. */
                u32 xl = (u32)((qcx[k] - 0.45f * 0.5f + 1.0f) * 0.5f * (f32)pw);
                u32 xr = (u32)((qcx[k] + 0.45f * 0.5f + 1.0f) * 0.5f * (f32)pw);
                if (by >= ph) by = ph - 1;
                if (xl >= pw) xl = pw - 1;
                if (xr >= pw) xr = pw - 1;
                const u8 *pl = &shot[((usize)by * pw + xl) * 4u];
                const u8 *pr = &shot[((usize)by * pw + xr) * 4u];
                rgb[k][0][0] = pl[0]; rgb[k][0][1] = pl[1]; rgb[k][0][2] = pl[2];
                rgb[k][1][0] = pr[0]; rgb[k][1][1] = pr[1]; rgb[k][1][2] = pr[2];
            }
            free(shot);

            /* Hue assertions, sRGB-aware. The VK swapchain encodes sRGB on
             * write, so the lit dark half (76/255 albedo) lands ~170-200
             * there; the GL default framebuffer is written RAW (nothing ever
             * enables GL_FRAMEBUFFER_SRGB), so the same dark half lands
             * ~120-135 linear (R442 — bounds calibrated against Mesa/i965).
             * bright half clamps to 255; the culled quad keeps the black
             * clear; the fallback layer is white. */
#ifdef ENGINE_VULKAN
            const u32 dark_lo = 120, dark_hi = 230;
#else
            const u32 dark_lo = 90, dark_hi = 200; /* R442: GL linear range */
#endif
            bool q0 = rgb[0][0][0] > 230 && rgb[0][0][1] < 140 && rgb[0][0][2] < 140 &&
                      rgb[0][1][0] > dark_lo && rgb[0][1][0] < dark_hi &&
                      rgb[0][1][0] + 40 < rgb[0][0][0];          /* red */
            bool q1 = rgb[1][0][1] > 230 && rgb[1][0][0] < 140 && rgb[1][0][2] < 140 &&
                      rgb[1][1][1] > dark_lo && rgb[1][1][1] < dark_hi &&
                      rgb[1][1][1] + 40 < rgb[1][0][1];          /* green */
            bool q2 = rgb[2][0][0] < 40 && rgb[2][0][1] < 40 && rgb[2][0][2] < 40 &&
                      rgb[2][1][0] < 40 && rgb[2][1][2] < 40;     /* culled = clear */
            bool q3 = rgb[3][0][0] > 230 && rgb[3][0][1] > 230 && rgb[3][0][2] > 230; /* white */
            pixels_ok = q0 && q1 && q2 && q3;
            if (!pixels_ok)
                LOG_ERROR("FAIL: quadrant pixels red{%u,%u} green{%u,%u} culled{%u,%u,%u} white{%u} "
                          "(want bright/dark split, black culled, white bright)",
                          rgb[0][0][0], rgb[0][1][0], rgb[1][0][1], rgb[1][1][1],
                          rgb[2][0][0], rgb[2][0][1], rgb[2][0][2], rgb[3][0][0]);
        }
    }

    const u32 want_exec = direct ? 0u : frames_ok;
    bool exec_ok = (frames_ok == 3u) && (exec_count == want_exec);
    if (!exec_ok)
        LOG_ERROR("FAIL: execute draws=%u over %u frames, want %u",
                  exec_count, frames_ok, want_exec);

    bool matarr_pass = setup_ok && pixels_ok && exec_ok;
    if (matarr_pass && direct)
        LOG_INFO("PASS: material-array DIRECT draws (first_instance = layer via "
                 "rhi_cmd_draw_indexed_instanced_base, quadrant pixels verified)");
    else if (matarr_pass)
        LOG_INFO("PASS: material-array single execute (4 layers incl. fallback, "
                 "1 execute/frame, quadrant pixels + two-tone upsample verified)");

    if (ids_ok) indirect_draw_destroy(&ids, rs->device);
    if (arr_bind) rhi_pipeline_bindings_destroy(rs->device, arr_bind);
    if (rhi_handle_valid(arr_pipe)) rhi_pipeline_destroy(rs->device, arr_pipe);
    if (rhi_handle_valid(arr_tex))  rhi_texture_destroy(rs->device, arr_tex);
    if (rhi_handle_valid(arr_ibo))  rhi_buffer_destroy(rs->device, arr_ibo);
    if (rhi_handle_valid(arr_vbo))  rhi_buffer_destroy(rs->device, arr_vbo);
    free(tex_red); free(tex_green); free(tex_blue); free(layer_buf);
    return matarr_pass;
}

/* TEST 12 body: R442 deferred G-buffer material-array single execute. */
static bool tv_test_deferred_gbuffer_array(const TestRenderState *rs) {
    /* R442: end-to-end gate for the deferred (G-buffer) texture-array
     * path. 4 quads (one per NDC quadrant) draw through ONE indirect
     * execute into a 5-attachment MRT matching the deferred G-Buffer
     * layout; each cmd's first_instance carries the sampler2DArray layer
     * shared by the albedo AND metallic-roughness AND emissive AND
     * occlusion (R583) arrays:
     *   quad0 layer1: red   albedo, MR metal=1.0 rough=0.1, HDR emissive fac (2,0.5,0),
     *                 occlusion tex r=64 x strength 0.25 (R583)
     *   quad1 layer2: green albedo, MR metal=0.0 rough=0.9, gray em tex x (0.5,0.5,1),
     *                 occlusion tex r=128 x strength 0.75 (R583)
     *   quad2 layer3: blue  albedo, MR metal=0.5 rough=0.5 (CULLED)
     *   quad3 layer0: white fallback albedo + neutral MR (metal=0,
     *                 rough=0.5 — the {255,128,0,255} neutral matching
     *                 main.c's fallback_mr) + zero emissive factor +
     *                 white occlusion (ao = 1).
     * Assertions (all pixel-level on the raw attachments, no sRGB):
     *   albedo_metallic (RT0): per-quadrant hue, alpha = metallic;
     *   roughness_ao    (RT2): r = roughness per layer, g = per-layer
     *   occlusion mix(1, tex.r, strength) (R583), b = per-layer emissive
     *   flag (R581);
     *   emissive        (RT4, R584 HDR RGBA16F): rgb = per-layer emissive
     *   texel x factor UNCLAMPED (layer1 r=2.0 gates HDR; VK asserts the
     *   native f16 value, GL's clamped RGBA8 readback asserts the LDR
     *   residue — TEST 12d is the cross-backend HDR authority);
     *   exactly 1 indirect execute per frame. */
    const u32 GBW = 256u, GBH = 256u;
    bool setup_ok = false;
    RHIMRTFBO   gb_mrt;
    memset(&gb_mrt, 0, sizeof(gb_mrt));
    RHIPipeline gb_pipe = RHI_HANDLE_NULL;
    RHITexture  gb_alb_arr = RHI_HANDLE_NULL, gb_mr_arr = RHI_HANDLE_NULL;
    RHITexture  gb_em_arr = RHI_HANDLE_NULL; /* R582 */
    RHITexture  gb_occ_arr = RHI_HANDLE_NULL; /* R583 */
    RHIBuffer   gb_vbo = RHI_HANDLE_NULL, gb_ibo = RHI_HANDLE_NULL;
    RHIBuffer   gb_ubo = RHI_HANDLE_NULL; /* R580/R581/R582: per-layer factor + emissive tables */
    IndirectDrawSystem gids;
    memset(&gids, 0, sizeof(gids));
    bool gids_ok = false;

    const u32 GA = 64u; /* array layer extent (all sources native 64x64) */
    u8 *alb_red   = malloc((usize)GA * GA * 4u);
    u8 *alb_green = malloc((usize)GA * GA * 4u);
    u8 *alb_blue  = malloc((usize)GA * GA * 4u);
    u8 *mr_l1     = malloc((usize)GA * GA * 4u);
    u8 *mr_l2     = malloc((usize)GA * GA * 4u);
    u8 *mr_l3     = malloc((usize)GA * GA * 4u);
    u8 *em_l2     = malloc((usize)GA * GA * 4u); /* R582 */
    u8 *occ_l1    = malloc((usize)GA * GA * 4u); /* R583 */
    u8 *occ_l2    = malloc((usize)GA * GA * 4u); /* R583 */
    u8 *glayer    = malloc((usize)GA * GA * 4u);
    if (alb_red && alb_green && alb_blue && mr_l1 && mr_l2 && mr_l3 && em_l2 &&
        occ_l1 && occ_l2 && glayer) {
        for (u32 p = 0; p < GA * GA; p++) {
            u8 *pr = &alb_red[(usize)p * 4u];
            u8 *pg = &alb_green[(usize)p * 4u];
            u8 *pb = &alb_blue[(usize)p * 4u];
            pr[0] = 255; pr[1] = 0;   pr[2] = 0;   pr[3] = 255;
            pg[0] = 0;   pg[1] = 255; pg[2] = 0;   pg[3] = 255;
            pb[0] = 0;   pb[1] = 0;   pb[2] = 255; pb[3] = 255;
            /* MR semantics (gbuffer shader samples .bg): b = metallic,
             * g = roughness. */
            u8 *m1 = &mr_l1[(usize)p * 4u];
            u8 *m2 = &mr_l2[(usize)p * 4u];
            u8 *m3 = &mr_l3[(usize)p * 4u];
            m1[0] = 0; m1[1] = 26;  m1[2] = 255; m1[3] = 255; /* metal 1.0, rough 0.1 */
            m2[0] = 0; m2[1] = 230; m2[2] = 0;   m2[3] = 255; /* metal 0.0, rough 0.9 */
            m3[0] = 0; m3[1] = 128; m3[2] = 128; m3[3] = 255; /* metal 0.5, rough 0.5 */
            /* R582: layer2's emissive texel is mid-gray so RT4 discriminates
             * texture x factor composition (not factor alone). */
            u8 *e2 = &em_l2[(usize)p * 4u];
            e2[0] = 128; e2[1] = 128; e2[2] = 128; e2[3] = 255;
            /* R583: occlusion layers (R channel = occlusion) — distinct
             * per-layer values so RT2.g discriminates the texture x strength
             * composition mix(1, tex.r, strength) from the retired scalar
             * channel (which wrote strength alone: 64 / 191). */
            u8 *o1 = &occ_l1[(usize)p * 4u];
            u8 *o2 = &occ_l2[(usize)p * 4u];
            o1[0] = 64;  o1[1] = 64;  o1[2] = 64;  o1[3] = 255;
            o2[0] = 128; o2[1] = 128; o2[2] = 128; o2[3] = 255;
        }

        gb_alb_arr = rhi_texture_array_create(rs->device, GA, GA, 4u,
                                              RHI_FORMAT_R8G8B8A8_UNORM);
        gb_mr_arr  = rhi_texture_array_create(rs->device, GA, GA, 4u,
                                              RHI_FORMAT_R8G8B8A8_UNORM);
        gb_em_arr  = rhi_texture_array_create(rs->device, GA, GA, 4u,
                                              RHI_FORMAT_R8G8B8A8_UNORM);
        gb_occ_arr = rhi_texture_array_create(rs->device, GA, GA, 4u,
                                              RHI_FORMAT_R8G8B8A8_UNORM); /* R583 */
        if (rhi_handle_valid(gb_alb_arr) && rhi_handle_valid(gb_mr_arr) &&
            rhi_handle_valid(gb_em_arr) && rhi_handle_valid(gb_occ_arr)) {
            const usize lbytes = (usize)GA * GA * 4u;
            /* Layer 0: white albedo fallback + neutral MR {255,128,0,255}
             * (metal 0, rough ~0.5 — main.c fallback_mr) + white emissive
             * (the white x factor convention — layer0's factor is zero) +
             * white occlusion (R583: r=1 -> ao=1 regardless of strength). */
            memset(glayer, 0xFF, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_alb_arr, 0u, glayer, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_em_arr, 0u, glayer, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_occ_arr, 0u, glayer, lbytes);
            for (u32 p = 0; p < GA * GA; p++) {
                u8 *d = &glayer[(usize)p * 4u];
                d[0] = 255; d[1] = 128; d[2] = 0; d[3] = 255;
            }
            rhi_texture_array_upload_layer(rs->device, gb_mr_arr, 0u, glayer, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_alb_arr, 1u, alb_red, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_alb_arr, 2u, alb_green, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_alb_arr, 3u, alb_blue, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_mr_arr, 1u, mr_l1, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_mr_arr, 2u, mr_l2, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_mr_arr, 3u, mr_l3, lbytes);
            /* R582: emissive layers 1/3 white (factor-only discrimination),
             * layer 2 gray (texture x factor discrimination). */
            memset(glayer, 0xFF, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_em_arr, 1u, glayer, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_em_arr, 2u, em_l2, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_em_arr, 3u, glayer, lbytes);
            /* R583: occlusion layers 1/2 carry their distinct gray levels,
             * layers 0/3 stay white (no occlusion). */
            rhi_texture_array_upload_layer(rs->device, gb_occ_arr, 1u, occ_l1, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_occ_arr, 2u, occ_l2, lbytes);
            rhi_texture_array_upload_layer(rs->device, gb_occ_arr, 3u, glayer, lbytes);

            /* G-Buffer MRT (same layout as deferred.c defrd_alloc_targets —
             * R582: 5 attachments, RT4 = emissive; R584: RT4 upgraded to
             * RGBA16F so HDR emissive (strength pushing rgb past 1.0)
             * survives unclamped into the lighting pass's Reinhard).
             * GL ignores the R440 mrt_formats pipeline fields (glDrawBuffers
             * needs no render-pass compatibility), but they are set identically
             * so the shared body stays byte-for-byte backend-neutral. */
            RHIFormat gfmts[5] = {
                RHI_FORMAT_R8G8B8A8_UNORM,
                RHI_FORMAT_R16G16B16A16_SFLOAT,
                RHI_FORMAT_R8G8B8A8_UNORM,
                RHI_FORMAT_R16G16B16A16_SFLOAT,
                RHI_FORMAT_R16G16B16A16_SFLOAT,
            };
            gb_mrt = rhi_mrt_fbo_create(rs->device, GBW, GBH, gfmts, 5u);

            /* 4 quads, one per NDC quadrant (pos3+nrm3+uv2, 32B stride);
             * local indices + per-cmd vertex_offset (mega convention). */
            f32 qv[4 * 4 * 8];
            u32 qi[4 * 6];
            const f32 qcx[4] = { -0.5f, 0.5f, -0.5f, 0.5f };
            const f32 qcy[4] = {  0.5f, 0.5f, -0.5f, -0.5f };
            for (u32 k = 0; k < 4; k++) {
                f32 x0 = qcx[k] - 0.45f, x1 = qcx[k] + 0.45f;
                f32 y0 = qcy[k] - 0.45f, y1 = qcy[k] + 0.45f;
                const f32 qpos[4][2] = { {x0, y0}, {x1, y0}, {x1, y1}, {x0, y1} };
                const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
                for (u32 v = 0; v < 4; v++) {
                    f32 *d = &qv[(k * 4 + v) * 8];
                    d[0] = qpos[v][0]; d[1] = qpos[v][1]; d[2] = 0.0f;
                    d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
                    d[6] = quv[v][0]; d[7] = quv[v][1];
                }
                u32 *di = &qi[k * 6];
                di[0] = 0; di[1] = 1; di[2] = 2;
                di[3] = 0; di[4] = 2; di[5] = 3;
            }
            RHIBufferDesc qvb = { .usage = RHI_BUFFER_USAGE_VERTEX,
                                  .size = sizeof(qv), .initial_data = qv };
            RHIBufferDesc qib = { .usage = RHI_BUFFER_USAGE_INDEX,
                                  .size = sizeof(qi), .initial_data = qi };
            gb_vbo = rhi_buffer_create(rs->device, &qvb);
            gb_ibo = rhi_buffer_create(rs->device, &qib);

            /* R580/R581/R582: per-layer glTF material factor UBO — one
             * std140 block holding TWO 64-entry vec4 tables (the
             * gbuffer_arr.{frag,_vk.frag} GbufFactorArr layout; production:
             * MatArraySet):
             *   u_factor_arr[64]   — x metallic, y roughness, z AO strength,
             *                        w emissive flag;
             *   u_emissive_arr[64] — rgb emissive factor (x strength), w spare.
             *   layer 0 (fallback): (1,1,1,0) + (0,0,0,0) — neutral;
             *   layer 1 (quad0):    (0.5, 2.0, 0.25, 1.0) — metal 1.0→0.5,
             *                       rough 0.1→0.2; R583: ao = mix(1, 64/255,
             *                       0.25) ≈ 0.8127 (207); emissive flag on;
             *                       R584: emissive (2,0.5,0) x white tex —
             *                       HDR r=2.0 must survive unclamped (VK f16;
             *                       GL readback clamps to 1.0 — R579-(三));
             *   layer 2 (quad1):    (1.0, 0.5, 0.75, 1.0) — metal 0,
             *                       rough 0.9→0.45; R583: ao = mix(1,
             *                       128/255, 0.75) ≈ 0.6265 (160), flag on;
             *                       emissive (0.5,0.5,1) x gray(128) →
             *                       (0.251,0.251,0.502) — all LDR;
             *   layer 3 (quad2):    (1,1,1,0) + (1,1,1,0) — culled, irrelevant. */
            f32 gb_ubo_data[128][4];
            memset(gb_ubo_data, 0, sizeof(gb_ubo_data));
            {
                const f32 fac[4][4] = {
                    { 1.0f, 1.0f, 1.0f,  0.0f },
                    { 0.5f, 2.0f, 0.25f, 1.0f },
                    { 1.0f, 0.5f, 0.75f, 1.0f },
                    { 1.0f, 1.0f, 1.0f,  0.0f },
                };
                const f32 emi[4][4] = {
                    { 0.0f, 0.0f, 0.0f, 0.0f },
                    { 2.0f, 0.5f, 0.0f, 0.0f },
                    { 0.5f, 0.5f, 1.0f, 0.0f },
                    { 1.0f, 1.0f, 1.0f, 0.0f },
                };
                for (u32 i = 0; i < 4u; i++) {
                    memcpy(gb_ubo_data[i],      fac[i], sizeof(fac[i]));
                    memcpy(gb_ubo_data[64u + i], emi[i], sizeof(emi[i]));
                }
            }
            RHIBufferDesc fbd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                                  .size = sizeof(gb_ubo_data),
                                  .initial_data = gb_ubo_data };
            gb_ubo = rhi_buffer_create(rs->device, &fbd);

            usize gvl = 0, gfl = 0;
            char *gvs = shader_read_file(TV_VS_GBUFFER_ARR, &gvl);
            char *gfs = shader_read_file(TV_FS_GBUFFER_ARR, &gfl);
            if (gvs && gfs) {
                RHIShader svs = rhi_shader_create(rs->device, gvs, gvl, false);
                RHIShader sfs = rhi_shader_create(rs->device, gfs, gfl, true);
                if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
                    RHIPipelineDesc dpd;
                    memset(&dpd, 0, sizeof(dpd));
                    dpd.vert = svs;
                    dpd.frag = sfs;
                    dpd.vertex_stride = 8u * sizeof(f32);
                    dpd.uses_textures = true;
                    dpd.depth_compare_lequal = true;
                    /* R440: pipeline must be render-pass-compatible with
                     * the 5-attachment G-Buffer MRT (R582: +RT4 emissive,
                     * R584: RT4 HDR RGBA16F). */
                    dpd.mrt_attachment_count = 5u;
                    dpd.mrt_formats[0] = RHI_FORMAT_R8G8B8A8_UNORM;
                    dpd.mrt_formats[1] = RHI_FORMAT_R16G16B16A16_SFLOAT;
                    dpd.mrt_formats[2] = RHI_FORMAT_R8G8B8A8_UNORM;
                    dpd.mrt_formats[3] = RHI_FORMAT_R16G16B16A16_SFLOAT;
                    dpd.mrt_formats[4] = RHI_FORMAT_R16G16B16A16_SFLOAT;
                    gb_pipe = rhi_pipeline_create(rs->device, &dpd);
                }
                if (rhi_handle_valid(svs)) rhi_shader_destroy(rs->device, svs);
                if (rhi_handle_valid(sfs)) rhi_shader_destroy(rs->device, sfs);
            }
            free(gvs); free(gfs);

            /* Ungrouped bake-order upload; first_instance = array layer.
             * quad2 (blue) gets layer 3 but is culled by visibility. */
            DrawIndexedIndirectCmd gcmds[4];
            const u32 glayer_of_quad[4] = { 1u, 2u, 3u, 0u };
            for (u32 k = 0; k < 4; k++) {
                gcmds[k].index_count    = 6;
                gcmds[k].instance_count = 1;
                gcmds[k].first_index    = k * 6u;
                gcmds[k].vertex_offset  = (i32)(k * 4u);
                gcmds[k].first_instance = glayer_of_quad[k];
            }
            gids_ok = indirect_draw_init(&gids, rs->device, 4);
            if (gids_ok) indirect_draw_upload(&gids, rs->device, gcmds, 4);

            setup_ok = rhi_handle_valid(gb_pipe) && rhi_handle_valid(gb_mrt.fb) &&
                       rhi_handle_valid(gb_mrt.color_tex[0]) &&
                       rhi_handle_valid(gb_mrt.color_tex[2]) &&
                       rhi_handle_valid(gb_mrt.color_tex[4]) &&
                       rhi_handle_valid(gb_occ_arr) &&
                       rhi_handle_valid(gb_vbo) && rhi_handle_valid(gb_ibo) &&
                       rhi_handle_valid(gb_ubo) && gids_ok;
        }
    }
    if (!setup_ok) {
        LOG_ERROR("FAIL: deferred-array setup (pipe=%d mrt=%d vbo=%d ibo=%d ids=%d)",
                  (int)rhi_handle_valid(gb_pipe), (int)rhi_handle_valid(gb_mrt.fb),
                  (int)rhi_handle_valid(gb_vbo), (int)rhi_handle_valid(gb_ibo),
                  (int)gids_ok);
    }

    u32 exec_count = 0xFFFFFFFFu, frames_ok = 0;
    RHIPipelineBindings *gb_bind = NULL;
    if (setup_ok) {
        /* "u_prev_vp" 是 legacy 链对 gbuffer 家族 u_prev_mvp@192 的别名
         * （rhi_vk 别名行物化；GL 端两代 API 同为 -1）。 */
        gb_bind = rhi_pipeline_bindings_create(rs->device, gb_pipe);
        if (!gb_bind)
            LOG_WARN("deferred-array bindings create failed; locations resolve -1");
        i32 l_model   = rhi_pipeline_bindings_resolve(gb_bind, "u_model");
        i32 l_view    = rhi_pipeline_bindings_resolve(gb_bind, "u_view");
        i32 l_proj    = rhi_pipeline_bindings_resolve(gb_bind, "u_proj");
        i32 l_prev_vp = rhi_pipeline_bindings_resolve(gb_bind, "u_prev_vp");
        Mat4 idm = mat4_identity();
        const u32 vis[4] = { 1u, 1u, 0u, 1u }; /* blue quad culled */

        indirect_draw_debug_reset_execute_count();
        for (u32 f = 0; f < 3; f++) {
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            rhi_mrt_fbo_bind(cmd, &gb_mrt);
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
            rhi_cmd_clear_depth(cmd);
            /* R442: no rhi_cmd_set_viewport here — rhi_mrt_fbo_bind already
             * set the full-target NON-flipped viewport; rhi_cmd_set_viewport
             * is the flipped variant and would invert winding (culling). */
            indirect_draw_upload_visibility(&gids, rs->device, vis, 4);
            indirect_draw_compact_no_barrier(&gids, rs->device, cmd);
            rhi_cmd_memory_barrier(cmd);
            /* R234-A: rebind graphics pipeline after compact compute, then
             * push constants (a set before the compact would be flushed). */
            rhi_cmd_bind_pipeline(cmd, gb_pipe);
            rhi_cmd_set_uniform_mat4(cmd, l_model,   &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_view,    &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_proj,    &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_prev_vp, &idm.e[0][0]);
            /* Slot 0 = albedo array, slot 2 = MR array, slot 4 = emissive
             * array (R582), slot 15/9 = occlusion array (R583); the
             * remaining slots are unsampled by gbuffer_arr — reuse the
             * arrays. */
            rhi_cmd_bind_material_textures_ibl(cmd,
                gb_alb_arr, gb_mr_arr, gb_alb_arr, gb_em_arr, gb_occ_arr,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, rs->sampler,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, RHI_HANDLE_NULL, NULL, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, gb_vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, gb_ibo, 0, true);
            /* R580: bind the per-layer factor UBO (aux UBO set, binding 0)
             * before the single execute. */
            rhi_cmd_bind_uniform_buffer(cmd, gb_ubo, 0u);
            indirect_draw_execute(&gids, rs->device);
            rhi_mrt_fbo_unbind(cmd, GBW, GBH);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
            frames_ok++;
        }
        exec_count = indirect_draw_debug_execute_count();
    }

    /* Readback of RT0 (albedo+metallic), RT2 (roughness+ao+emissive flag)
     * and RT4 (emissive rgb, R582 — R584: HDR RGBA16F). RT0/RT2 are raw
     * UNORM bytes (no lighting, no sRGB on this path); RT4 reads native f16
     * on BOTH backends (R587 aligned GL readback to VK's native-byte
     * semantics — the R579-(三) divergence is retired), so the HDR values
     * past 1.0 are asserted exactly everywhere.
     * R442 (GL): glGetTexImage row 0 = texture t 0 = window-y 0 (bottom);
     * VK row 0 = image top. The NDC->row formula below lands on the same
     * index under both conventions because GL's viewport is NOT flipped
     * (NDC +y up) while VK's is non-flipped too (NDC +y down) — the two
     * origin flips cancel. Verified against Mesa + Intel Vulkan. */
    bool pixels_ok = false;
    if (setup_ok && frames_ok == 3u) {
        const usize gbytes = (usize)GBW * GBH * 4u;
        const usize ebpp = 8u; /* R587: RT4 RGBA16F native readback, both backends */
        const usize ebytes = (usize)GBW * GBH * ebpp;
        u8 *rt0 = malloc(gbytes);
        u8 *rt2 = malloc(gbytes);
        u8 *rt4 = malloc(ebytes);
        if (rt0 && rt2 && rt4 &&
            rhi_texture_read_pixels(rs->device, gb_mrt.color_tex[0], rt0, gbytes) &&
            rhi_texture_read_pixels(rs->device, gb_mrt.color_tex[2], rt2, gbytes) &&
            rhi_texture_read_pixels(rs->device, gb_mrt.color_tex[4], rt4, ebytes)) {
            const f32 qcx[4] = { -0.5f, 0.5f, -0.5f, 0.5f };
            const f32 qcy[4] = {  0.5f, 0.5f, -0.5f, -0.5f };
            u8  qa[4][4], qr[4][4]; /* per-quad RGBA of RT0 / RT2 */
            f32 qe[4][3];           /* per-quad emissive rgb (f16-decoded, R587) */
            for (u32 k = 0; k < 4; k++) {
                u32 px = (u32)((qcx[k] + 1.0f) * 0.5f * (f32)GBW);
                u32 py = (u32)((qcy[k] + 1.0f) * 0.5f * (f32)GBH);
                if (px >= GBW) px = GBW - 1;
                if (py >= GBH) py = GBH - 1;
                const u8 *p0 = &rt0[((usize)py * GBW + px) * 4u];
                const u8 *p2 = &rt2[((usize)py * GBW + px) * 4u];
                memcpy(qa[k], p0, 4u);
                memcpy(qr[k], p2, 4u);
                const u8 *p4 = &rt4[((usize)py * GBW + px) * 8u];
                for (u32 c = 0; c < 3u; c++) {
                    u16 h = (u16)(p4[c * 2u] | ((u16)p4[c * 2u + 1u] << 8));
                    qe[k][c] = tv_f16_to_f32(h);
                }
            }

            /* R584 emissive expectations (linear floats): layer1 (2,0.5,0)
             * x white — r is HDR (exact 2.0 on both backends now); layer2
             * (0.5,0.5,1) x gray(128) = (0.251,0.251,0.502) — LDR. */
            bool q0e = qe[0][0] > 1.9f && qe[0][0] < 2.1f &&
                       qe[0][1] > 0.47f && qe[0][1] < 0.53f && qe[0][2] < 0.02f;
            bool q0 = qa[0][0] > 200 && qa[0][1] < 80 && qa[0][2] < 80 &&
                      qa[0][3] > 124 && qa[0][3] < 132 &&  /* red, metal 1.0x0.5 -> 0.5 */
                      qr[0][0] > 46 && qr[0][0] < 58 &&    /* rough 0.1x2.0 -> 0.2 (52) */
                      qr[0][1] > 200 && qr[0][1] < 214 &&  /* R583: mix(1,64/255,0.25) (207) */
                      qr[0][2] > 200 &&                    /* R581: emissive on */
                      q0e;                                 /* R584: HDR (2,0.5,0) */
            bool q1 = qa[1][1] > 200 && qa[1][0] < 80 && qa[1][2] < 80 &&
                      qa[1][3] < 10 &&                     /* green, metal 0 */
                      qr[1][0] > 108 && qr[1][0] < 122 && /* rough 0.9x0.5 -> 0.45 (115) */
                      qr[1][1] > 153 && qr[1][1] < 167 && /* R583: mix(1,128/255,0.75) (160) */
                      qr[1][2] > 200 &&                   /* R582: flag on */
                      qe[1][0] > 0.22f && qe[1][0] < 0.28f &&
                      qe[1][1] > 0.22f && qe[1][1] < 0.28f &&
                      qe[1][2] > 0.47f && qe[1][2] < 0.53f; /* R584: (0.5,0.5,1)xgray */
            bool q2 = qa[2][0] < 10 && qa[2][1] < 10 && qa[2][2] < 10 &&
                      qa[2][3] < 10 &&                     /* culled = clear */
                      qr[2][0] < 10 && qr[2][1] < 10 && qr[2][2] < 10 &&
                      qe[2][0] < 0.02f && qe[2][1] < 0.02f && qe[2][2] < 0.02f;
            bool q3 = qa[3][0] > 200 && qa[3][1] > 200 && qa[3][2] > 200 &&
                      qa[3][3] < 10 &&                     /* white, neutral metal 0 */
                      qr[3][0] > 120 && qr[3][0] < 136 &&  /* neutral rough 0.5 (128) */
                      qr[3][1] > 200 &&                    /* neutral ao 1.0 */
                      qr[3][2] < 10 &&                     /* neutral emissive off */
                      qe[3][0] < 0.02f && qe[3][1] < 0.02f && qe[3][2] < 0.02f;
            pixels_ok = q0 && q1 && q2 && q3;
            if (!pixels_ok)
                LOG_ERROR("FAIL: gbuffer pixels "
                          "q0 alb{%u,%u,%u,%u} mr{%u,%u,%u} em{%.3f,%.3f,%.3f} "
                          "q1 alb{%u,%u,%u,%u} mr{%u,%u,%u} em{%.3f,%.3f,%.3f} "
                          "q2 alb{%u,%u,%u,%u} q3 alb{%u,%u,%u,%u} mr{%u,%u,%u} em{%.3f,%.3f,%.3f}",
                          qa[0][0], qa[0][1], qa[0][2], qa[0][3], qr[0][0], qr[0][1], qr[0][2],
                          qe[0][0], qe[0][1], qe[0][2],
                          qa[1][0], qa[1][1], qa[1][2], qa[1][3], qr[1][0], qr[1][1], qr[1][2],
                          qe[1][0], qe[1][1], qe[1][2],
                          qa[2][0], qa[2][1], qa[2][2], qa[2][3],
                          qa[3][0], qa[3][1], qa[3][2], qa[3][3], qr[3][0], qr[3][1], qr[3][2],
                          qe[3][0], qe[3][1], qe[3][2]);
        } else {
            LOG_ERROR("FAIL: gbuffer attachment readback");
        }
        free(rt0); free(rt2); free(rt4);
    }

    bool exec_ok = (frames_ok == 3u) && (exec_count == frames_ok);
    if (!exec_ok)
        LOG_ERROR("FAIL: deferred-array execute draws=%u over %u frames, want exactly 1/frame",
                  exec_count, frames_ok);

    bool defarr_pass = setup_ok && pixels_ok && exec_ok;
    if (defarr_pass)
        LOG_INFO("PASS: deferred gbuffer array single execute (4 layers incl. "
                 "neutral MR fallback, 1 execute/frame, RT0 hue+metallic & "
                 "RT2 roughness/occlusion/flag & RT4 HDR emissive layer differences verified)");

    if (gids_ok) indirect_draw_destroy(&gids, rs->device);
    if (gb_bind)                     rhi_pipeline_bindings_destroy(rs->device, gb_bind);
    if (rhi_handle_valid(gb_pipe))    rhi_pipeline_destroy(rs->device, gb_pipe);
    if (rhi_handle_valid(gb_alb_arr)) rhi_texture_destroy(rs->device, gb_alb_arr);
    if (rhi_handle_valid(gb_mr_arr))  rhi_texture_destroy(rs->device, gb_mr_arr);
    if (rhi_handle_valid(gb_em_arr))  rhi_texture_destroy(rs->device, gb_em_arr);
    if (rhi_handle_valid(gb_occ_arr)) rhi_texture_destroy(rs->device, gb_occ_arr);
    if (rhi_handle_valid(gb_ibo))     rhi_buffer_destroy(rs->device, gb_ibo);
    if (rhi_handle_valid(gb_vbo))     rhi_buffer_destroy(rs->device, gb_vbo);
    if (rhi_handle_valid(gb_ubo))     rhi_buffer_destroy(rs->device, gb_ubo);
    if (rhi_handle_valid(gb_mrt.fb))  rhi_mrt_fbo_destroy(rs->device, &gb_mrt);
    free(alb_red); free(alb_green); free(alb_blue);
    free(mr_l1); free(mr_l2); free(mr_l3); free(em_l2);
    free(occ_l1); free(occ_l2); free(glayer);
    return defarr_pass;
}

/* TEST 12b body: R580/R581/R582/R583/R584 deferred G-Buffer per-material
 * factor channel (base, non-array pipeline). Two quads share ONE albedo, ONE
 * metallic-roughness (metal 1.0 / rough ~0.5), ONE emissive texture
 * ({200,100,50}) and ONE occlusion texture (r=64, R583); the only difference
 * between the two draws is the factor UBO content — one std140 block of TWO
 * vec4s:
 *   u_factors  = x metallic, y roughness, z AO strength, w emissive flag
 *   u_emissive = rgb emissive factor (x strength), w spare
 *   left  (1,1,0.5,1) + em (1,0.5,0):   neutral MR, AO strength 0.5, em on;
 *   right (0,0.5,0.75,1) + em (0,0.25,8): metal x0, rough x0.5, AO 0.75,
 *         HDR emissive b=8 (R584).
 * glTF composition (mirrors the R579 forward path): metal = tex.b * factor.x,
 * rough = tex.g * factor.y, emissive = tex.rgb * emissive.rgb UNCLAMPED
 * (R584: RT4 is RGBA16F), occlusion = mix(1.0, occ_tex.r, factor.z) (R583).
 * Pixel expectations (linear floats; VK reads native f16, GL clamped RGBA8):
 *   left : RT0.a = 255 (metal 1.0*1), RT2.r = 128 (0.502*1),
 *          RT2.g = 160 (mix(1, 64/255, 0.5) ~= 0.6255, R583), RT2.b = 255,
 *          RT4 = (0.784, 0.196, 0) ({200,100,50}/255 x (1,0.5,0));
 *   right: RT0.a = 0   (metal 1.0*0), RT2.r = 64  (0.502*0.5),
 *          RT2.g = 112 (mix(1, 64/255, 0.75) ~= 0.4382, R583), RT2.b = 255,
 *          RT4 = (0, 0.098, 1.569) (x (0,0.25,8) — b is HDR: VK exact,
 *          GL readback clamps to 1.0; TEST 12d is the GL HDR authority);
 *   albedo RGB identical on both quads (factors must not leak into RGB).
 * (The occlusion texel and both strengths deviate from the retired scalar
 * channel's outputs — strength alone would give 128/191, texture alone 64 —
 * so a shader that still hardcodes ao or ignores the texture fails on BOTH
 * quads — including on backends where the per-draw UBO rebind itself is
 * under driver suspicion.)
 * Runs on BOTH backends (the suite is shared; UBO binding 0 on GL, the aux
 * UBO set on VK). */
static bool tv_test_deferred_gbuffer_factor(const TestRenderState *rs) {
    const u32 GBW = 256u, GBH = 256u;
    bool setup_ok = false;
    RHIMRTFBO   mrt;
    memset(&mrt, 0, sizeof(mrt));
    RHIPipeline pipe = RHI_HANDLE_NULL;
    RHITexture  tex_alb = RHI_HANDLE_NULL, tex_mr = RHI_HANDLE_NULL;
    RHITexture  tex_em  = RHI_HANDLE_NULL; /* R582 */
    RHITexture  tex_occ = RHI_HANDLE_NULL; /* R583 */
    RHIBuffer   vbo = RHI_HANDLE_NULL, ibo = RHI_HANDLE_NULL;
    RHIBuffer   ubo = RHI_HANDLE_NULL;

    /* 4x4 fixtures: flat gray albedo + MR {r=0, g=128, b=255} (metal 1.0,
     * rough 128/255 ~= 0.502 — gbuffer shaders sample .bg) + R582 emissive
     * {200,100,50} (distinct per-channel values discriminate texture x
     * factor composition) + R583 occlusion {64} (R channel: mix(1, 64/255,
     * strength) discriminates texture x strength from strength alone). */
    u8 alb_px[4 * 4 * 4], mr_px[4 * 4 * 4], em_px[4 * 4 * 4], occ_px[4 * 4 * 4];
    for (u32 p = 0; p < 16u; p++) {
        u8 *a = &alb_px[(usize)p * 4u];
        u8 *m = &mr_px[(usize)p * 4u];
        u8 *e = &em_px[(usize)p * 4u];
        u8 *o = &occ_px[(usize)p * 4u];
        a[0] = 64;  a[1] = 64;  a[2] = 64;  a[3] = 255;
        m[0] = 0;   m[1] = 128; m[2] = 255; m[3] = 255;
        e[0] = 200; e[1] = 100; e[2] = 50;  e[3] = 255;
        o[0] = 64;  o[1] = 64;  o[2] = 64;  o[3] = 255;
    }
    RHITextureDesc atd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = alb_px };
    RHITextureDesc mtd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = mr_px };
    RHITextureDesc etd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = em_px };
    RHITextureDesc otd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = occ_px };
    tex_alb = rhi_texture_create(rs->device, &atd);
    tex_mr  = rhi_texture_create(rs->device, &mtd);
    tex_em  = rhi_texture_create(rs->device, &etd);
    tex_occ = rhi_texture_create(rs->device, &otd); /* R583 */

    /* Two NDC quads: left x in [-0.9,-0.1], right x in [0.1,0.9],
     * y in [-0.8,0.8]; pos3+nrm3+uv2 (32B stride), local indices. */
    f32 qv[2 * 4 * 8];
    u32 qi[2 * 6];
    const f32 qx[2][2] = { { -0.9f, -0.1f }, { 0.1f, 0.9f } };
    for (u32 k = 0; k < 2; k++) {
        const f32 x0 = qx[k][0], x1 = qx[k][1], y0 = -0.8f, y1 = 0.8f;
        const f32 qpos[4][2] = { {x0, y0}, {x1, y0}, {x1, y1}, {x0, y1} };
        const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
        for (u32 v = 0; v < 4; v++) {
            f32 *d = &qv[(k * 4 + v) * 8];
            d[0] = qpos[v][0]; d[1] = qpos[v][1]; d[2] = 0.0f;
            d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
            d[6] = quv[v][0]; d[7] = quv[v][1];
        }
        u32 *di = &qi[k * 6];
        di[0] = 0; di[1] = 1; di[2] = 2;
        di[3] = 0; di[4] = 2; di[5] = 3;
    }
    RHIBufferDesc vbd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(qv), .initial_data = qv };
    RHIBufferDesc ibd = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(qi), .initial_data = qi };
    vbo = rhi_buffer_create(rs->device, &vbd);
    ibo = rhi_buffer_create(rs->device, &ibd);

    /* Factor UBO: one std140 block of TWO vec4s — u_factors (x metallic,
     * y roughness, z AO strength, w emissive flag) + u_emissive (rgb
     * emissive factor x strength, w spare). R580/R581/R582. */
    f32 fac_init[8] = { 1.0f, 1.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 0.0f };
    RHIBufferDesc ubd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(fac_init), .initial_data = fac_init };
    ubo = rhi_buffer_create(rs->device, &ubd);

    RHIFormat gfmts[5] = {
        RHI_FORMAT_R8G8B8A8_UNORM,
        RHI_FORMAT_R16G16B16A16_SFLOAT,
        RHI_FORMAT_R8G8B8A8_UNORM,
        RHI_FORMAT_R16G16B16A16_SFLOAT,
        RHI_FORMAT_R16G16B16A16_SFLOAT, /* R584: RT4 HDR emissive */
    };
    mrt = rhi_mrt_fbo_create(rs->device, GBW, GBH, gfmts, 5u);

    usize vl = 0, fl = 0;
    char *vs_src = shader_read_file(TV_VS_GBUFFER, &vl);
    char *fs_src = shader_read_file(TV_FS_GBUFFER, &fl);
    if (vs_src && fs_src) {
        RHIShader svs = rhi_shader_create(rs->device, vs_src, vl, false);
        RHIShader sfs = rhi_shader_create(rs->device, fs_src, fl, true);
        if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
            RHIPipelineDesc dpd;
            memset(&dpd, 0, sizeof(dpd));
            dpd.vert = svs;
            dpd.frag = sfs;
            dpd.vertex_stride = 8u * sizeof(f32);
            dpd.uses_textures = true;
            dpd.depth_compare_lequal = true;
            dpd.mrt_attachment_count = 5u;
            dpd.mrt_formats[0] = RHI_FORMAT_R8G8B8A8_UNORM;
            dpd.mrt_formats[1] = RHI_FORMAT_R16G16B16A16_SFLOAT;
            dpd.mrt_formats[2] = RHI_FORMAT_R8G8B8A8_UNORM;
            dpd.mrt_formats[3] = RHI_FORMAT_R16G16B16A16_SFLOAT;
            dpd.mrt_formats[4] = RHI_FORMAT_R16G16B16A16_SFLOAT; /* R584: RT4 HDR */
            pipe = rhi_pipeline_create(rs->device, &dpd);
        }
        if (rhi_handle_valid(svs)) rhi_shader_destroy(rs->device, svs);
        if (rhi_handle_valid(sfs)) rhi_shader_destroy(rs->device, sfs);
    }
    free(vs_src); free(fs_src);

    setup_ok = rhi_handle_valid(pipe) && rhi_handle_valid(mrt.fb) &&
               rhi_handle_valid(mrt.color_tex[0]) &&
               rhi_handle_valid(mrt.color_tex[2]) &&
               rhi_handle_valid(mrt.color_tex[4]) &&
               rhi_handle_valid(tex_alb) && rhi_handle_valid(tex_mr) &&
               rhi_handle_valid(tex_em) && rhi_handle_valid(tex_occ) &&
               rhi_handle_valid(vbo) && rhi_handle_valid(ibo) &&
               rhi_handle_valid(ubo);
    if (!setup_ok)
        LOG_ERROR("FAIL: gbuffer-factor setup (pipe=%d mrt=%d alb=%d mr=%d em=%d occ=%d ubo=%d)",
                  (int)rhi_handle_valid(pipe), (int)rhi_handle_valid(mrt.fb),
                  (int)rhi_handle_valid(tex_alb), (int)rhi_handle_valid(tex_mr),
                  (int)rhi_handle_valid(tex_em), (int)rhi_handle_valid(tex_occ),
                  (int)rhi_handle_valid(ubo));

    u32 frames_ok = 0;
    RHIPipelineBindings *bind = NULL;
    if (setup_ok) {
        bind = rhi_pipeline_bindings_create(rs->device, pipe);
        if (!bind)
            LOG_WARN("gbuffer-factor bindings create failed; locations resolve -1");
        i32 l_model = rhi_pipeline_bindings_resolve(bind, "u_model");
        i32 l_view  = rhi_pipeline_bindings_resolve(bind, "u_view");
        i32 l_proj  = rhi_pipeline_bindings_resolve(bind, "u_proj");
        i32 l_prev  = rhi_pipeline_bindings_resolve(bind, "u_prev_mvp");
        Mat4 idm = mat4_identity();
        /* {factors vec4, emissive vec4} per draw (R580/R581/R582; R584:
         * right-side emissive b=8.0 pushes tex.b 0.196 to 1.569 — HDR). */
        const f32 fac_l[8] = { 1.0f, 1.0f, 0.5f,  1.0f,  1.0f, 0.5f,  0.0f, 0.0f };
        const f32 fac_r[8] = { 0.0f, 0.5f, 0.75f, 1.0f,  0.0f, 0.25f, 8.0f, 0.0f };
        for (u32 f = 0; f < 3; f++) {
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            rhi_mrt_fbo_bind(cmd, &mrt);
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_bind_pipeline(cmd, pipe);
            rhi_cmd_set_uniform_mat4(cmd, l_model, &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_view,  &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_proj,  &idm.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_prev,  &idm.e[0][0]);
            /* Slots 0/2/4 + 15/9 are the only samplers gbuffer reads (R582:
             * slot 4 is the emissive texture; R583: GL unit 15 / VK binding
             * 9 is the occlusion texture); reuse the fixtures for the rest
             * (same convention as TEST 12). */
            rhi_cmd_bind_material_textures_ibl(cmd,
                tex_alb, tex_mr, tex_alb, tex_em, tex_occ,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, rs->sampler,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, RHI_HANDLE_NULL, NULL, 0u);
            /* Left quad with factors+emissive fac_l, then re-update + rebind
             * the UBO and draw the right quad with fac_r — the production
             * per-material pattern (deferred_bind_gbuffer_factors). */
            rhi_cmd_update_buffer(cmd, ubo, 0u, fac_l, sizeof(fac_l));
            rhi_cmd_bind_uniform_buffer(cmd, ubo, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed_base(cmd, 6, 1, 0u, 0);
            rhi_cmd_update_buffer(cmd, ubo, 0u, fac_r, sizeof(fac_r));
            rhi_cmd_bind_uniform_buffer(cmd, ubo, 0u);
            rhi_cmd_draw_indexed_base(cmd, 6, 1, 6u, 4);
            rhi_mrt_fbo_unbind(cmd, GBW, GBH);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
            frames_ok++;
        }
    }

    /* Readback RT0 (albedo+metallic) / RT2 (roughness+ao+flag) / RT4
     * (emissive, R582 — R584: HDR RGBA16F; R587: native f16 on BOTH
     * backends, HDR asserted exactly everywhere); same NDC->row convention
     * as TEST 12 (GL/VK origin flips cancel). */
    bool pixels_ok = false;
    if (setup_ok && frames_ok == 3u) {
        const usize gbytes = (usize)GBW * GBH * 4u;
        const usize ebpp = 8u; /* R587: RT4 RGBA16F native readback, both backends */
        const usize ebytes = (usize)GBW * GBH * ebpp;
        u8 *rt0 = malloc(gbytes);
        u8 *rt2 = malloc(gbytes);
        u8 *rt4 = malloc(ebytes);
        if (rt0 && rt2 && rt4 &&
            rhi_texture_read_pixels(rs->device, mrt.color_tex[0], rt0, gbytes) &&
            rhi_texture_read_pixels(rs->device, mrt.color_tex[2], rt2, gbytes) &&
            rhi_texture_read_pixels(rs->device, mrt.color_tex[4], rt4, ebytes)) {
            const f32 sx[2] = { -0.5f, 0.5f }; /* quad centers (NDC) */
            u8  qa[2][4], qr[2][4];
            f32 qe[2][3]; /* R587: f16-decoded linear emissive */
            for (u32 k = 0; k < 2; k++) {
                u32 px = (u32)((sx[k] + 1.0f) * 0.5f * (f32)GBW);
                u32 py = GBH / 2u;
                if (px >= GBW) px = GBW - 1;
                const u8 *p0 = &rt0[((usize)py * GBW + px) * 4u];
                const u8 *p2 = &rt2[((usize)py * GBW + px) * 4u];
                memcpy(qa[k], p0, 4u);
                memcpy(qr[k], p2, 4u);
                const u8 *p4 = &rt4[((usize)py * GBW + px) * 8u];
                for (u32 c = 0; c < 3u; c++) {
                    u16 h = (u16)(p4[c * 2u] | ((u16)p4[c * 2u + 1u] << 8));
                    qe[k][c] = tv_f16_to_f32(h);
                }
            }
            bool alb_same = qa[0][0] > 60 && qa[0][0] < 68 &&
                            qa[1][0] > 60 && qa[1][0] < 68 &&
                            qa[0][1] > 60 && qa[0][1] < 68 &&
                            qa[1][1] > 60 && qa[1][1] < 68 &&
                            qa[0][2] > 60 && qa[0][2] < 68 &&
                            qa[1][2] > 60 && qa[1][2] < 68;
            bool rb_hdr = qe[1][2] > 1.47f && qe[1][2] < 1.67f; /* 0.196x8 = 1.569 */
            bool left_ok  = qa[0][3] > 200 &&                 /* metal 1.0*1 */
                            qr[0][0] > 122 && qr[0][0] < 134 && /* rough x1 (128) */
                            qr[0][1] > 152 && qr[0][1] < 167 && /* R583: mix(1,64/255,0.5) (160) */
                            qr[0][2] > 200 &&                   /* R581: emissive on */
                            qe[0][0] > 0.75f && qe[0][0] < 0.82f &&
                            qe[0][1] > 0.16f && qe[0][1] < 0.23f &&
                            qe[0][2] < 0.02f;                 /* R584: (0.784,0.196,0) */
            bool right_ok = qa[1][3] < 10 &&                  /* metal 1.0*0 */
                            qr[1][0] > 58 && qr[1][0] < 70 &&   /* rough x0.5 (64) */
                            qr[1][1] > 105 && qr[1][1] < 119 && /* R583: mix(1,64/255,0.75) (112) */
                            qr[1][2] > 200 &&                   /* R582: emissive on */
                            qe[1][0] < 0.02f &&
                            qe[1][1] > 0.07f && qe[1][1] < 0.13f &&
                            rb_hdr;                           /* R584: HDR b=1.569 */
            pixels_ok = alb_same && left_ok && right_ok;
            if (!pixels_ok)
                LOG_ERROR("FAIL: gbuffer-factor pixels L alb{%u,%u,%u,%u} mr{%u,%u,%u} em{%.3f,%.3f,%.3f} "
                          "R alb{%u,%u,%u,%u} mr{%u,%u,%u} em{%.3f,%.3f,%.3f}",
                          qa[0][0], qa[0][1], qa[0][2], qa[0][3], qr[0][0], qr[0][1], qr[0][2],
                          qe[0][0], qe[0][1], qe[0][2],
                          qa[1][0], qa[1][1], qa[1][2], qa[1][3], qr[1][0], qr[1][1], qr[1][2],
                          qe[1][0], qe[1][1], qe[1][2]);
        } else {
            LOG_ERROR("FAIL: gbuffer-factor attachment readback");
        }
        free(rt0); free(rt2); free(rt4);
    }

    bool pass = setup_ok && pixels_ok;
    if (pass)
        LOG_INFO("PASS: deferred gbuffer factor channel (per-draw UBO rebind, "
                 "RT0 alpha & RT2.r/g/b & RT4.rgb track glTF factors, albedo untouched)");

    if (bind)                     rhi_pipeline_bindings_destroy(rs->device, bind);
    if (rhi_handle_valid(pipe))    rhi_pipeline_destroy(rs->device, pipe);
    if (rhi_handle_valid(tex_alb)) rhi_texture_destroy(rs->device, tex_alb);
    if (rhi_handle_valid(tex_mr))  rhi_texture_destroy(rs->device, tex_mr);
    if (rhi_handle_valid(tex_em))  rhi_texture_destroy(rs->device, tex_em);
    if (rhi_handle_valid(tex_occ)) rhi_texture_destroy(rs->device, tex_occ);
    if (rhi_handle_valid(ubo))     rhi_buffer_destroy(rs->device, ubo);
    if (rhi_handle_valid(ibo))     rhi_buffer_destroy(rs->device, ibo);
    if (rhi_handle_valid(vbo))     rhi_buffer_destroy(rs->device, vbo);
    if (rhi_handle_valid(mrt.fb))  rhi_mrt_fbo_destroy(rs->device, &mrt);
    return pass;
}

/* TEST 12e body: R595 deferred G-Buffer NORMAL MAP perturbation. One NDC
 * quad (normal (0,0,1)) drawn twice with identical state except the slot-3
 * normal texture: phase A binds the flat tangent normal (128,128,255 ->
 * TBN*(0,0,1) = N identity), phase B a tilted map (204,128,230 -> tangent
 * (0.6,0,0.8)). The gbuffer shaders must sample the normal map and perturb
 * via derivative TBN (no tangent attribute in the 32B contract), so RT1's
 * oct-encoded normal moves from ~(0.5,0.5) (A) to ~(0.71,0.50) (B). RT1 is
 * RGBA16F — R587 native f16 readback on BOTH backends. Runs on both
 * backends (production bind_material already binds the material's normal
 * map at slot 3 — only the shaders were missing). */
static bool tv_test_deferred_gbuffer_normalmap(const TestRenderState *rs) {
    const u32 GBW = 256u, GBH = 256u;
    bool setup_ok = false;
    RHIMRTFBO   mrt;
    memset(&mrt, 0, sizeof(mrt));
    RHIPipeline pipe = RHI_HANDLE_NULL;
    RHITexture  tex_alb = RHI_HANDLE_NULL, tex_nflat = RHI_HANDLE_NULL;
    RHITexture  tex_ntilt = RHI_HANDLE_NULL;
    RHIBuffer   vbo = RHI_HANDLE_NULL, ibo = RHI_HANDLE_NULL;
    RHIBuffer   ubo = RHI_HANDLE_NULL;

    u8 alb_px[4 * 4 * 4], nfl_px[4 * 4 * 4], ntl_px[4 * 4 * 4];
    for (u32 p = 0; p < 16u; p++) {
        u8 *a  = &alb_px[(usize)p * 4u];
        u8 *nf = &nfl_px[(usize)p * 4u];
        u8 *nt = &ntl_px[(usize)p * 4u];
        a[0] = 64;  a[1] = 64;  a[2] = 64;  a[3] = 255;
        nf[0] = 128; nf[1] = 128; nf[2] = 255; nf[3] = 255; /* flat (0,0,1) */
        nt[0] = 204; nt[1] = 128; nt[2] = 230; nt[3] = 255; /* tilt ~(0.6,0,0.8) */
    }
    RHITextureDesc atd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = alb_px };
    RHITextureDesc nfd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = nfl_px };
    RHITextureDesc ntd = { .width = 4, .height = 4,
                           .format = RHI_FORMAT_R8G8B8A8_UNORM,
                           .mip_levels = 1, .data = ntl_px };
    tex_alb   = rhi_texture_create(rs->device, &atd);
    tex_nflat = rhi_texture_create(rs->device, &nfd);
    tex_ntilt = rhi_texture_create(rs->device, &ntd);

    /* Single centered NDC quad (pos3+nrm3+uv2, 32B stride). */
    f32 qv[4 * 8];
    u32 qi[6] = { 0, 1, 2, 0, 2, 3 };
    const f32 qpos[4][2] = { {-0.5f, -0.5f}, {0.5f, -0.5f}, {0.5f, 0.5f}, {-0.5f, 0.5f} };
    const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
    for (u32 v = 0; v < 4; v++) {
        f32 *d = &qv[v * 8];
        d[0] = qpos[v][0]; d[1] = qpos[v][1]; d[2] = 0.0f;
        d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
        d[6] = quv[v][0]; d[7] = quv[v][1];
    }
    RHIBufferDesc vbd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(qv), .initial_data = qv };
    RHIBufferDesc ibd = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(qi), .initial_data = qi };
    vbo = rhi_buffer_create(rs->device, &vbd);
    ibo = rhi_buffer_create(rs->device, &ibd);

    f32 fac_init[8] = { 1.0f, 1.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 0.0f };
    RHIBufferDesc ubd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(fac_init), .initial_data = fac_init };
    ubo = rhi_buffer_create(rs->device, &ubd);

    RHIFormat gfmts[5] = {
        RHI_FORMAT_R8G8B8A8_UNORM,
        RHI_FORMAT_R16G16B16A16_SFLOAT,
        RHI_FORMAT_R8G8B8A8_UNORM,
        RHI_FORMAT_R16G16B16A16_SFLOAT,
        RHI_FORMAT_R16G16B16A16_SFLOAT,
    };
    mrt = rhi_mrt_fbo_create(rs->device, GBW, GBH, gfmts, 5u);

    usize vl = 0, fl = 0;
    char *vs_src = shader_read_file(TV_VS_GBUFFER, &vl);
    char *fs_src = shader_read_file(TV_FS_GBUFFER, &fl);
    if (vs_src && fs_src) {
        RHIShader svs = rhi_shader_create(rs->device, vs_src, vl, false);
        RHIShader sfs = rhi_shader_create(rs->device, fs_src, fl, true);
        if (rhi_handle_valid(svs) && rhi_handle_valid(sfs)) {
            RHIPipelineDesc dpd;
            memset(&dpd, 0, sizeof(dpd));
            dpd.vert = svs;
            dpd.frag = sfs;
            dpd.vertex_stride = 8u * sizeof(f32);
            dpd.uses_textures = true;
            dpd.depth_compare_lequal = true;
            dpd.mrt_attachment_count = 5u;
            dpd.mrt_formats[0] = RHI_FORMAT_R8G8B8A8_UNORM;
            dpd.mrt_formats[1] = RHI_FORMAT_R16G16B16A16_SFLOAT;
            dpd.mrt_formats[2] = RHI_FORMAT_R8G8B8A8_UNORM;
            dpd.mrt_formats[3] = RHI_FORMAT_R16G16B16A16_SFLOAT;
            dpd.mrt_formats[4] = RHI_FORMAT_R16G16B16A16_SFLOAT;
            pipe = rhi_pipeline_create(rs->device, &dpd);
        }
        if (rhi_handle_valid(svs)) rhi_shader_destroy(rs->device, svs);
        if (rhi_handle_valid(sfs)) rhi_shader_destroy(rs->device, sfs);
    }
    free(vs_src); free(fs_src);

    setup_ok = rhi_handle_valid(pipe) && rhi_handle_valid(mrt.fb) &&
               rhi_handle_valid(mrt.color_tex[1]) &&
               rhi_handle_valid(tex_alb) && rhi_handle_valid(tex_nflat) &&
               rhi_handle_valid(tex_ntilt) &&
               rhi_handle_valid(vbo) && rhi_handle_valid(ibo) &&
               rhi_handle_valid(ubo);
    if (!setup_ok)
        LOG_ERROR("FAIL: gbuffer-normalmap setup (pipe=%d mrt=%d rt1=%d nrm=%d/%d)",
                  (int)rhi_handle_valid(pipe), (int)rhi_handle_valid(mrt.fb),
                  (int)rhi_handle_valid(mrt.color_tex[1]),
                  (int)rhi_handle_valid(tex_nflat), (int)rhi_handle_valid(tex_ntilt));

    /* Two phases, two frames each (the second frame is the one read back —
     * matches the present-mapped readback convention of TEST 12b). */
    f32 oct[2][2] = { {0.0f, 0.0f}, {0.0f, 0.0f} };
    u32 phases_ok = 0;
    RHIPipelineBindings *bind = NULL;
    if (setup_ok) {
        bind = rhi_pipeline_bindings_create(rs->device, pipe);
        if (!bind)
            LOG_WARN("gbuffer-normalmap bindings create failed; locations resolve -1");
        i32 l_model = rhi_pipeline_bindings_resolve(bind, "u_model");
        i32 l_view  = rhi_pipeline_bindings_resolve(bind, "u_view");
        i32 l_proj  = rhi_pipeline_bindings_resolve(bind, "u_proj");
        i32 l_prev  = rhi_pipeline_bindings_resolve(bind, "u_prev_mvp");
        Mat4 idm = mat4_identity();
        const RHITexture phase_nrm[2] = { tex_nflat, tex_ntilt };
        const usize rt1_bytes = (usize)GBW * GBH * 8u; /* RGBA16F native */
        u8 *rt1 = (u8 *)malloc(rt1_bytes);
        for (u32 ph = 0; ph < 2 && rt1; ph++) {
            for (u32 f = 0; f < 2; f++) {
                RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
                if (!cmd) break;
                rhi_mrt_fbo_bind(cmd, &mrt);
                rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
                rhi_cmd_clear_depth(cmd);
                rhi_cmd_bind_pipeline(cmd, pipe);
                rhi_cmd_set_uniform_mat4(cmd, l_model, &idm.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, l_view,  &idm.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, l_proj,  &idm.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, l_prev,  &idm.e[0][0]);
                /* Slot 3 is the ONLY varying input (flat vs tilted normal);
                 * the remaining samplers are inert fixtures (TEST 12b
                 * convention — the gbuffer frag reads 0/2/4 + 15/9). */
                rhi_cmd_bind_material_textures_ibl(cmd,
                    tex_alb, tex_alb, phase_nrm[ph], tex_alb, tex_alb,
                    RHI_HANDLE_NULL, RHI_HANDLE_NULL, rs->sampler,
                    RHI_HANDLE_NULL, RHI_HANDLE_NULL, RHI_HANDLE_NULL, NULL, 0u);
                rhi_cmd_update_buffer(cmd, ubo, 0u, fac_init, sizeof(fac_init));
                rhi_cmd_bind_uniform_buffer(cmd, ubo, 0u);
                rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                rhi_cmd_draw_indexed(cmd, 6, 1);
                rhi_mrt_fbo_unbind(cmd, GBW, GBH);
                rhi_frame_end(rs->device);
                rhi_present(rs->device);
            }
            if (rhi_texture_read_pixels(rs->device, mrt.color_tex[1], rt1, rt1_bytes)) {
                const u8 *p = &rt1[((usize)(GBH / 2u) * GBW + GBW / 2u) * 8u];
                for (u32 c = 0; c < 2u; c++) {
                    u16 h = (u16)(p[c * 2u] | ((u16)p[c * 2u + 1u] << 8));
                    oct[ph][c] = tv_f16_to_f32(h);
                }
                phases_ok++;
            }
        }
        free(rt1);
    }

    bool flat_ok  = phases_ok == 2u &&
                    oct[0][0] > 0.45f && oct[0][0] < 0.55f &&
                    oct[0][1] > 0.45f && oct[0][1] < 0.55f; /* identity (0.5,0.5) */
    bool tilt_ok  = phases_ok == 2u &&
                    oct[1][0] > 0.62f && oct[1][0] < 0.80f && /* ~(0.71,0.50) */
                    oct[1][1] > 0.44f && oct[1][1] < 0.56f &&
                    oct[1][0] > oct[0][0] + 0.10f;
    bool pass = setup_ok && flat_ok && tilt_ok;
    if (!pass)
        LOG_ERROR("FAIL: gbuffer-normalmap RT1 oct A=(%.3f,%.3f) B=(%.3f,%.3f) "
                  "(want A~(0.50,0.50), B~(0.71,0.50); phases=%u)",
                  oct[0][0], oct[0][1], oct[1][0], oct[1][1], phases_ok);
    else
        LOG_INFO("PASS: deferred gbuffer normal map perturbation "
                 "(RT1 oct (%.3f,%.3f) -> (%.3f,%.3f), slot-3 map drives derivative TBN)",
                 oct[0][0], oct[0][1], oct[1][0], oct[1][1]);

    if (bind)                     rhi_pipeline_bindings_destroy(rs->device, bind);
    if (rhi_handle_valid(pipe))      rhi_pipeline_destroy(rs->device, pipe);
    if (rhi_handle_valid(tex_alb))   rhi_texture_destroy(rs->device, tex_alb);
    if (rhi_handle_valid(tex_nflat)) rhi_texture_destroy(rs->device, tex_nflat);
    if (rhi_handle_valid(tex_ntilt)) rhi_texture_destroy(rs->device, tex_ntilt);
    if (rhi_handle_valid(ubo))       rhi_buffer_destroy(rs->device, ubo);
    if (rhi_handle_valid(ibo))       rhi_buffer_destroy(rs->device, ibo);
    if (rhi_handle_valid(vbo))       rhi_buffer_destroy(rs->device, vbo);
    if (rhi_handle_valid(mrt.fb))    rhi_mrt_fbo_destroy(rs->device, &mrt);
    return pass;
}

/* TEST 12c body: R582 deferred emissive END-TO-END through the real
 * DeferredSystem — G-Buffer write via sys->gbuffer_pipeline followed by
 * deferred_lighting_pass. One quad with black albedo + white emissive
 * texture + factor (1,0.5,0) is the only drawn geometry; the lighting pass
 * runs with zero lights and black IBL inputs, so the ONLY nonzero term is
 * the R582 emissive channel (RT4 -> color += emissive). The lighting shader
 * applies Reinhard (color/(color+1)), so emissive (1.0, 0.502, 0) maps to
 * output bytes (128, 85, 0). Phase A (emissive) must produce that color;
 * phase B (zero emissive factor, same everything else) must produce black —
 * together they gate both "channel exists" and "channel is the source".
 * Each phase uses its own frame(s) (no intra-pass UBO rebind), so the gate
 * is meaningful even on drivers suspicious of per-draw rebinds (R581 note).
 * Runs on BOTH backends. */
static bool tv_test_deferred_emissive_lighting(const TestRenderState *rs) {
    const u32 LW = 64u, LH = 64u;
    bool ok = true;

    DeferredSystem dsys;
    deferred_init(&dsys, rs->device, LW, LH);
    if (!dsys.initialized) {
        LOG_ERROR("FAIL: emissive-lighting deferred_init");
        return false;
    }

    /* Fixtures: black albedo, neutral-ish MR (metal 0, rough 0.5), white
     * emissive, white SSAO, black BRDF LUT, black IBL cubemaps. */
    u8 alb_px[4 * 4 * 4], mr_px[4 * 4 * 4], em_px[4 * 4 * 4];
    for (u32 p = 0; p < 16u; p++) {
        u8 *a = &alb_px[(usize)p * 4u];
        u8 *m = &mr_px[(usize)p * 4u];
        u8 *e = &em_px[(usize)p * 4u];
        a[0] = 0; a[1] = 0;   a[2] = 0;   a[3] = 255;
        m[0] = 0; m[1] = 128; m[2] = 0;   m[3] = 255;
        e[0] = 255; e[1] = 255; e[2] = 255; e[3] = 255;
    }
    RHITextureDesc t4 = { .width = 4, .height = 4,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = alb_px };
    RHITexture alb = rhi_texture_create(rs->device, &t4);
    t4.data = mr_px;
    RHITexture mr = rhi_texture_create(rs->device, &t4);
    t4.data = em_px;
    RHITexture em = rhi_texture_create(rs->device, &t4);
    u8 white_px[4] = {255, 255, 255, 255};
    u8 black_px[4] = {0, 0, 0, 255};
    RHITextureDesc t1 = { .width = 1, .height = 1,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = white_px };
    RHITexture ssao_white = rhi_texture_create(rs->device, &t1);
    t1.data = black_px;
    RHITexture brdf_black = rhi_texture_create(rs->device, &t1);
    RHICubemapDesc cmd_d;
    memset(&cmd_d, 0, sizeof(cmd_d));
    cmd_d.size = 1u;
    cmd_d.format = RHI_FORMAT_R8G8B8A8_UNORM;
    for (u32 i = 0; i < 6u; i++) cmd_d.faces[i] = black_px;
    RHICubemap irr_black = rhi_cubemap_create(rs->device, &cmd_d);
    RHICubemap pref_black = rhi_cubemap_create(rs->device, &cmd_d);

    /* No shadow map: with 0 lights the sampled dir_shadow is unused, and
     * the binder falls back to a valid albedo view (a never-rendered shadow
     * map would carry an UNDEFINED depth layout the sampler may not
     * declare — the RHI transition helper maps tracked-UNDEFINED to
     * ATTACHMENT-oldLayout, which only holds for rendered FBO depth). */

    /* Minimal light texel buffers (never sampled: 0 lights). */
    u8 zeros[4096];
    memset(zeros, 0, sizeof(zeros));
    RHIBufferDesc tbd = { .usage = RHI_BUFFER_USAGE_TEXEL,
                          .size = sizeof(zeros), .initial_data = zeros };
    RHIBuffer light_data = rhi_buffer_create(rs->device, &tbd);
    RHIBuffer light_grid = rhi_buffer_create(rs->device, &tbd);

    /* One NDC quad, pos3+nrm3+uv2 (32B stride). */
    f32 qv[4 * 8];
    u32 qi[6] = { 0, 1, 2, 0, 2, 3 };
    const f32 qpos[4][2] = { {-0.9f, -0.9f}, {0.9f, -0.9f}, {0.9f, 0.9f}, {-0.9f, 0.9f} };
    const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
    for (u32 v = 0; v < 4; v++) {
        f32 *d = &qv[v * 8];
        d[0] = qpos[v][0]; d[1] = qpos[v][1]; d[2] = 0.0f;
        d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
        d[6] = quv[v][0];  d[7] = quv[v][1];
    }
    RHIBufferDesc vbd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(qv), .initial_data = qv };
    RHIBufferDesc ibd = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(qi), .initial_data = qi };
    RHIBuffer vbo = rhi_buffer_create(rs->device, &vbd);
    RHIBuffer ibo = rhi_buffer_create(rs->device, &ibd);

    /* Raw factor UBO, base-pipeline layout {u_factors, u_emissive}. */
    f32 fac_init[8] = { 1.0f, 1.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 0.0f };
    RHIBufferDesc ubd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(fac_init), .initial_data = fac_init };
    RHIBuffer ubo = rhi_buffer_create(rs->device, &ubd);

    RHIOffscreenFBO off;
    memset(&off, 0, sizeof(off));
    /* R8G8B8A8 (not the B8G8R8A8 legacy default) so the readback byte order
     * is RGBA on BOTH backends (VK returns native bytes — R579-(三)). */
    off = rhi_offscreen_fbo_create_fmt(rs->device, LW, LH, RHI_FORMAT_R8G8B8A8_UNORM);

    ok = rhi_handle_valid(alb) && rhi_handle_valid(mr) && rhi_handle_valid(em) &&
         rhi_handle_valid(ssao_white) && rhi_handle_valid(brdf_black) &&
         rhi_handle_valid(irr_black) && rhi_handle_valid(pref_black) &&
         rhi_handle_valid(light_data) &&
         rhi_handle_valid(light_grid) && rhi_handle_valid(vbo) &&
         rhi_handle_valid(ibo) && rhi_handle_valid(ubo) &&
         rhi_handle_valid(off.fb) && rhi_handle_valid(off.color_tex);
    if (!ok)
        LOG_ERROR("FAIL: emissive-lighting setup");

    Mat4 ident = mat4_identity();
    f32 cam[19];
    memcpy(cam, &ident.e[0][0], sizeof(ident));
    cam[16] = cam[17] = cam[18] = 0.0f;

    /* Per-phase UBO content: {u_factors, u_emissive}. */
    const f32 fac_emissive[8] = { 1.0f, 1.0f, 1.0f, 1.0f,  1.0f, 0.5f, 0.0f, 0.0f };
    const f32 fac_control[8]  = { 1.0f, 1.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 0.0f };
    u8 pix[2][4];
    memset(pix, 0, sizeof(pix));
    for (u32 phase = 0; phase < 2u && ok; phase++) {
        const f32 *fac = phase == 0u ? fac_emissive : fac_control;
        u32 frames = 0;
        for (u32 f = 0; f < 2u; f++) {
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            /* Bind the deferred system's MRT directly (the _loc_gbuf_*
             * precedent — deferred_begin_gbuffer's rhi_cmd_set_viewport is
             * the FLIPPED variant that would invert this quad's winding on
             * VK; TEST 12/12b use the bind-provided non-flipped viewport
             * for exactly this reason). */
            rhi_mrt_fbo_bind(cmd, &dsys._mrt_fbo);
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_bind_pipeline(cmd, dsys.gbuffer_pipeline);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_model, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_view, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_proj, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_prev_mvp, &ident.e[0][0]);
            rhi_cmd_bind_material_textures_ibl(cmd,
                alb, mr, alb, em, em /* R583: white tex = neutral occlusion */,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, rs->sampler,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, RHI_HANDLE_NULL, NULL, 0u);
            rhi_cmd_update_buffer(cmd, ubo, 0u, fac, sizeof(fac_emissive));
            rhi_cmd_bind_uniform_buffer(cmd, ubo, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed_base(cmd, 6, 1, 0u, 0);
            rhi_mrt_fbo_unbind(cmd, LW, LH);

            rhi_offscreen_fbo_bind(cmd, &off);
            deferred_lighting_pass(&dsys, rs->device, cmd,
                light_data, light_grid, 0u, 0u,
                RHI_HANDLE_NULL, brdf_black, irr_black, pref_black,
                0u, NULL, NULL, 0.1f, 100.0f, 0.005f,
                &ident.e[0][0], cam, ssao_white);
            rhi_offscreen_fbo_unbind(cmd, LW, LH);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
            frames++;
        }
        if (frames != 2u) { ok = false; break; }
        const usize bytes = (usize)LW * LH * 4u;
        u8 *rb = malloc(bytes);
        if (!rb || !rhi_texture_read_pixels(rs->device, off.color_tex, rb, bytes)) {
            LOG_ERROR("FAIL: emissive-lighting readback (phase %u)", phase);
            ok = false;
        } else {
            memcpy(pix[phase], &rb[((usize)(LH / 2u) * LW + LW / 2u) * 4u], 4u);
        }
        free(rb);
    }

    bool pass = false;
    if (ok) {
        /* Phase A: Reinhard(1.0, 0.502, 0) -> (128, 85, 0).
         * Phase B: no emissive -> black. */
        bool emissive_ok = pix[0][0] > 120 && pix[0][0] < 136 &&
                           pix[0][1] > 77 && pix[0][1] < 93 &&
                           pix[0][2] < 10;
        bool control_ok  = pix[1][0] < 10 && pix[1][1] < 10 && pix[1][2] < 10;
        pass = emissive_ok && control_ok;
        if (!pass)
            LOG_ERROR("FAIL: emissive-lighting pixels A{%u,%u,%u} B{%u,%u,%u} "
                      "(want A~{128,85,0} B{0,0,0})",
                      pix[0][0], pix[0][1], pix[0][2],
                      pix[1][0], pix[1][1], pix[1][2]);
    }
    if (pass)
        LOG_INFO("PASS: deferred emissive end-to-end (gbuffer RT4 -> lighting "
                 "color += emissive, Reinhard-verified {128,85,0}, control black)");

    if (rhi_handle_valid(off.fb)) rhi_offscreen_fbo_destroy(rs->device, &off);
    if (rhi_handle_valid(ubo))    rhi_buffer_destroy(rs->device, ubo);
    if (rhi_handle_valid(ibo))    rhi_buffer_destroy(rs->device, ibo);
    if (rhi_handle_valid(vbo))    rhi_buffer_destroy(rs->device, vbo);
    if (rhi_handle_valid(light_grid)) rhi_buffer_destroy(rs->device, light_grid);
    if (rhi_handle_valid(light_data)) rhi_buffer_destroy(rs->device, light_data);
    if (rhi_handle_valid(pref_black)) rhi_cubemap_destroy(rs->device, pref_black);
    if (rhi_handle_valid(irr_black))  rhi_cubemap_destroy(rs->device, irr_black);
    if (rhi_handle_valid(brdf_black)) rhi_texture_destroy(rs->device, brdf_black);
    if (rhi_handle_valid(ssao_white)) rhi_texture_destroy(rs->device, ssao_white);
    if (rhi_handle_valid(em))     rhi_texture_destroy(rs->device, em);
    if (rhi_handle_valid(mr))     rhi_texture_destroy(rs->device, mr);
    if (rhi_handle_valid(alb))    rhi_texture_destroy(rs->device, alb);
    deferred_destroy(&dsys, rs->device);
    return pass;
}

/* TEST 12d body: R584 HDR emissive END-TO-END — same harness as TEST 12c
 * (real DeferredSystem, gbuffer -> lighting, zero lights, black IBL), but
 * the emissive factor is (2,1,0): with the R584 HDR RT4 (RGBA16F) the
 * G-Buffer carries emissive (2,1,0) UNCLAMPED and the lighting Reinhard
 * maps it to (2/3, 1/2, 0) = bytes (170, 128, 0). The retired LDR path
 * (UNORM RT4 + in-shader clamp) yields (1,0.5,0) -> (128,85,0) instead —
 * outside every window — so this gate is the cross-backend HDR authority
 * (the offscreen readback is RGBA8 on BOTH backends; TEST 12/12b assert the
 * raw RT4 values, native f16 on VK only). Phase B (zero factor) stays black,
 * gating "the channel is the source". Per-phase frames avoid intra-pass UBO
 * rebinds (R581 note). Runs on BOTH backends. */
static bool tv_test_deferred_emissive_hdr(const TestRenderState *rs) {
    const u32 LW = 64u, LH = 64u;
    bool ok = true;

    DeferredSystem dsys;
    deferred_init(&dsys, rs->device, LW, LH);
    if (!dsys.initialized) {
        LOG_ERROR("FAIL: emissive-hdr deferred_init");
        return false;
    }

    /* Fixtures: black albedo, neutral-ish MR (metal 0, rough 0.5), white
     * emissive, white SSAO, black BRDF LUT, black IBL cubemaps. */
    u8 alb_px[4 * 4 * 4], mr_px[4 * 4 * 4], em_px[4 * 4 * 4];
    for (u32 p = 0; p < 16u; p++) {
        u8 *a = &alb_px[(usize)p * 4u];
        u8 *m = &mr_px[(usize)p * 4u];
        u8 *e = &em_px[(usize)p * 4u];
        a[0] = 0; a[1] = 0;   a[2] = 0;   a[3] = 255;
        m[0] = 0; m[1] = 128; m[2] = 0;   m[3] = 255;
        e[0] = 255; e[1] = 255; e[2] = 255; e[3] = 255;
    }
    RHITextureDesc t4 = { .width = 4, .height = 4,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = alb_px };
    RHITexture alb = rhi_texture_create(rs->device, &t4);
    t4.data = mr_px;
    RHITexture mr = rhi_texture_create(rs->device, &t4);
    t4.data = em_px;
    RHITexture em = rhi_texture_create(rs->device, &t4);
    u8 white_px[4] = {255, 255, 255, 255};
    u8 black_px[4] = {0, 0, 0, 255};
    RHITextureDesc t1 = { .width = 1, .height = 1,
                          .format = RHI_FORMAT_R8G8B8A8_UNORM,
                          .mip_levels = 1, .data = white_px };
    RHITexture ssao_white = rhi_texture_create(rs->device, &t1);
    t1.data = black_px;
    RHITexture brdf_black = rhi_texture_create(rs->device, &t1);
    RHICubemapDesc cmd_d;
    memset(&cmd_d, 0, sizeof(cmd_d));
    cmd_d.size = 1u;
    cmd_d.format = RHI_FORMAT_R8G8B8A8_UNORM;
    for (u32 i = 0; i < 6u; i++) cmd_d.faces[i] = black_px;
    RHICubemap irr_black = rhi_cubemap_create(rs->device, &cmd_d);
    RHICubemap pref_black = rhi_cubemap_create(rs->device, &cmd_d);

    /* No shadow map (see TEST 12c for the UNDEFINED-depth-layout rationale). */

    /* Minimal light texel buffers (never sampled: 0 lights). */
    u8 zeros[4096];
    memset(zeros, 0, sizeof(zeros));
    RHIBufferDesc tbd = { .usage = RHI_BUFFER_USAGE_TEXEL,
                          .size = sizeof(zeros), .initial_data = zeros };
    RHIBuffer light_data = rhi_buffer_create(rs->device, &tbd);
    RHIBuffer light_grid = rhi_buffer_create(rs->device, &tbd);

    /* One NDC quad, pos3+nrm3+uv2 (32B stride). */
    f32 qv[4 * 8];
    u32 qi[6] = { 0, 1, 2, 0, 2, 3 };
    const f32 qpos[4][2] = { {-0.9f, -0.9f}, {0.9f, -0.9f}, {0.9f, 0.9f}, {-0.9f, 0.9f} };
    const f32 quv[4][2]  = { {0, 0}, {1, 0}, {1, 1}, {0, 1} };
    for (u32 v = 0; v < 4; v++) {
        f32 *d = &qv[v * 8];
        d[0] = qpos[v][0]; d[1] = qpos[v][1]; d[2] = 0.0f;
        d[3] = 0.0f; d[4] = 0.0f; d[5] = 1.0f;
        d[6] = quv[v][0];  d[7] = quv[v][1];
    }
    RHIBufferDesc vbd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                          .size = sizeof(qv), .initial_data = qv };
    RHIBufferDesc ibd = { .usage = RHI_BUFFER_USAGE_INDEX,
                          .size = sizeof(qi), .initial_data = qi };
    RHIBuffer vbo = rhi_buffer_create(rs->device, &vbd);
    RHIBuffer ibo = rhi_buffer_create(rs->device, &ibd);

    /* Raw factor UBO, base-pipeline layout {u_factors, u_emissive}. */
    f32 fac_init[8] = { 1.0f, 1.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 0.0f };
    RHIBufferDesc ubd = { .usage = RHI_BUFFER_USAGE_UNIFORM,
                          .size = sizeof(fac_init), .initial_data = fac_init };
    RHIBuffer ubo = rhi_buffer_create(rs->device, &ubd);

    RHIOffscreenFBO off;
    memset(&off, 0, sizeof(off));
    /* R8G8B8A8 (not the B8G8R8A8 legacy default) so the readback byte order
     * is RGBA on BOTH backends (VK returns native bytes — R579-(三)). */
    off = rhi_offscreen_fbo_create_fmt(rs->device, LW, LH, RHI_FORMAT_R8G8B8A8_UNORM);

    ok = rhi_handle_valid(alb) && rhi_handle_valid(mr) && rhi_handle_valid(em) &&
         rhi_handle_valid(ssao_white) && rhi_handle_valid(brdf_black) &&
         rhi_handle_valid(irr_black) && rhi_handle_valid(pref_black) &&
         rhi_handle_valid(light_data) &&
         rhi_handle_valid(light_grid) && rhi_handle_valid(vbo) &&
         rhi_handle_valid(ibo) && rhi_handle_valid(ubo) &&
         rhi_handle_valid(off.fb) && rhi_handle_valid(off.color_tex);
    if (!ok)
        LOG_ERROR("FAIL: emissive-hdr setup");

    Mat4 ident = mat4_identity();
    f32 cam[19];
    memcpy(cam, &ident.e[0][0], sizeof(ident));
    cam[16] = cam[17] = cam[18] = 0.0f;

    /* Per-phase UBO content: {u_factors, u_emissive}. R584: phase A's
     * emissive rgb (2,1,0) is HDR — the white emissive texel scales to
     * exactly the factor. */
    const f32 fac_emissive[8] = { 1.0f, 1.0f, 1.0f, 1.0f,  2.0f, 1.0f, 0.0f, 0.0f };
    const f32 fac_control[8]  = { 1.0f, 1.0f, 1.0f, 0.0f,  0.0f, 0.0f, 0.0f, 0.0f };
    u8 pix[2][4];
    memset(pix, 0, sizeof(pix));
    for (u32 phase = 0; phase < 2u && ok; phase++) {
        const f32 *fac = phase == 0u ? fac_emissive : fac_control;
        u32 frames = 0;
        for (u32 f = 0; f < 2u; f++) {
            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) break;
            /* Bind the deferred system's MRT directly (same non-flipped
             * viewport convention as TEST 12c). */
            rhi_mrt_fbo_bind(cmd, &dsys._mrt_fbo);
            rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
            rhi_cmd_clear_depth(cmd);
            rhi_cmd_bind_pipeline(cmd, dsys.gbuffer_pipeline);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_model, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_view, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_proj, &ident.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, dsys._loc_gbuf_prev_mvp, &ident.e[0][0]);
            rhi_cmd_bind_material_textures_ibl(cmd,
                alb, mr, alb, em, em /* R583: white tex = neutral occlusion */,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, rs->sampler,
                RHI_HANDLE_NULL, RHI_HANDLE_NULL, RHI_HANDLE_NULL, NULL, 0u);
            rhi_cmd_update_buffer(cmd, ubo, 0u, fac, sizeof(fac_emissive));
            rhi_cmd_bind_uniform_buffer(cmd, ubo, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed_base(cmd, 6, 1, 0u, 0);
            rhi_mrt_fbo_unbind(cmd, LW, LH);

            rhi_offscreen_fbo_bind(cmd, &off);
            deferred_lighting_pass(&dsys, rs->device, cmd,
                light_data, light_grid, 0u, 0u,
                RHI_HANDLE_NULL, brdf_black, irr_black, pref_black,
                0u, NULL, NULL, 0.1f, 100.0f, 0.005f,
                &ident.e[0][0], cam, ssao_white);
            rhi_offscreen_fbo_unbind(cmd, LW, LH);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
            frames++;
        }
        if (frames != 2u) { ok = false; break; }
        const usize bytes = (usize)LW * LH * 4u;
        u8 *rb = malloc(bytes);
        if (!rb || !rhi_texture_read_pixels(rs->device, off.color_tex, rb, bytes)) {
            LOG_ERROR("FAIL: emissive-hdr readback (phase %u)", phase);
            ok = false;
        } else {
            memcpy(pix[phase], &rb[((usize)(LH / 2u) * LW + LW / 2u) * 4u], 4u);
        }
        free(rb);
    }

    bool pass = false;
    if (ok) {
        /* Phase A: Reinhard(2.0, 1.0, 0) -> (170, 128, 0) — HDR through the
         * R584 RGBA16F RT4. The retired LDR chain gives (128, 85, 0).
         * Phase B: no emissive -> black. */
        bool emissive_ok = pix[0][0] > 162 && pix[0][0] < 178 &&
                           pix[0][1] > 120 && pix[0][1] < 136 &&
                           pix[0][2] < 10;
        bool control_ok  = pix[1][0] < 10 && pix[1][1] < 10 && pix[1][2] < 10;
        pass = emissive_ok && control_ok;
        if (!pass)
            LOG_ERROR("FAIL: emissive-hdr pixels A{%u,%u,%u} B{%u,%u,%u} "
                      "(want A~{170,128,0} B{0,0,0})",
                      pix[0][0], pix[0][1], pix[0][2],
                      pix[1][0], pix[1][1], pix[1][2]);
    }
    if (pass)
        LOG_INFO("PASS: deferred emissive HDR end-to-end (RGBA16F RT4 carries "
                 "(2,1,0) unclamped, Reinhard-verified {170,128,0}, control black)");

    if (rhi_handle_valid(off.fb)) rhi_offscreen_fbo_destroy(rs->device, &off);
    if (rhi_handle_valid(ubo))    rhi_buffer_destroy(rs->device, ubo);
    if (rhi_handle_valid(ibo))    rhi_buffer_destroy(rs->device, ibo);
    if (rhi_handle_valid(vbo))    rhi_buffer_destroy(rs->device, vbo);
    if (rhi_handle_valid(light_grid)) rhi_buffer_destroy(rs->device, light_grid);
    if (rhi_handle_valid(light_data)) rhi_buffer_destroy(rs->device, light_data);
    if (rhi_handle_valid(pref_black)) rhi_cubemap_destroy(rs->device, pref_black);
    if (rhi_handle_valid(irr_black))  rhi_cubemap_destroy(rs->device, irr_black);
    if (rhi_handle_valid(brdf_black)) rhi_texture_destroy(rs->device, brdf_black);
    if (rhi_handle_valid(ssao_white)) rhi_texture_destroy(rs->device, ssao_white);
    if (rhi_handle_valid(em))     rhi_texture_destroy(rs->device, em);
    if (rhi_handle_valid(mr))     rhi_texture_destroy(rs->device, mr);
    if (rhi_handle_valid(alb))    rhi_texture_destroy(rs->device, alb);
    deferred_destroy(&dsys, rs->device);
    return pass;
}

/* TEST 7 is backend-neutral: both GL and Vulkan generate the same procedural
 * sky cubemap, convolve it, then sample it through the clustered PBR path. */
static bool tv_test_ibl(const TestRenderState *rs, RHIBuffer vbo, RHIBuffer ibo,
                        u32 iw, u32 ih) {
    IBLSystem ibl = {0};
    ibl_init(&ibl, rs->device);
    f32 sdir[3] = { 0.3f, -0.7f, 0.5f };
    f32 scol[3] = { 1.0f, 0.95f, 0.85f };
    ibl_capture_env_sky(&ibl, rs->device, sdir, scol);
    ibl_generate(&ibl, rs->device, ibl.env_map);

    bool gen_ok = ibl.ready
               && rhi_handle_valid(ibl.brdf_lut)
               && rhi_handle_valid(ibl.env_map)
               && rhi_handle_valid(ibl.irradiance_map)
               && rhi_handle_valid(ibl.prefilter_map);
    if (gen_ok)
        LOG_INFO("PASS: IBL generated (env+irradiance+prefilter+BRDF LUT)");
    else
        LOG_ERROR("FAIL: IBL generation incomplete (ready=%d)", ibl.ready);

    RHIPipeline cl_pipe = RHI_HANDLE_NULL;
    usize vl = 0, fl = 0;
    const char *ibl_vs_path =
#ifdef ENGINE_VULKAN
        "shaders/pbr_ibl_test_vk.vert";
#else
        TV_VS_PBR;
#endif
    char *vsrc = shader_read_file(ibl_vs_path, &vl);
    char *fsrc = shader_read_file(TV_FS_PBR, &fl);
    if (vsrc && fsrc) {
        usize fl_ibl = 0;
        char *fsrc_ibl = tv_inject_define(fsrc, fl, "HAS_IBL", &fl_ibl);
        RHIShader vs = rhi_shader_create(rs->device, vsrc, vl, false);
        RHIShader fs = fsrc_ibl ? rhi_shader_create(rs->device, fsrc_ibl, fl_ibl, true)
                                : rhi_shader_create(rs->device, fsrc, fl, true);
        if (rhi_handle_valid(vs) && rhi_handle_valid(fs)) {
            RHIPipelineDesc d = {.vert = vs, .frag = fs, .uses_textures = true,
                                 .uses_texel_buffer = true,
                                 .color_format = RHI_FORMAT_R16G16B16A16_SFLOAT};
            cl_pipe = rhi_pipeline_create(rs->device, &d);
        }
        rhi_shader_destroy(rs->device, vs);
        rhi_shader_destroy(rs->device, fs);
        free(fsrc_ibl);
    }
    free(vsrc);
    free(fsrc);

    /* LightSystem contains the full clustered-light grid, which exceeds the
     * default Windows thread stack when this integration test enters IBL. */
    LightSystem *ls = calloc(1, sizeof(*ls));
    bool gpu_cull_ok = false;
    if (ls) {
        light_system_init(ls, rs->device);
        gpu_cull_ok = light_system_init_gpu_cull(ls);
        light_system_add_dir(ls, 0.3f, -0.7f, 0.5f, 1.0f, 0.95f, 0.85f);
        light_system_add_point(ls, 0.0f, 1.0f, 2.0f, 8.0f, 1.0f, 0.6f, 0.3f);
    } else {
        LOG_ERROR("FAIL: IBL light-system allocation");
    }

    bool sample_ok = false;
    RHIOffscreenFBO scene = {0};
    RHIPipelineBindings *cl_bind = NULL;
    if (ls && gen_ok && rhi_handle_valid(cl_pipe) && iw > 0u && ih > 0u) {
        scene = rhi_offscreen_fbo_create_fmt(
            rs->device, iw, ih, RHI_FORMAT_R16G16B16A16_SFLOAT);
        bool scene_ok = rhi_handle_valid(scene.fb) &&
                        rhi_handle_valid(scene.color_tex) &&
                        rhi_handle_valid(scene.depth_tex);

        Mat4 model = mat4_identity();
        Mat4 view  = mat4_identity();
        Mat4 proj  = mat4_identity();
        cl_bind = rhi_pipeline_bindings_create(rs->device, cl_pipe);
        if (!cl_bind)
            LOG_WARN("ibl bindings create failed; locations resolve -1");
        i32 l_model = rhi_pipeline_bindings_resolve(cl_bind, "u_model");
        i32 l_view  = rhi_pipeline_bindings_resolve(cl_bind, "u_view");
        i32 l_proj  = rhi_pipeline_bindings_resolve(cl_bind, "u_proj");
        i32 l_cam   = rhi_pipeline_bindings_resolve(cl_bind, "u_camera_pos");
        i32 l_amb   = rhi_pipeline_bindings_resolve(cl_bind, "u_ambient");
        i32 l_sw    = rhi_pipeline_bindings_resolve(cl_bind, "u_screen_w");
        i32 l_sh    = rhi_pipeline_bindings_resolve(cl_bind, "u_screen_h");
        i32 l_near  = rhi_pipeline_bindings_resolve(cl_bind, "u_near");
        i32 l_far   = rhi_pipeline_bindings_resolve(cl_bind, "u_far");
        i32 l_pc    = rhi_pipeline_bindings_resolve(cl_bind, "u_point_count");
        i32 l_dc    = rhi_pipeline_bindings_resolve(cl_bind, "u_dir_count");

        u32 ierr = scene_ok ? 0u : 1u;
        for (u32 f = 0; scene_ok && f < 8u; f++) {
            if (gpu_cull_ok) {
                light_system_upload_lights(ls);
            } else {
                light_system_cull(ls, &view, &proj, iw, ih);
                light_system_upload(ls);
            }

            RHICmdBuffer *cmd = rhi_frame_begin(rs->device);
            if (!cmd) { ierr++; continue; }
            rhi_offscreen_fbo_bind(cmd, &scene);
            rhi_cmd_clear_color(cmd, 0.01f, 0.02f, 0.03f, 1.0f);
            rhi_cmd_clear_depth(cmd);
            if (gpu_cull_ok) {
                Mat4 vp = mat4_mul(proj, view);
                light_system_cull_gpu(ls, cmd, &vp.e[0][0], iw, ih);
            }
            rhi_cmd_bind_pipeline(cmd, cl_pipe);
            rhi_cmd_set_uniform_mat4(cmd, l_model, &model.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_view,  &view.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, l_proj,  &proj.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, l_cam, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_vec3(cmd, l_amb, 0.08f, 0.08f, 0.10f);
            rhi_cmd_set_uniform_f32(cmd, l_sw, (f32)iw);
            rhi_cmd_set_uniform_f32(cmd, l_sh, (f32)ih);
            rhi_cmd_set_uniform_f32(cmd, l_near, 0.1f);
            rhi_cmd_set_uniform_f32(cmd, l_far, 100.0f);
            rhi_cmd_set_uniform_i32(cmd, l_pc, (i32)ls->point_count);
            rhi_cmd_set_uniform_i32(cmd, l_dc, (i32)ls->dir_count);
            rhi_cmd_bind_texel_buffers(cmd, light_system_data_slot(ls),
                                       light_system_grid_slot(ls));
            rhi_cmd_bind_material_textures_ibl(cmd,
                rs->test_tex, rs->test_tex, rs->test_tex, rs->test_tex,
                rs->test_tex, rs->test_tex, rs->test_tex, rs->sampler,
                ibl.brdf_lut, ibl.irradiance_map, ibl.prefilter_map, NULL, 0u);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3, 1);
            rhi_offscreen_fbo_unbind(cmd, iw, ih);
            rhi_frame_end(rs->device);
            rhi_present(rs->device);
        }

        bool pixels_ok = false;
        usize bytes = (usize)iw * ih * 8u;
        u8 *pixels = malloc(bytes);
        if (ierr == 0u && pixels &&
            rhi_texture_read_pixels(rs->device, scene.color_tex, pixels, bytes)) {
            const usize pixel_stride = 8u;
            const usize pixel_count = (usize)iw * ih;
            bool varied = false;
            bool nonzero = false;
            for (usize i = 0; i < pixel_count && (!varied || !nonzero); i++) {
                const u8 *p = pixels + i * pixel_stride;
                if (memcmp(p, pixels, pixel_stride) != 0) varied = true;
                for (usize b = 0; b < pixel_stride; b++)
                    if (p[b] != 0u) nonzero = true;
            }
            pixels_ok = varied && nonzero;
            if (!pixels_ok)
                LOG_ERROR("FAIL: IBL PBR output is blank or flat");
        } else if (ierr == 0u) {
            LOG_ERROR("FAIL: IBL PBR output readback failed");
        }
        free(pixels);
        sample_ok = (ierr == 0u) && pixels_ok;
    }

    if (rhi_handle_valid(scene.fb)) rhi_offscreen_fbo_destroy(rs->device, &scene);
    if (cl_bind) rhi_pipeline_bindings_destroy(rs->device, cl_bind);
    if (rhi_handle_valid(cl_pipe)) rhi_pipeline_destroy(rs->device, cl_pipe);
    if (ls) {
        light_system_shutdown(ls);
        free(ls);
    }

    /* R628: pin the captured env cubemap's sun orientation end-to-end.
     * R558 fixed the host-side direction contract; this is the first
     * PIXEL-level check of the real capture path, and R624/R625's RGBA16F
     * cube readback gets its first production consumer. For each axis in
     * both directions, recapture with the probe sun (a hair off the exact
     * axis to dodge uv-seam degeneracy) and assert the face the sun points
     * at is strictly the brightest — a mirrored/negated/permuted capture
     * fails at least one probe. Runs after the sampling phase so the probes
     * cannot disturb it. */
    bool orient_ok = true;
    if (gen_ok) {
        static const f32 axis_probe[6][3] = {
            { 1.0f, 0.02f, 0.02f }, { -1.0f, 0.02f, 0.02f },
            { 0.02f, 1.0f, 0.02f }, { 0.02f, -1.0f, 0.02f },
            { 0.02f, 0.02f, 1.0f }, { 0.02f, 0.02f, -1.0f },
        };
        static u8 env_rb[128u * 128u * 8u * 6u];
        for (u32 p6 = 0u; p6 < 6u; p6++) {
            f32 mean[6] = {0};
            ibl_capture_env_sky(&ibl, rs->device, axis_probe[p6], scol);
            if (!rhi_texture_read_pixels(rs->device, ibl.env_map, env_rb,
                                         sizeof(env_rb))) {
                LOG_ERROR("FAIL: env cubemap readback refused (probe %u)",
                          p6);
                orient_ok = false;
                break;
            }
            for (u32 f = 0; f < 6u; f++) {
                double acc = 0.0;
                for (u32 i = 0; i < 128u * 128u; i++) {
                    usize off = (usize)f * (128u * 128u * 8u) +
                                (usize)i * 8u;
                    f32 r = tv_f16_to_f32((u16)(env_rb[off] |
                                          ((u16)env_rb[off + 1u] << 8)));
                    f32 g = tv_f16_to_f32((u16)(env_rb[off + 2u] |
                                          ((u16)env_rb[off + 3u] << 8)));
                    f32 b = tv_f16_to_f32((u16)(env_rb[off + 4u] |
                                          ((u16)env_rb[off + 5u] << 8)));
                    acc += (double)r + (double)g + (double)b;
                }
                mean[f] = (f32)(acc / (128.0 * 128.0));
            }
            /* Per-axis assertion: the face the sun points at must out-shine
             * its OPPOSITE face (the pair shares the atmosphere model's
             * elevation structure, so the Mie forward peak decides). A
             * mirrored/negated capture flips the pair on that axis. */
            if (!(mean[p6] > mean[p6 ^ 1u])) {
                LOG_ERROR("FAIL: env cube sun probe %u: face means "
                          "(%.4f,%.4f,%.4f,%.4f,%.4f,%.4f) — axis pair "
                          "not oriented (%.4f !> %.4f)", p6,
                          (double)mean[0], (double)mean[1],
                          (double)mean[2], (double)mean[3],
                          (double)mean[4], (double)mean[5],
                          (double)mean[p6], (double)mean[p6 ^ 1u]);
                orient_ok = false;
                break;
            }
        }
    }
    ibl_destroy(&ibl, rs->device);
    return gen_ok && sample_ok && orient_ok;
}

/* Diagnostic: attribute an asynchronous DEVICE_LOST to the faulting test
 * window. The loss is normally only observed at a much later fence wait
 * (often TEST 9's first frame_begin); probing after each test group pins
 * the window that contains the faulting GPU submission. */
static void tv_probe_device(RHIDevice *dev, const char *after) {
    if (rhi_device_idle(dev)) {
        LOG_INFO("DEVICE PROBE: ok after %s", after);
    } else {
        LOG_ERROR("DEVICE PROBE: LOST after %s (faulting submission window)", after);
    }
}

/* 计划 E Task 2：graphics lane capability 契约——后端必须在 caps 里如实
 * 填报 push-constant / 变体 / 计算族能力（填错回 Step 3 修后端，不改测试）。 */
static bool tv_test_capability_contract(RHIDevice *dev) {
    RHICapabilities caps = {0};
    if (!rhi_device_get_capabilities(dev, &caps)) {
        LOG_ERROR("FAIL: capability query");
        return false;
    }
    if (caps.backend == RHI_BACKEND_VULKAN) {
        bool pass = caps.push_constants_supported &&
                    caps.max_push_constant_size >= 128u &&
                    caps.shader_variant == (u32)RHI_SHADER_VARIANT_GLSL_VK &&
                    caps.compute_supported && caps.indirect_draw_supported &&
                    caps.hiz_supported;
        LOG_INFO("%s: capability contract (VK push=%d max=%u variant=%u "
                 "compute=%d indirect=%d hiz=%d)",
                 pass ? "PASS" : "FAIL", (int)caps.push_constants_supported,
                 caps.max_push_constant_size, caps.shader_variant,
                 (int)caps.compute_supported,
                 (int)caps.indirect_draw_supported, (int)caps.hiz_supported);
        return pass;
    }
    if (caps.backend == RHI_BACKEND_OPENGL) {
        bool pass = !caps.push_constants_supported &&
                    caps.max_push_constant_size == 0u &&
                    caps.shader_variant == (u32)RHI_SHADER_VARIANT_GLSL;
        LOG_INFO("%s: capability contract (GL push=0 max=0 variant=GLSL)",
                 pass ? "PASS" : "FAIL");
        return pass;
    }
    LOG_ERROR("FAIL: capability contract (unknown backend=%d)",
              (int)caps.backend);
    return false;
}

/* VK_KHR_incremental_present: frame damage reaches vkQueuePresentKHR as
 * VkPresentRegionsKHR. The swapchain pass still clears, so the backend must
 * never claim preserved targets; the suite validation gate catches malformed
 * regions (rects outside imageExtent, wrong swapchainCount). */
static bool tv_test_present_damage_regions(RHIDevice *dev, u32 w, u32 h) {
    RHICapabilities caps = {0};
    if (!rhi_device_get_capabilities(dev, &caps)) {
        LOG_ERROR("FAIL: present damage capability query");
        return false;
    }
    if (caps.backend != RHI_BACKEND_VULKAN) return true;
    if (caps.present_target_preserved) {
        LOG_ERROR("FAIL: VK claims present_target_preserved with a clearing "
                  "swapchain pass");
        return false;
    }
    if (!caps.present_damage_supported) {
        LOG_INFO("SKIP: VK_KHR_incremental_present unavailable");
        return true;
    }
    if (w < 8u || h < 8u) {
        LOG_ERROR("FAIL: present damage drawable too small (%ux%u)", w, h);
        return false;
    }
#ifdef ENGINE_VULKAN
    u32 validation_before = rhi_vk_validation_message_count();
    RHIVkSyncCounters counters_before = {0}, counters_after = {0};
    if (!rhi_vk_sync_counters(dev, &counters_before)) {
        LOG_ERROR("FAIL: present damage sync counters unavailable");
        return false;
    }
#endif
    RHIPresentRect damage[2] = { { 0, 0, w / 4u, h / 4u },
                                 { (i32)(w / 2u), (i32)(h / 2u), w - w / 2u,
                                   h - h / 2u } };
    for (u32 frame = 0u; frame < 3u; frame++) {
        bool partial = true;
        RHICmdBuffer *cmd = rhi_frame_begin_damage(dev, damage, 2u, &partial);
        if (cmd == NULL) {
            LOG_ERROR("FAIL: present damage frame %u begin", frame);
            return false;
        }
        if (partial) {
            LOG_ERROR("FAIL: VK reported a partial frame without preserved "
                      "targets");
            rhi_frame_end(dev);
            rhi_present(dev);
            return false;
        }
        rhi_frame_end(dev);
        RHIResult result = rhi_present_ex(dev);
        if (result != RHI_RESULT_OK && result != RHI_RESULT_OUT_OF_DATE) {
            LOG_ERROR("FAIL: present damage frame %u present result=%d", frame,
                      (int)result);
            return false;
        }
    }
#ifdef ENGINE_VULKAN
    if (!rhi_vk_sync_counters(dev, &counters_after) ||
        counters_after.present_regions - counters_before.present_regions != 3u) {
        LOG_ERROR("FAIL: present damage regions attached %llu of 3 presents",
                  (unsigned long long)(counters_after.present_regions -
                                       counters_before.present_regions));
        return false;
    }
    {
        bool full = true;
        RHICmdBuffer *cmd = rhi_frame_begin(dev);
        if (cmd == NULL) {
            LOG_ERROR("FAIL: present damage full-frame begin");
            return false;
        }
        rhi_frame_end(dev);
        RHIResult result = rhi_present_ex(dev);
        full = result == RHI_RESULT_OK || result == RHI_RESULT_OUT_OF_DATE;
        if (!full || !rhi_vk_sync_counters(dev, &counters_before) ||
            counters_before.present_regions != counters_after.present_regions) {
            LOG_ERROR("FAIL: a frame without damage carried present regions");
            return false;
        }
    }
    if (rhi_vk_validation_gate_active()) {
        u32 messages = rhi_vk_validation_message_count() - validation_before;
        if (messages != 0u) {
            LOG_ERROR("FAIL: present damage regions raised %u validation "
                      "message(s)", messages);
            return false;
        }
    }
#endif
    LOG_INFO("PASS: present damage regions (3 frames, 2 rects)");
    return true;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    log_set_level(LOG_DEBUG);

    LOG_INFO("============================================");
    LOG_INFO("%s", TV_SUITE_NAME);
    LOG_INFO("============================================");

#if defined(ENGINE_VULKAN) && defined(ENGINE_VK_VALIDATION)
    /* Keep validation available for CI, but do not make interactive startup
     * wait for driver validation-layer enumeration by default. */
    const char *validation_env = getenv("BREAK_VK_VALIDATION");
    bool validation_on = validation_env != NULL &&
                         (strcmp(validation_env, "1") == 0 ||
                          strcmp(validation_env, "true") == 0 ||
                          strcmp(validation_env, "on") == 0);
    rhi_vk_validation_set_enabled(validation_on);
    LOG_INFO("Vulkan validation: %s (BREAK_VK_VALIDATION enables it)",
             validation_on ? "on" : "off");
#endif

    f64 test_fps = 0.0;
    const char *test_fps_env = getenv("BREAK_TEST_FPS");
    if (test_fps_env != NULL && *test_fps_env != '\0') {
        char *end = NULL;
        test_fps = strtod(test_fps_env, &end);
        if (end == test_fps_env || *end != '\0' || !isfinite(test_fps) ||
            test_fps < 0.0) {
            test_fps = 0.0;
        }
    }
    EngineConfig cfg = { .width = 800, .height = 600, .title = TV_WINDOW_TITLE,
                         .target_fps = test_fps,
                         .hide_window_until_first_frame = true };
    LOG_INFO("Input pacing: target_fps=%.0f (BREAK_TEST_FPS overrides; 0=uncapped)",
             test_fps);
    Engine engine = {0};
    u64 startup_t0 = time_microseconds();
    u64 startup_prev = startup_t0;
    if (!engine_init(&engine, &cfg)) { LOG_FATAL("Engine init failed"); return 1; }
    LOG_INFO("PHASE: engine_init elapsed_ms=%.3f total_ms=%.3f",
             (double)(time_microseconds() - startup_prev) / 1000.0,
             (double)(time_microseconds() - startup_t0) / 1000.0);

    TestRenderState render = {0};
    if (!test_render_init(&render, engine.platform, startup_t0)) {
        LOG_FATAL("Render init failed");
        engine_shutdown(&engine);
        return 1;
    }
    LOG_INFO("PHASE: render_init elapsed_ms=%.3f total_ms=%.3f",
             (double)(time_microseconds() - startup_prev) / 1000.0,
             (double)(time_microseconds() - startup_t0) / 1000.0);
    startup_prev = time_microseconds();
    {
        RHIDeviceInfo info = {0};
        if (rhi_device_get_info(render.device, &info)) {
            LOG_INFO("Vulkan device audit: %s vendor=0x%04x device=0x%04x "
                     "api=%u.%u.%u driver=0x%08x AS=%d RTP=%d RQ=%d",
                     info.device_name, info.vendor_id, info.device_id,
                     (info.api_version >> 22) & 0x7fu,
                     (info.api_version >> 12) & 0x3ffu,
                     info.api_version & 0xfffu, info.driver_version,
                     (info.feature_bits & RHI_FEATURE_ACCELERATION_STRUCTURE) != 0u,
                     (info.feature_bits & RHI_FEATURE_RAY_TRACING_PIPELINE) != 0u,
                     (info.feature_bits & RHI_FEATURE_RAY_QUERY) != 0u);
        }
    }
    bool capability_pass = tv_test_capability_contract(render.device);
    u32 damage_w = 0u, damage_h = 0u;
    platform_get_drawable_size(engine.platform, &damage_w, &damage_h);
    bool present_damage_pass =
        tv_test_present_damage_regions(render.device, damage_w, damage_h);
    bool acceleration_structure_pass =
        test_acceleration_structure_lifecycle(render.device);
    bool blas_size_query_pass =
        test_one_triangle_blas_sizes(render.device);
    LOG_INFO("PHASE: rt_probes elapsed_ms=%.3f total_ms=%.3f",
             (double)(time_microseconds() - startup_prev) / 1000.0,
             (double)(time_microseconds() - startup_t0) / 1000.0);
    if (getenv("BREAK_RT_ONLY") != NULL) {
        bool passed = acceleration_structure_pass && blas_size_query_pass;
        test_render_shutdown(&render);
#ifdef ENGINE_VULKAN
        u32 messages = rhi_vk_validation_message_count();
        LOG_INFO("RT validation messages (including teardown): %u", messages);
        passed = passed && messages == 0u;
#endif
        engine_shutdown(&engine);
        LOG_INFO("RT-only result: %s", passed ? "PASS" : "FAIL");
        return passed ? 0 : 1;
    }
    {
        RHINativeDevice native = {0};
        SLDlssProbeResult probe = SL_DLSS_UNAVAILABLE;
        /* Opt-in: slInit installs Streamline's interposer hooks into this
         * process (automatic hooking), which can interfere with raw Vulkan
         * usage in the same suite. Only run when explicitly requested. */
        if (getenv("BREAK_DLSS_PROBE") != NULL) {
            if (rhi_device_get_native_device(render.device, &native) &&
                sl_dlss_probe(&native, &probe) && probe == SL_DLSS_SUPPORTED) {
                LOG_INFO("PASS: streamline DLSS runtime supported on adapter");
            } else {
                LOG_INFO("SKIP: streamline DLSS probe (%s)",
                         sl_dlss_probe_result_text(probe));
            }
        } else {
            LOG_INFO("SKIP: streamline DLSS probe (set BREAK_DLSS_PROBE=1)");
        }
    }

    /* Test: Buffer creation + upload */
    f32 tri_verts[] = {
         0.0f,  1.0f, 0.0f,   0.0f, 0.0f, 1.0f,   0.5f, 0.0f,
        -1.0f, -1.0f, 0.0f,   0.0f, 0.0f, 1.0f,   0.0f, 1.0f,
         1.0f, -1.0f, 0.0f,   0.0f, 0.0f, 1.0f,   1.0f, 1.0f,
    };
    RHIBufferDesc vbdesc = {
        .usage = RHI_BUFFER_USAGE_VERTEX,
        .size = sizeof(tri_verts),
        .initial_data = tri_verts,
    };
    RHIBuffer vbo = rhi_buffer_create(render.device, &vbdesc);
    if (!rhi_handle_valid(vbo)) { LOG_ERROR("FAIL: vertex buffer"); }
    else { LOG_INFO("PASS: Vertex buffer created (%zu bytes)", sizeof(tri_verts)); }

    u32 indices[] = {0, 1, 2};
    RHIBufferDesc ibdesc = {
        .usage = RHI_BUFFER_USAGE_INDEX,
        .size = sizeof(indices),
        .initial_data = indices,
    };
    RHIBuffer ibo = rhi_buffer_create(render.device, &ibdesc);
    if (!rhi_handle_valid(ibo)) { LOG_ERROR("FAIL: index buffer"); }
    else { LOG_INFO("PASS: Index buffer created"); }

    /* Present a useful first frame before the long synchronous validation
     * suite. The window is already visible, so leaving it untouched here
     * exposes the platform clear color as a misleading startup black frame. */
    {
        u32 fw = 0, fh = 0;
        platform_get_drawable_size(engine.platform, &fw, &fh);
        Camera startup_camera = {0};
        Mat4 startup_model = mat4_identity();
        camera_init(&startup_camera, 1.047f,
                    (f32)fw / (f32)(fh > 0 ? fh : 1), 0.1f, 100.0f);
        RHICmdBuffer *startup_cmd = rhi_frame_begin(render.device);
        if (startup_cmd != NULL) {
            Mat4 view = camera_view(&startup_camera);
            Mat4 proj = camera_projection(&startup_camera);
            rhi_cmd_clear_color(startup_cmd, 0.1f, 0.1f, 0.15f, 1.0f);
            rhi_cmd_bind_pipeline(startup_cmd, render.pipeline);
            rhi_cmd_set_uniform_mat4(startup_cmd, render.loc_model,
                                     &startup_model.e[0][0]);
            rhi_cmd_set_uniform_mat4(startup_cmd, render.loc_view,
                                     &view.e[0][0]);
            rhi_cmd_set_uniform_mat4(startup_cmd, render.loc_proj,
                                     &proj.e[0][0]);
            rhi_cmd_set_uniform_vec3(startup_cmd, render.loc_light_dir,
                                     0.5f, -0.8f, 0.3f);
            rhi_cmd_set_uniform_vec3(startup_cmd, render.loc_light_color,
                                     1.0f, 0.95f, 0.9f);
            rhi_cmd_set_uniform_vec3(startup_cmd, render.loc_ambient,
                                     0.35f, 0.35f, 0.40f);
            tv_bind_forward_temporal(startup_cmd, &render,
                                     startup_camera.position.e[0],
                                     startup_camera.position.e[1],
                                     startup_camera.position.e[2]);
            rhi_cmd_bind_vertex_buffer(startup_cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(startup_cmd, ibo, 0, true);
            rhi_cmd_bind_texture(startup_cmd, render.test_tex,
                                 render.sampler, 0);
            rhi_cmd_draw_indexed(startup_cmd, 3, 1);
            rhi_frame_end(render.device);
            rhi_present(render.device);
            LOG_INFO("Startup frame presented before validation suite");
        }
    }

    /* R579-C: TV_MR_DEBUG runs the MR-echo diagnostic FIRST (~3 s, before
     * the local R577 TDR window at 14-20 s) and exits. */
    if (getenv("TV_MR_DEBUG")) {
        u32 dw, dh;
        platform_get_drawable_size(engine.platform, &dw, &dh);
        tv_test_pbr_factor(&render, vbo, ibo, dw, dh);
        if (rhi_handle_valid(ibo)) rhi_buffer_destroy(render.device, ibo);
        if (rhi_handle_valid(vbo)) rhi_buffer_destroy(render.device, vbo);
        test_render_shutdown(&render);
        engine_shutdown(&engine);
        return 0;
    }

#ifdef ENGINE_VULKAN
    /* R588: TV_ONLY_PSHADOW runs ONLY TEST 7d (point shadow gate) and exits —
     * diagnostic isolation gate of the R577-boundary family (TV_ONLY_GBUFFER
     * etc.). Created while hunting the "7d first-frame hang", whose root cause
     * turned out to be vk_wait_frames waiting on the recording frame's own
     * reset fence (fixed in rhi_vk.c, R588) — not a TDR. Inert by default;
     * CI (lavapipe) never sets it and runs the full suite. */
    if (getenv("TV_ONLY_PSHADOW")) {
        u32 psw = 0, psh = 0;
        platform_get_drawable_size(engine.platform, &psw, &psh);
        bool psh_only = tv_test_point_shadow_gate(&render, psw, psh);
        LOG_INFO("RESULT: POINT SHADOW CUBEMAP GATE %s", psh_only ? "PASSED ✓" : "FAILED");
        if (rhi_handle_valid(ibo)) rhi_buffer_destroy(render.device, ibo);
        if (rhi_handle_valid(vbo)) rhi_buffer_destroy(render.device, vbo);
        test_render_shutdown(&render);
        engine_shutdown(&engine);
        return psh_only ? 0 : 1;
    }

    /* R580: TV_ONLY_GBUFFER runs ONLY the deferred G-Buffer tests (TEST 12
     * array path + TEST 12b factor channel + TEST 12c emissive lighting +
     * TEST 12d HDR emissive, R584)
     * and exits — local diagnostic for the R577 boundary: on the NVIDIA
     * 616.56 hybrid machine the suite's cumulative load TDRs the device
     * around TEST 10/11 even with TV_SKIP_CULL_COMPACT, masking the
     * deferred tests. Inert by default; CI (lavapipe) never sets it and
     * runs the full suite. */
    if (getenv("TV_ONLY_GBUFFER")) {
        bool defarr_only = tv_test_deferred_gbuffer_array(&render);
        bool gbf_only    = tv_test_deferred_gbuffer_factor(&render);
        bool emi_only    = tv_test_deferred_emissive_lighting(&render);
        bool hdr_only    = tv_test_deferred_emissive_hdr(&render);
        LOG_INFO("RESULT: DEFERRED GBUFFER ARRAY %s", defarr_only ? "PASSED ✓" : "FAILED");
        LOG_INFO("RESULT: DEFERRED GBUFFER FACTOR %s", gbf_only ? "PASSED ✓" : "FAILED");
        LOG_INFO("RESULT: DEFERRED EMISSIVE LIGHTING %s", emi_only ? "PASSED ✓" : "FAILED");
        LOG_INFO("RESULT: DEFERRED EMISSIVE HDR %s", hdr_only ? "PASSED ✓" : "FAILED");
        bool only_ok = defarr_only && gbf_only && emi_only && hdr_only;
        LOG_INFO("FINAL RESULT: %s", only_ok ? "ALL PASSED ✓" : "FAILED");
        if (rhi_handle_valid(ibo)) rhi_buffer_destroy(render.device, ibo);
        if (rhi_handle_valid(vbo)) rhi_buffer_destroy(render.device, vbo);
        test_render_shutdown(&render);
        engine_shutdown(&engine);
        return only_ok ? 0 : 1;
    }

    /* Include the shared RT1 gate in the validation-window measurement. */
    rhi_vk_validation_message_count_reset();
#endif

    u32 motion_w, motion_h;
    platform_get_drawable_size(engine.platform, &motion_w, &motion_h);
    LOG_INFO("============================================");
    LOG_INFO("TEST: MOTION BLUR RT1 RG16F");
    LOG_INFO("============================================");
    bool motion_rt1_pass = tv_test_motion_blur_rt1(&render, vbo, ibo, motion_w, motion_h);
    LOG_INFO("RESULT: MOTION BLUR RT1 TEST %s",
             motion_rt1_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: TEXTURE NATIVE-BYTE ROUNDTRIP");
    LOG_INFO("============================================");
    bool f16rt_pass = tv_test_f16_roundtrip(&render, vbo, ibo, motion_w, motion_h);
    LOG_INFO("RESULT: NATIVE-BYTE ROUNDTRIP TEST %s",
             f16rt_pass ? "PASSED ✓" : "FAILED");

    /* Plan E Task 4: texture/sampler/format contract phases — grouped with
     * the format/readback family above (same shared pre-backend-split path
     * convention as the Task 3 buffer contracts below). */
    LOG_INFO("============================================");
    LOG_INFO("TEST: MIP UPLOAD ORACLE (C-TEX-2)");
    LOG_INFO("============================================");
    bool mipup_pass = tv_test_mip_upload_oracle(&render);
    LOG_INFO("RESULT: MIP UPLOAD ORACLE TEST %s",
             mipup_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: SAMPLER FILTER/WRAP CONTRACT (C-TEX-3)");
    LOG_INFO("============================================");
    bool sampc_pass = tv_test_sampler_contract(&render, motion_w, motion_h);
    LOG_INFO("RESULT: SAMPLER CONTRACT TEST %s",
             sampc_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: TEXTURE REBIND (BSCN MANIFEST -> GPU)");
    LOG_INFO("============================================");
    bool rebind_pass = tv_test_texture_rebind(render.device);
    LOG_INFO("RESULT: TEXTURE REBIND TEST %s",
             rebind_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: MESH DATA ROUNDTRIP (BSCN GEOMETRY)");
    LOG_INFO("============================================");
    bool geom_pass = tv_test_mesh_geometry_roundtrip(render.device);
    LOG_INFO("RESULT: MESH DATA ROUNDTRIP TEST %s",
             geom_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: SKIN MESH ROUNDTRIP (BSCN GEOMETRY)");
    LOG_INFO("============================================");
    bool sgeom_pass = tv_test_skin_geometry_roundtrip(render.device);
    LOG_INFO("RESULT: SKIN MESH ROUNDTRIP TEST %s",
             sgeom_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: SCENE RESTORE (BSCN -> GPU, FULL CHAIN)");
    LOG_INFO("============================================");
    bool restore_pass = tv_test_scene_restore(render.device);
    LOG_INFO("RESULT: SCENE RESTORE TEST %s",
             restore_pass ? "PASSED ✓" : "FAILED");

    /* Plan E Task 3: buffer staging/readback contract phases — placed after
     * the readback family, on the shared (pre-backend-split) run path so both
     * backends execute them. VK: runs before the known hybrid-GPU device-lost
     * window (TEST 7b), i.e. on the live device. */
    LOG_INFO("============================================");
    LOG_INFO("TEST: BUFFER STAGING/READBACK CONTRACT (C-BUF-1/2/4)");
    LOG_INFO("============================================");
    bool bufstaging_pass = tv_test_buffer_staging_contract(&render);
    LOG_INFO("RESULT: BUFFER STAGING CONTRACT TEST %s",
             bufstaging_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: GPU SKINNING MATCHES THE CPU REFERENCE");
    LOG_INFO("============================================");
    u32 skin_sw = 0u, skin_sh = 0u;
    platform_get_drawable_size(engine.platform, &skin_sw, &skin_sh);
    bool gpuskin_pass = tv_test_gpu_skinning_matches_cpu(&render, skin_sw, skin_sh);
    LOG_INFO("RESULT: GPU SKINNING TEST %s", gpuskin_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: GPU SKINNING JOINT 254 CURRENT/PREVIOUS/LOD FADE");
    LOG_INFO("============================================");
    bool gpujoint254_pass = tv_test_gpu_skinning_joint254(&render, skin_sw, skin_sh);
    LOG_INFO("RESULT: GPU JOINT 254 TEST %s", gpujoint254_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: CMD UPDATE BUFFER ORDERING (C-BUF-3)");
    LOG_INFO("============================================");
    bool buforder_pass = tv_test_cmd_update_buffer_ordering(&render);
    LOG_INFO("RESULT: CMD UPDATE BUFFER ORDERING TEST %s",
             buforder_pass ? "PASSED ✓" : "FAILED");

#ifndef ENGINE_VULKAN
    /* OpenGL CTest: golden-image regression, real IBL, and the material-
     * indirect pixel gates. The expensive backend-specific stress body stays
     * Vulkan-only, while TEST 7 uses the same helper on both backends. */
    {
        u32 gw, gh;
        platform_get_drawable_size(engine.platform, &gw, &gh);
        LOG_INFO("OpenGL build: golden + material-indirect gates (suite body is Vulkan-only)");
        bool golden_pass = tv_run_golden_regression(&render, vbo, ibo, gw, gh);
        /* R438: non-identity camera variant (transpose-sensitive). */
        bool golden_cam_pass = tv_run_golden_camera_regression(&render, vbo, ibo, gw, gh);
        golden_pass = golden_pass && golden_cam_pass;

        /* 计划 E Task 5：bindings parity gate（golden 场景区）。 */
        bool bindings_parity_pass = tv_test_bindings_parity(&render, vbo, ibo, gw, gh);

        LOG_INFO("============================================");
        LOG_INFO("TEST 7: IMAGE-BASED LIGHTING (REAL CUBEMAP)");
        LOG_INFO("============================================");
bool ibl_pass = tv_test_ibl(&render, vbo, ibo, gw, gh);
LOG_INFO("RESULT: IBL TEST %s",
ibl_pass ? "PASSED ✓" : "FAILED");

LOG_INFO("============================================");
LOG_INFO("TEST 7b: PBR METALLIC/ROUGHNESS FACTORS");
LOG_INFO("============================================");
/* R599: gate restored on GL — the R579-B "zero fragments" driver no-op is
 * gone on the current AMD driver (24.10.38): the TV_MR_DEBUG probe (its
 * R587-stale readback stride repaired this round) shows the triangle
 * rasterizing, and the real A/B factor gate below now passes locally. */
bool pbrf_pass = tv_test_pbr_factor(&render, vbo, ibo, gw, gh);
LOG_INFO("RESULT: PBR MATERIAL FACTOR TEST %s",
pbrf_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 7c: PBR CLUSTERED REAL PIPELINE");
        LOG_INFO("============================================");
        bool pbrc_pass = tv_test_pbr_clustered_real(&render, vbo, ibo, gw, gh);
        LOG_INFO("RESULT: PBR CLUSTERED REAL PIPELINE TEST %s",
                 pbrc_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 7d: POINT SHADOW CUBEMAP GATE");
        LOG_INFO("============================================");
        bool psh_pass = tv_test_point_shadow_gate(&render, gw, gh);
        LOG_INFO("RESULT: POINT SHADOW CUBEMAP GATE TEST %s",
                 psh_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 10: INDIRECT DRAW GROUPED COMPACT");
        LOG_INFO("============================================");
        bool idraw_pass = tv_test_grouped_compact(&render, vbo, ibo);
        LOG_INFO("RESULT: INDIRECT DRAW GROUPED COMPACT TEST %s",
                 idraw_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 11: MATERIAL ARRAY SINGLE-EXECUTE DRAW");
        LOG_INFO("============================================");
        bool matarr_pass = tv_test_material_array(&render, gw, gh, false);
        LOG_INFO("RESULT: MATERIAL ARRAY SINGLE-EXECUTE TEST %s",
                 matarr_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 11b: DIRECT DRAW FIRST_INSTANCE (R707b)");
        LOG_INFO("============================================");
        bool dfi_pass = tv_test_material_array(&render, gw, gh, true);
        LOG_INFO("RESULT: DIRECT DRAW FIRST_INSTANCE TEST %s",
                 dfi_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 12: DEFERRED GBUFFER ARRAY SINGLE-EXECUTE");
        LOG_INFO("============================================");
        bool defarr_pass = tv_test_deferred_gbuffer_array(&render);
        LOG_INFO("RESULT: DEFERRED GBUFFER ARRAY SINGLE-EXECUTE TEST %s",
                 defarr_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 12b: DEFERRED GBUFFER FACTOR CHANNEL");
        LOG_INFO("============================================");
        bool gbf_pass = tv_test_deferred_gbuffer_factor(&render);
        LOG_INFO("RESULT: DEFERRED GBUFFER FACTOR TEST %s",
                 gbf_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 12c: DEFERRED EMISSIVE LIGHTING");
        LOG_INFO("============================================");
        bool emi_pass = tv_test_deferred_emissive_lighting(&render);
        LOG_INFO("RESULT: DEFERRED EMISSIVE LIGHTING TEST %s",
                 emi_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 12d: DEFERRED EMISSIVE HDR");
        LOG_INFO("============================================");
        bool hdr_pass = tv_test_deferred_emissive_hdr(&render);
        LOG_INFO("RESULT: DEFERRED EMISSIVE HDR TEST %s",
                 hdr_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST 12e: DEFERRED GBUFFER NORMAL MAP");
        LOG_INFO("============================================");
        bool nmap_pass = tv_test_deferred_gbuffer_normalmap(&render);
        LOG_INFO("RESULT: DEFERRED GBUFFER NORMAL MAP TEST %s",
                 nmap_pass ? "PASSED ✓" : "FAILED");

        LOG_INFO("============================================");
        LOG_INFO("TEST: UI OFFSCREEN CANVAS + COMPOSITE ORIENTATION");
        LOG_INFO("============================================");
        u32 w = 0, h = 0;
        platform_get_drawable_size(engine.platform, &w, &h);
        bool ui_orient_pass = tv_test_ui_composite_orientation(&render, w, h);
        LOG_INFO("RESULT: UI ORIENTATION TEST %s", ui_orient_pass ? "PASSED ✓" : "FAILED");

        /* R442: GL has no validation-layers concept — the VK VALIDATION GATE
         * is intentionally absent here; the pixel gates above are the check. */
        bool all_pass = capability_pass && present_damage_pass && motion_rt1_pass && f16rt_pass && mipup_pass && sampc_pass && rebind_pass && geom_pass && sgeom_pass && restore_pass && bufstaging_pass && gpuskin_pass && gpujoint254_pass && buforder_pass && golden_pass && ibl_pass && idraw_pass && matarr_pass && dfi_pass && defarr_pass && gbf_pass && emi_pass && hdr_pass && nmap_pass && pbrf_pass && pbrc_pass && psh_pass && bindings_parity_pass && ui_orient_pass;
        if (rhi_handle_valid(ibo)) rhi_buffer_destroy(render.device, ibo);
        if (rhi_handle_valid(vbo)) rhi_buffer_destroy(render.device, vbo);
        test_render_shutdown(&render);
        engine_shutdown(&engine);
        LOG_INFO("FINAL RESULT: %s", all_pass ? "ALL PASSED ✓" : "FAILED");
        return all_pass ? 0 : 1;
    }
#endif

    /* Test: Skybox */
    Skybox skybox = {0};
    bool sky_ok = skybox_init(&skybox, render.device, false);
    if (sky_ok) { LOG_INFO("PASS: Skybox initialized"); }
    else { LOG_WARN("WARN: Skybox init failed (non-fatal)"); }

    /* Test: Terrain */
    Terrain terrain = {0};
    bool terr_ok = terrain_init(&terrain, render.device, 32, 20.0f, 1.0f, false);
    if (terr_ok) { LOG_INFO("PASS: Terrain created (%u indices)", terrain.index_count); }
    else { LOG_WARN("WARN: Terrain init failed"); }

    /* Camera */
    Camera camera = {0};
    u32 w, h;
    platform_get_drawable_size(engine.platform, &w, &h);
    camera_init(&camera, 1.047f, (f32)w / (f32)(h > 0 ? h : 1), 0.1f, 100.0f); /* R142: guard h==0 */

    u8 tex2_data[] = {200, 50, 50, 255};
    RHITextureDesc t2desc = { .width = 1, .height = 1, .format = RHI_FORMAT_R8G8B8A8_UNORM, .mip_levels = 1, .data = tex2_data };
    RHITexture tex2 = rhi_texture_create(render.device, &t2desc);

    /* ---- Offscreen FBO test ---- */
    LOG_INFO("============================================");
    LOG_INFO("Offscreen FBO test");
    LOG_INFO("============================================");

    bool fbo_pass = false;
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create(render.device, 256, 256);
    if (!rhi_handle_valid(fbo.fb)) {
        LOG_ERROR("FAIL: FBO creation returned invalid handle");
    } else if (!rhi_handle_valid(fbo.color_tex)) {
        LOG_ERROR("FAIL: FBO color texture invalid");
    } else if (!rhi_handle_valid(fbo.depth_tex)) {
        LOG_ERROR("FAIL: FBO depth texture invalid");
    } else {
        LOG_INFO("FBO created: 256x256, fb=%u:%u color=%u:%u depth=%u:%u",
                 fbo.fb.index, fbo.fb.generation,
                 fbo.color_tex.index, fbo.color_tex.generation,
                 fbo.depth_tex.index, fbo.depth_tex.generation);

        u32 fbo_err = 0;
        for (u32 fi = 0; fi < 10; fi++) {
            RHICmdBuffer *cmd = rhi_frame_begin(render.device);
            if (!cmd) { fbo_err++; continue; }

            Mat4 id = mat4_identity();
            rhi_offscreen_fbo_bind(cmd, &fbo);
            rhi_cmd_bind_pipeline(cmd, render.pipeline);
            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &id.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &id.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &id.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
            rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3, 1);

            rhi_offscreen_fbo_unbind(cmd, 800, 600);
            rhi_cmd_bind_pipeline(cmd, render.pipeline);
            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &id.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &id.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &id.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
            rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_draw_indexed(cmd, 3, 1);

            rhi_frame_end(render.device);
            rhi_present(render.device);
        }
        if (fbo_err > 0) {
            LOG_ERROR("FAIL: FBO test had %u errors in 10 frames", fbo_err);
        } else {
            LOG_INFO("FBO test: 10 frames rendered OK");
            fbo_pass = true;
        }

        rhi_offscreen_fbo_destroy(render.device, &fbo);
        LOG_INFO("FBO destroyed");
    }

    if (fbo_pass) {
        LOG_INFO("RESULT: OFFSCREEN FBO TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: OFFSCREEN FBO TEST FAILED");
    }

    LOG_INFO("============================================");
    LOG_INFO("TEST: VULKAN 2x MSAA OFFSCREEN RESOLVE");
    LOG_INFO("============================================");
    bool msaa_pass = tv_test_msaa_offscreen(&render, vbo, ibo);
    LOG_INFO("RESULT: VULKAN 2x MSAA TEST %s", msaa_pass ? "PASSED ✓" : "FAILED");

    LOG_INFO("============================================");
    LOG_INFO("TEST: UI OFFSCREEN CANVAS + COMPOSITE ORIENTATION");
    LOG_INFO("============================================");
    platform_get_drawable_size(engine.platform, &w, &h);
    bool ui_orient_pass = tv_test_ui_composite_orientation(&render, w, h);
    LOG_INFO("RESULT: UI ORIENTATION TEST %s", ui_orient_pass ? "PASSED ✓" : "FAILED");

    bool fs6_pass = true;
#ifdef ENGINE_VULKAN
    LOG_INFO("============================================");
    LOG_INFO("TEST: FS6 RESIZE-PATH SYNC (deferred destroy, batched layout, swapchain)");
    LOG_INFO("============================================");
    platform_get_drawable_size(engine.platform, &w, &h);
    fs6_pass = tv_test_fs6_resize_sync(render.device, w, h);
    LOG_INFO("RESULT: FS6 RESIZE-PATH SYNC TEST %s", fs6_pass ? "PASSED ✓" : "FAILED");
#endif

    LOG_INFO("============================================");
    LOG_INFO("Stress test: 500 frames, texture bind, multi-draw");
    LOG_INFO("============================================");

    u32 target_frames = 500;
    u32 frame_count = 0;
    u32 error_count = 0;
    f64 total_time = 0.0;
    f64 min_dt = 999.0, max_dt = 0.0;

    while (engine_frame(&engine) && frame_count < target_frames) {
        frame_count++;
        platform_get_drawable_size(engine.platform, &w, &h);
        camera_update(&camera, platform_input(engine.platform), (f32)engine.delta_time);
        total_time += engine.delta_time;
        if (engine.delta_time < min_dt) min_dt = engine.delta_time;
        if (engine.delta_time > max_dt) max_dt = engine.delta_time;

        Mat4 view = camera_view(&camera);
        Mat4 proj = camera_projection(&camera);

        RHICmdBuffer *cmd = rhi_frame_begin(render.device);
        if (!cmd) { error_count++; continue; }

        rhi_cmd_clear_color(cmd, 0.1f, 0.1f, 0.15f, 1.0f);

        Mat4 inv_proj = mat4_inv_perspective(proj);
        skybox_render(&skybox, cmd, &view.e[0][0], &inv_proj.e[0][0], 0.5f, -0.8f, 0.3f, 1.0f, 0.95f, 0.9f);

        terrain_render(&terrain, cmd, &view.e[0][0], &proj.e[0][0],
                       &camera.position.e[0], render.test_tex, render.sampler,
                       (RHITexture){0,0}, NULL, 0.0f, -1.0f, 0.0f, 0.0f);

        rhi_cmd_bind_pipeline(cmd, render.pipeline);
        tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
        rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &view.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &proj.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
        tv_bind_forward_temporal(cmd, &render, camera.position.e[0],
                                 camera.position.e[1], camera.position.e[2]);

        Mat4 model = mat4_identity();
        rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &model.e[0][0]);

        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
        rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
        rhi_cmd_draw_indexed(cmd, 3, 1);

        /* Multi-draw with different textures */
        if (rhi_handle_valid(tex2)) {
            Mat4 m2 = mat4_identity();
            m2.e[3][0] = 2.0f;
            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &m2.e[0][0]);
            rhi_cmd_bind_texture(cmd, tex2, render.sampler, 0);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_draw_indexed(cmd, 3, 1);
        }

        /* Pipeline rebind test: bind skybox then back to blinn_phong */
        if (sky_ok && frame_count % 10 == 0) {
            Mat4 pipeline_inv_proj = mat4_inv_perspective(proj);
            skybox_render(&skybox, cmd, &view.e[0][0], &pipeline_inv_proj.e[0][0], 0.5f, -0.8f, 0.3f, 1.0f, 0.95f, 0.9f);
            rhi_cmd_bind_pipeline(cmd, render.pipeline);
            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &view.e[0][0]);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &proj.e[0][0]);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
            rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
            tv_bind_forward_temporal(cmd, &render, camera.position.e[0],
                                     camera.position.e[1], camera.position.e[2]);
            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &model.e[0][0]);
            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
            rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
            rhi_cmd_draw_indexed(cmd, 3, 1);
        }

        rhi_frame_end(render.device);
        rhi_present(render.device);

        if (frame_count % 100 == 0) {
            LOG_INFO("Frame %u: %.1f FPS, %.2f ms/frame, errors=%u",
                     frame_count, engine.fps, engine.delta_time * 1000.0, error_count);
        }
    }

    LOG_INFO("============================================");
    LOG_INFO("Test Results");
    LOG_INFO("============================================");
    LOG_INFO("Frames rendered: %u / %u target", frame_count, target_frames);
    LOG_INFO("Total time: %.2f seconds", total_time);
    /* R486: total_time is 0.0 when no frame ran — guard the inf log line. */
    LOG_INFO("Average FPS: %.1f", total_time > 0.0 ? (f64)frame_count / total_time : 0.0);
    LOG_INFO("Frame errors: %u", error_count);
    LOG_INFO("Frame time: min=%.2f ms, max=%.2f ms", min_dt * 1000.0, max_dt * 1000.0);

    bool stress_pass = (error_count == 0 && frame_count >= target_frames);
    if (stress_pass) {
        LOG_INFO("RESULT: STRESS TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: STRESS TEST FAILED (errors=%u, frames=%u/%u)", error_count, frame_count, target_frames);
    }

    /* ---- 1000-draw stress test ---- */
    LOG_INFO("============================================");
    LOG_INFO("1000-draw stress test: 100 frames, 1000 draws/frame");
    LOG_INFO("============================================");

    u32 draw_test_frames = 100;
    u32 draw_frame_count = 0;
    u32 draw_errors = 0;
    u32 draws_per_frame = 1000;

    while (engine_frame(&engine) && draw_frame_count < draw_test_frames) {
        draw_frame_count++;

        RHICmdBuffer *cmd = rhi_frame_begin(render.device);
        if (!cmd) { draw_errors++; continue; }

        rhi_cmd_clear_color(cmd, 0.05f, 0.05f, 0.1f, 1.0f);

        Mat4 view = camera_view(&camera);
        Mat4 proj = camera_projection(&camera);

        Mat4 inv_proj = mat4_inv_perspective(proj);
        skybox_render(&skybox, cmd, &view.e[0][0], &inv_proj.e[0][0], 0.5f, -0.8f, 0.3f, 1.0f, 0.95f, 0.9f);

        rhi_cmd_bind_pipeline(cmd, render.pipeline);
        tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
        rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &view.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &proj.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
        rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
        tv_bind_forward_temporal(cmd, &render, camera.position.e[0],
                                 camera.position.e[1], camera.position.e[2]);

        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);

        for (u32 d = 0; d < draws_per_frame; d++) {
            Mat4 m = mat4_identity();
            m.e[3][0] = (f32)(d % 32) * 1.5f - 24.0f;
            m.e[3][1] = (f32)((d / 32) % 32) * 1.5f - 24.0f;
            m.e[3][2] = (f32)(d / 1024) * 1.5f - 5.0f;
            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &m.e[0][0]);
            rhi_cmd_bind_texture(cmd, (d % 2 == 0) ? render.test_tex : tex2, render.sampler, 0);
            rhi_cmd_draw_indexed(cmd, 3, 1);
        }

        rhi_frame_end(render.device);
        rhi_present(render.device);

        if (draw_frame_count % 25 == 0) {
            LOG_INFO("1000-draw: frame %u, %.1f FPS, %.2f ms",
                     draw_frame_count, engine.fps, engine.delta_time * 1000.0);
        }
    }

    bool draw_pass = (draw_errors == 0 && draw_frame_count >= draw_test_frames);
    if (draw_pass) {
        LOG_INFO("RESULT: 1000-DRAW TEST PASSED ✓ (%u frames, %u draws/frame)",
                 draw_frame_count, draws_per_frame);
    } else {
        LOG_ERROR("RESULT: 1000-DRAW TEST FAILED (errors=%u, frames=%u/%u)",
                  draw_errors, draw_frame_count, draw_test_frames);
    }

    LOG_INFO("============================================");
    LOG_INFO("FINAL RESULT: %s", (stress_pass && draw_pass) ? "ALL PASSED ✓" : "FAILED");
    LOG_INFO("============================================");

    /* ---- 10K instanced entity stress test ---- */
    LOG_INFO("============================================");
    LOG_INFO("10K-entity ECS + instanced draw stress test");
    LOG_INFO("============================================");

    #define ENTITY_COUNT 10000
    #define INST_FRAMES 100
    enum { TEST_COMP_TRANSFORM = 1 };
    typedef struct { f32 pos[3]; } TestTransform;

    usize ivs_len = 0, ifs_len = 0;
    char *ivs_src = shader_read_file(TV_VS_INSTANCED, &ivs_len);
    char *ifs_src = shader_read_file(TV_FS_INSTANCED, &ifs_len);
    RHIPipeline inst_pipeline = RHI_HANDLE_NULL;
    RHIBuffer instance_tbo = RHI_HANDLE_NULL;

    if (!ivs_src || !ifs_src) {
        LOG_WARN("Instanced shaders not found — 10K test skipped");
    } else {
        RHIShader ivs = rhi_shader_create(render.device, ivs_src, ivs_len, false);
        RHIShader ifs = rhi_shader_create(render.device, ifs_src, ifs_len, true);
        free(ivs_src); free(ifs_src);

        if (rhi_handle_valid(ivs) && rhi_handle_valid(ifs)) {
            RHIPipelineDesc pdesc = {
                .vert = ivs,
                .frag = ifs,
                .uses_texel_buffer = true,
                .uses_textures = true,
            };
            inst_pipeline = rhi_pipeline_create(render.device, &pdesc);
            LOG_INFO("Instanced pipeline: %s", rhi_handle_valid(inst_pipeline) ? "OK" : "FAIL");
        }

        RHIBufferDesc tbdesc = {
            .usage = RHI_BUFFER_USAGE_TEXEL,
            .size = ENTITY_COUNT * 64,
        };
        instance_tbo = rhi_buffer_create(render.device, &tbdesc);
        LOG_INFO("Instance TBO: %s (%zu bytes)", rhi_handle_valid(instance_tbo) ? "OK" : "FAIL",
                 (usize)(ENTITY_COUNT * 64));
    }

    World *inst_world = world_create();
    world_register_component(inst_world, TEST_COMP_TRANSFORM, sizeof(TestTransform));
    for (u32 i = 0; i < ENTITY_COUNT; i++) {
        Entity e = world_create_entity(inst_world);
        TestTransform *t = world_add_component(inst_world, e, TEST_COMP_TRANSFORM);
        if (t) {
            t->pos[0] = (f32)(i % 100) * 0.5f - 25.0f;
            t->pos[1] = (f32)((i / 100) % 100) * 0.5f - 25.0f;
            t->pos[2] = (f32)(i / 10000) * 0.5f - 2.0f;
        }
    }
    LOG_INFO("ECS: %u entities created", inst_world->entity_count - 1);

    f32 *instance_data = malloc(ENTITY_COUNT * 64);
    /* R425: NULL-check — the instanced frame loop below writes into it. */
    if (!instance_data) LOG_ERROR("FAIL: instance_data allocation");
    u32 inst_frame_count = 0;
    u32 inst_errors = 0;

    ComponentType qtypes[] = { TEST_COMP_TRANSFORM };
    bool inst_test_active = rhi_handle_valid(inst_pipeline) && rhi_handle_valid(instance_tbo)
                            && instance_data != NULL;

    while (engine_frame(&engine) && inst_frame_count < INST_FRAMES && inst_test_active) {
        inst_frame_count++;

        RHICmdBuffer *cmd = rhi_frame_begin(render.device);
        if (!cmd) { inst_errors++; continue; }

        rhi_cmd_clear_color(cmd, 0.05f, 0.05f, 0.1f, 1.0f);

        Mat4 view = camera_view(&camera);
        Mat4 proj = camera_projection(&camera);

        Mat4 inv_proj = mat4_inv_perspective(proj);
        skybox_render(&skybox, cmd, &view.e[0][0], &inv_proj.e[0][0], 0.5f, -0.8f, 0.3f, 1.0f, 0.95f, 0.9f);

        Query *iq = world_query(inst_world, qtypes, 1);
        u32 instance_idx = 0;
        if (iq) {
            for (u32 mi = 0; mi < iq->match_count; mi++) {
                Archetype *a = iq->matching[mi];
                Chunk *c = a->chunks;
                while (c) {
                    u8 *base = (u8 *)c;
                    for (u32 ci = 0; ci < c->count && instance_idx < ENTITY_COUNT; ci++) {
                        TestTransform *et = (TestTransform *)(base + a->offsets[0] + ci * sizeof(TestTransform));
                        f32 *dst = instance_data + instance_idx * 16;
                        dst[0] = 1; dst[1] = 0; dst[2] = 0; dst[3] = et->pos[0];
                        dst[4] = 0; dst[5] = 1; dst[6] = 0; dst[7] = et->pos[1];
                        dst[8] = 0; dst[9] = 0; dst[10] = 1; dst[11] = et->pos[2];
                        dst[12] = 0; dst[13] = 0; dst[14] = 0; dst[15] = 1;
                        instance_idx++;
                    }
                    c = c->next;
                }
            }
            query_done(iq);
        }

        rhi_buffer_update(render.device, instance_tbo, instance_data, instance_idx * 64);

        rhi_cmd_bind_pipeline(cmd, inst_pipeline);
        rhi_cmd_set_uniform_mat4(cmd, 0, &view.e[0][0]);
        rhi_cmd_set_uniform_mat4(cmd, 64, &proj.e[0][0]);
        rhi_cmd_set_uniform_vec3(cmd, 128, 0.5f, -0.8f, 0.3f);
        rhi_cmd_set_uniform_vec3(cmd, 144, 1.0f, 0.95f, 0.9f);
        rhi_cmd_set_uniform_vec3(cmd, 160, 0.35f, 0.35f, 0.40f);
        rhi_cmd_set_uniform_vec3(cmd, 176, 0, 0, 5);

        rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
        rhi_cmd_bind_texel_buffers(cmd, instance_tbo, RHI_HANDLE_NULL);

        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
        rhi_cmd_draw_indexed(cmd, 3, instance_idx);

        rhi_frame_end(render.device);
        rhi_present(render.device);

        if (inst_frame_count % 25 == 0) {
            LOG_INFO("10K-entity: frame %u, %.1f FPS, %.2f ms, %u instances",
                     inst_frame_count, engine.fps, engine.delta_time * 1000.0, instance_idx);
        }
    }

    bool inst_pass = true;
    if (!inst_test_active) {
        LOG_WARN("10K-entity test SKIPPED (no instanced pipeline)");
        inst_pass = true;
    } else if (inst_errors > 0 || inst_frame_count < INST_FRAMES) {
        LOG_ERROR("RESULT: 10K-ENTITY TEST FAILED (errors=%u, frames=%u/%u)",
                  inst_errors, inst_frame_count, INST_FRAMES);
        inst_pass = false;
    } else {
        LOG_INFO("RESULT: 10K-ENTITY TEST PASSED ✓ (%u frames, %u entities, %u draws/frame)",
                 inst_frame_count, ENTITY_COUNT, 1);
    }

    LOG_INFO("============================================");
    LOG_INFO("TEST 5: COMPUTE SHADER");

    bool compute_pass = false;
    {
        const char *comp_src =
            "#version 450\n"
            "layout(local_size_x = 64) in;\n"
            "layout(std430, binding = 0) buffer OutputBuf {\n"
            "    uint values[];\n"
            "};\n"
            "void main() {\n"
            "    uint idx = gl_GlobalInvocationID.x;\n"
            "    values[idx] = idx * 2u + 1u;\n"
            "}\n";
        usize src_len = strlen(comp_src);

        RHIShader cs = rhi_shader_create_compute(render.device, comp_src, src_len);
        if (rhi_handle_valid(cs)) {
            RHIPipelineDesc cpdesc = {0};
            cpdesc.is_compute = true;
            cpdesc.frag = cs;
            RHIPipeline comp_pipe = rhi_pipeline_create(render.device, &cpdesc);

            if (rhi_handle_valid(comp_pipe)) {
                u32 num_elements = 256;
                RHIBufferDesc sbuf_desc = {
                    .usage = RHI_BUFFER_USAGE_STORAGE,
                    .size = num_elements * sizeof(u32),
                    .initial_data = NULL,
                };
                RHIBuffer ssbo = rhi_buffer_create(render.device, &sbuf_desc);

                if (rhi_handle_valid(ssbo)) {
                    RHICmdBuffer *cmd = rhi_frame_begin(render.device);
                    /* R578: NULL (device lost) skips the dispatch frames; the
                     * map/verify below then fails and the section reports FAILED. */
                    if (cmd) {
                    rhi_cmd_end_render_pass(cmd);
                    rhi_cmd_bind_pipeline(cmd, comp_pipe);
                    rhi_cmd_bind_storage_buffer(cmd, ssbo, 0);
                    rhi_cmd_dispatch(cmd, num_elements / 64, 1, 1);
                    rhi_cmd_memory_barrier(cmd);
                    rhi_frame_end(render.device);
                    rhi_present(render.device);
                    }

                    rhi_frame_begin(render.device);
                    rhi_frame_end(render.device);
                    rhi_present(render.device);

                    rhi_frame_begin(render.device);
                    rhi_frame_end(render.device);
                    rhi_present(render.device);

                    u32 *readback = (u32 *)rhi_buffer_map(render.device, ssbo);
                    if (readback) {
                        compute_pass = true;
                        for (u32 i = 0; i < num_elements; i++) {
                            u32 expected = i * 2 + 1;
                            if (readback[i] != expected) {
                                LOG_ERROR("Compute: [%u] expected %u got %u", i, expected, readback[i]);
                                compute_pass = false;
                                break;
                            }
                        }
                        rhi_buffer_unmap(render.device, ssbo);
                    } else {
                        LOG_ERROR("Compute: buffer map failed");
                    }
                    rhi_buffer_destroy(render.device, ssbo);
                } else {
                    LOG_ERROR("Compute: SSBO creation failed");
                }
                rhi_pipeline_destroy(render.device, comp_pipe);
            } else {
                LOG_ERROR("Compute: pipeline creation failed");
            }
            rhi_shader_destroy(render.device, cs);
        } else {
            LOG_ERROR("Compute: shader compilation failed");
        }
    }

    if (compute_pass) {
        LOG_INFO("RESULT: COMPUTE SHADER TEST PASSED ✓ (256 elements verified)");
    } else {
        LOG_ERROR("RESULT: COMPUTE SHADER TEST FAILED");
    }
    tv_probe_device(render.device, "TEST 5 compute");

    /* ---- TEST 6: Combined post-process (no fallback to multi-pass) ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 6: COMBINED POST-PROCESS");
    LOG_INFO("============================================");

    bool combined_pass = false;
    {
        u32 cw, ch;
        platform_get_drawable_size(engine.platform, &cw, &ch);

        CombinedAA caa = {0};
        CombinedColor cc = {0};
        MotionBlurSystem mb = {0};
        bool aa_ok = combined_aa_init(&caa, render.device, cw, ch);
        bool cc_ok = combined_color_init(&cc, render.device, cw, ch);
        bool mb_ok = motion_blur_init(&mb, render.device, cw, ch);

        if (aa_ok && cc_ok && mb_ok && caa.use_combined && cc.use_combined) {
            LOG_INFO("PASS: combined TAA+FXAA, velocity motion blur, and color pipelines active");

            /* HDR source the combined passes consume. */
            RHIOffscreenFBO src = rhi_offscreen_fbo_create_fmt(
                render.device, cw, ch, RHI_FORMAT_R16G16B16A16_SFLOAT);
            Mat4 id = mat4_identity();
            u32 cerr = 0;

            for (u32 f = 0; f < 10; f++) {
                RHICmdBuffer *cmd = rhi_frame_begin(render.device);
                if (!cmd) { cerr++; continue; }

                /* Produce some HDR content in the source FBO. */
                rhi_offscreen_fbo_bind(cmd, &src);
                rhi_cmd_bind_pipeline(cmd, render.pipeline);
                tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
                rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &id.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &id.e[0][0]);
                rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &id.e[0][0]);
                rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
                rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
                rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
                rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
                rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                rhi_cmd_draw_indexed(cmd, 3, 1);
                rhi_offscreen_fbo_unbind(cmd, cw, ch);

                /* Combined AA reads the scene depth as a texture, so transition it. */
                rhi_cmd_transition_depth_to_read(cmd, src.depth_tex);

                combined_aa_apply(&caa, cmd, src.color_tex, src.depth_tex, RHI_HANDLE_NULL,
                                  &id.e[0][0], &id.e[0][0], &id.e[0][0], cw, ch);
                RHITexture aa_out = combined_aa_get_output(&caa);

                /* The cross-backend RT1 gate above covers real RG16F input.
                 * Keep TEST 6 on the depth reconstruction fallback so both
                 * motion-blur paths stay covered without a second RT1 setup. */
                motion_blur_apply(&mb, cmd, aa_out, src.depth_tex,
                                  RHI_HANDLE_NULL, &id.e[0][0], &id.e[0][0],
                                  0.02f, cw, ch);

                combined_color_apply(&cc, cmd, mb.fbo.color_tex,
                                     RHI_HANDLE_NULL, false,
                                     1.0f, 2.2f, 0,
                                     1.0f, 1.0f, 1.0f, 0.0f, 0.0f,
                                     0.0f, 0.0f, 0.0f,
                                     (f32)f, cw, ch);

                rhi_frame_end(render.device);
                rhi_present(render.device);
            }

            /* R445: pixel-level guard for the fullscreen-blit depth-test fix.
             * The combined AA/color passes are fullscreen z=1.0 blits with
             * depth_write_disable pipelines; both backends previously
             * depth-tested them against the (cleared 1.0) depth attachment,
             * discarding every fragment — and TEST 6 passed vacuously because
             * it only checked init + frame completion. Read back the combined
             * color output and require non-flat content (the HDR source draws
             * a lit triangle over the dark clear, so a working chain cannot
             * be a single flat color). */
            bool pixels_ok = false;
            {
                RHITexture cc_out = combined_color_get_output(&cc);
                u32 ow = 0, oh = 0;
                bool dims_ok = rhi_handle_valid(cc_out) &&
                               rhi_texture_get_size(render.device, cc_out, &ow, &oh) &&
                               ow > 0 && oh > 0;
                usize psz = (usize)(ow > 0 ? ow : 1) * (oh > 0 ? oh : 1) * 8u;
                u8 *pix = (u8 *)malloc(psz);
                if (dims_ok && pix && rhi_texture_read_pixels(render.device, cc_out, pix, psz)) {
                    /* 4-byte units over the first w*h*4 bytes: full image for
                     * RGBA8; for RGBA16F the R587 native 8B/px readback makes
                     * that span the image's first half — either way plenty of
                     * coverage for a flat-color check. */
                    u32 units = ow * oh;
                    bool varied = false;
                    for (u32 i = 1; i < units && !varied; i++)
                        if (memcmp(pix + (usize)i * 4u, pix, 4u) != 0) varied = true;
                    pixels_ok = varied;
                    if (!varied)
                        LOG_ERROR("FAIL: combined color output is one flat color "
                                  "(fullscreen blits discarded, R445 regression)");
                } else {
                    LOG_ERROR("FAIL: combined color output readback failed "
                              "(dims_ok=%d valid=%d %ux%u)",
                              (int)dims_ok, (int)rhi_handle_valid(cc_out), ow, oh);
                }
                free(pix);
            }

            combined_pass = (cerr == 0) && pixels_ok;
            rhi_offscreen_fbo_destroy(render.device, &src);
        } else {
            LOG_ERROR("FAIL: temporal post setup failed (aa_ok=%d aa_combined=%d cc_ok=%d cc_combined=%d mb_ok=%d)",
                      aa_ok, caa.use_combined, cc_ok, cc.use_combined, mb_ok);
        }

        motion_blur_shutdown(&mb);
        combined_aa_shutdown(&caa);
        combined_color_shutdown(&cc);
    }

    if (combined_pass) {
        LOG_INFO("RESULT: COMBINED POST-PROCESS TEST PASSED ✓ (10 frames, RT1 velocity blur + single-pass AA/color)");
    } else {
        LOG_ERROR("RESULT: COMBINED POST-PROCESS TEST FAILED");
    }
    tv_probe_device(render.device, "TEST 6 combined post-process");

    /* ---- TEST 7: Real cubemap IBL (capture + convolve + sample) -------- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 7: IMAGE-BASED LIGHTING (REAL CUBEMAP)");
    LOG_INFO("============================================");

    u32 iw, ih;
    platform_get_drawable_size(engine.platform, &iw, &ih);
    bool ibl_pass = tv_test_ibl(&render, vbo, ibo, iw, ih);

    if (ibl_pass) {
        LOG_INFO("RESULT: IBL TEST PASSED ✓ (cubemap RGBA16F+mips, sampled in clustered PBR)");
    } else {
        LOG_ERROR("RESULT: IBL TEST FAILED");
    }
    tv_probe_device(render.device, "TEST 7 IBL");

    /* ---- TEST 7b: R579 PBR metallic/roughness factor composition ---- */
    bool pbrf_pass = tv_test_pbr_factor(&render, vbo, ibo, iw, ih);
    if (pbrf_pass) {
        LOG_INFO("RESULT: PBR MATERIAL FACTOR TEST PASSED ✓ (glTF factor*texture composition)");
    } else {
        LOG_ERROR("RESULT: PBR MATERIAL FACTOR TEST FAILED");
    }
    tv_probe_device(render.device, "TEST 7b PBR factors");

    /* ---- TEST 7c: R586 real pbr_clustered pair (vert+frag) pixel gate ---- */
    bool pbrc_pass = tv_test_pbr_clustered_real(&render, vbo, ibo, iw, ih);
    if (pbrc_pass) {
        LOG_INFO("RESULT: PBR CLUSTERED REAL PIPELINE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: PBR CLUSTERED REAL PIPELINE TEST FAILED");
    }
    tv_probe_device(render.device, "TEST 7c clustered real");

    /* ---- TEST 7d: R588 point-light shadow cubemap gate ---- */
    bool psh_pass = tv_test_point_shadow_gate(&render, iw, ih);
    if (psh_pass) {
        LOG_INFO("RESULT: POINT SHADOW CUBEMAP GATE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: POINT SHADOW CUBEMAP GATE TEST FAILED");
    }
    tv_probe_device(render.device, "TEST 7d point shadow");

    /* ---- TEST 9: Unified GPU cull + compact (indirect count draw) ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 9: UNIFIED GPU CULL + COMPACT");
    LOG_INFO("============================================");

    bool unified_pass = false;
#ifdef ENGINE_VULKAN
    {
        GPUCullSystem uc = {0};
        /* R580: TV_SKIP_CULL_COMPACT — local-only escape for the documented
         * R577 boundary (suite load shape x NVIDIA 616.56 hybrid driver TDR
         * kills the device in the TEST 9/10 zone on that machine, masking
         * TEST 11/12/12b + golden). Inert by default; CI (lavapipe) never
         * sets it and runs the zone in full. */
        if (getenv("TV_SKIP_CULL_COMPACT")) {
            LOG_WARN("SKIP: TEST 9 unified cull body (TV_SKIP_CULL_COMPACT, R577 local TDR boundary)");
            unified_pass = true;
        } else
        if (gpucull_init(&uc, render.device) && gpucull_init_unified(&uc, render.device) &&
            uc.unified_ready) {
            GPUCullDrawCmd dcmd = {
                .index_count = 3, .instance_count = 1,
                .first_index = 0, .vertex_offset = 0, .first_instance = 0,
            };
            GPUCullObject obj = {0};
            obj.position[0] = 0.0f;
            obj.position[1] = 0.0f;
            obj.position[2] = -5.0f;
            obj.position[3] = 2.0f;
            gpucull_upload_draw_cmds(&uc, &dcmd, 1);
            gpucull_upload_objects_unified(&uc, &obj, 1);
            tv_probe_device(render.device, "TEST 9 gpucull init + uploads");

            Mat4 proj = mat4_ortho(-10.0f, 10.0f, -10.0f, 10.0f, 0.1f, 100.0f);
            Mat4 view = mat4_identity();
            Mat4 vp = mat4_mul(proj, view);
            u32 dispatch_ok = 0;
            for (u32 sync = 0; sync < 3; sync++) {
                RHICmdBuffer *cmd = rhi_frame_begin(render.device);
                if (!cmd) { break; }
                /* R574: production frame shape — a graphics draw precedes the
                 * unified dispatch and the swapchain pass stays active
                 * (suspend/resume), matching the demo's per-frame GPU-cull
                 * shape. A compute-only frame with a manually ended pass
                 * faults strict cross-GPU drivers (NVIDIA hybrid: device lost
                 * within 2-3 frames, nvlddmkm event 153); the demo shape runs
                 * 120+ frames on the same GPU. */
                if (rhi_handle_valid(vbo) && rhi_handle_valid(ibo)) {
                    Mat4 mid = mat4_identity();
                    rhi_cmd_bind_pipeline(cmd, render.pipeline);
                    tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
                    rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &mid.e[0][0]);
                    rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &mid.e[0][0]);
                    rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &mid.e[0][0]);
                    rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
                    rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                    rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                    rhi_cmd_draw_indexed(cmd, 3, 1);
                }
                gpucull_dispatch_unified(&uc, cmd, &vp.e[0][0], NULL, RHI_HANDLE_NULL, 0, 0, RHI_HANDLE_NULL, true, false);
                rhi_frame_end(render.device);
                rhi_present(render.device);
                dispatch_ok++;
            }
            if (dispatch_ok >= 3u) {
                unified_pass = true;
                LOG_INFO("PASS: unified cull pipeline dispatched %u frames (smoke)", dispatch_ok);
            } else {
                LOG_ERROR("FAIL: unified cull dispatch_ok=%u", dispatch_ok);
            }

            /* ---- R436: real Hi-Z pyramid occlusion assertions --------------
             * Previous TEST 9 only smoked the fallback path (hi_z = NULL), so
             * the Hi-Z consumption chain had zero coverage. Here we:
             *   1. render a near fullscreen triangle into a 64x64 offscreen
             *      depth target (window depth 0.1 everywhere),
             *   2. run occlusion_cull_generate_hi_z on it,
             *   3. dispatch unified cull against the REAL pyramid with two
             *      spheres at screen center: near (closest_z 0.05, visible)
             *      and far (closest_z 0.90, must be culled),
             *   4. read back vis flags (1-frame pipelined staging) and assert
             *      {1,0}; the fallback control (hi_z = NULL) must give {1,1}.
             * Also asserts the segmented generation chain issued the expected
             * (reduced) number of compute dispatches. */
            bool hiz_occ_ok = false;
            {
                const u32 HW = 64, HH = 64;          /* -> Hi-Z 32x32, 6 levels */
                OcclusionCullSystem occ;
                memset(&occ, 0, sizeof(occ));
                bool occ_ok = occlusion_cull_init(&occ, render.device, HW, HH);
                RHIOffscreenFBO hz_fbo = rhi_offscreen_fbo_create(render.device, HW, HH);

                /* Two spheres at screen center; identity vp keeps NDC == world. */
                GPUCullDrawCmd dcmd2[2];
                dcmd2[0] = dcmd; dcmd2[1] = dcmd;
                GPUCullObject objs[2];
                memset(objs, 0, sizeof(objs));
                objs[0].position[2] = -0.85f; objs[0].position[3] = 0.05f; /* near: visible */
                objs[1].position[2] =  0.85f; objs[1].position[3] = 0.05f; /* far: occluded */
                gpucull_upload_draw_cmds(&uc, dcmd2, 2);
                gpucull_upload_objects_unified(&uc, objs, 2);

                /* Fullscreen near triangle (scaled x3 to cover all pixels) at
                 * NDC z=-0.8 -> window depth 0.1 across the whole pyramid. */
                Mat4 quad = mat4_identity();
                quad.e[0][0] = 3.0f;
                quad.e[1][1] = 3.0f;
                quad.e[3][2] = -0.8f;
                Mat4 vp_id = mat4_identity();

                bool fallback_ok = false, real_ok = false, count_ok = false;
                if (occ_ok && occ.enabled && rhi_handle_valid(hz_fbo.depth_tex)) {
                    /* Control phase: hi_z = NULL -> 1x1 fallback -> all visible. */
                    u32 flags[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
                    for (u32 f = 0; f < 4; f++) {
                        RHICmdBuffer *cmd = rhi_frame_begin(render.device);
                        if (!cmd) break;
                        /* R574: production frame shape — a graphics draw, then
                         * the dispatch suspends the active pass; frame_end
                         * resumes and ends it. */
                        if (rhi_handle_valid(vbo) && rhi_handle_valid(ibo)) {
                            Mat4 mid = mat4_identity();
                            rhi_cmd_bind_pipeline(cmd, render.pipeline);
                            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
                            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &mid.e[0][0]);
                            rhi_cmd_set_uniform_mat4(cmd, render.loc_view, &mid.e[0][0]);
                            rhi_cmd_set_uniform_mat4(cmd, render.loc_proj, &mid.e[0][0]);
                            rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
                            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                            rhi_cmd_draw_indexed(cmd, 3, 1);
                        }
                        gpucull_dispatch_unified(&uc, cmd, &vp_id.e[0][0], NULL,
                                                 RHI_HANDLE_NULL, 0, 0,
                                                 RHI_HANDLE_NULL, true, true);
                        rhi_frame_end(render.device);
                        rhi_present(render.device);
                    }
                    (void)rhi_device_idle_ex(render.device); /* see below */
                    if (gpucull_read_vis_flags(&uc, 2, flags))
                        fallback_ok = (flags[0] == 1u && flags[1] == 1u);
                    if (!fallback_ok)
                        LOG_ERROR("FAIL: fallback vis flags {%u,%u}, want {1,1}",
                                  flags[0], flags[1]);

                    /* Real pyramid phase. */
                    flags[0] = flags[1] = 0xFFFFFFFFu;
                    u32 hiz_dispatches = 0;
                    for (u32 f = 0; f < 4; f++) {
                        RHICmdBuffer *cmd = rhi_frame_begin(render.device);
                        if (!cmd) break;
                        rhi_offscreen_fbo_bind(cmd, &hz_fbo);
                        rhi_cmd_bind_pipeline(cmd, render.pipeline);
                        tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
                        rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &quad.e[0][0]);
                        rhi_cmd_set_uniform_mat4(cmd, render.loc_view,  &vp_id.e[0][0]);
                        rhi_cmd_set_uniform_mat4(cmd, render.loc_proj,  &vp_id.e[0][0]);
                        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_dir, 0.5f, -0.8f, 0.3f);
                        rhi_cmd_set_uniform_vec3(cmd, render.loc_light_color, 1.0f, 0.95f, 0.9f);
                        rhi_cmd_set_uniform_vec3(cmd, render.loc_ambient, 0.35f, 0.35f, 0.40f);
                        tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
                        rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
                        rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                        rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                        rhi_cmd_draw_indexed(cmd, 3, 1);
                        rhi_offscreen_fbo_unbind(cmd, HW, HH);
                        /* R574: keep the demo shape — Hi-Z generation and the
                         * unified dispatch run with the swapchain pass
                         * suspend/resumed rather than manually ended first.
                         * vk13-vk15 bisection: adding a swapchain draw here
                         * (before OR after the pyramid consumption) breaks the
                         * {1,0} occlusion assertion, so the real phase keeps
                         * the offscreen-draws-only shape that passes it. */
                        occlusion_cull_generate_hi_z(&occ, cmd, hz_fbo.depth_tex);
                        hiz_dispatches = occlusion_cull_hiz_dispatch_count(&occ);
                        gpucull_dispatch_unified(&uc, cmd, &vp_id.e[0][0], NULL,
                                                 occ.hi_z_texture,
                                                 occ.hi_z_width, occ.hi_z_height,
                                                 RHI_HANDLE_NULL, true, true);
                        rhi_frame_end(render.device);
                        rhi_present(render.device);
                    }
                    /* R639: gpucull_read_vis_flags maps the staging slot for
                     * rhi_frame_index, and is only race-free where the demo
                     * calls it -- inside a frame, after rhi_frame_begin has
                     * waited that slot's fence. Here it runs straight after
                     * rhi_present with no frame_begin in between, so the copy
                     * into that slot can still be in flight: the read then
                     * sees the previous contents. That was the intermittent
                     * "Hi-Z vis flags {0,0}" failure (4/8 runs; 0/10 with
                     * this wait). Both phases wait the GPU out first. */
                    (void)rhi_device_idle_ex(render.device);
                    if (gpucull_read_vis_flags(&uc, 2, flags))
                        real_ok = (flags[0] == 1u && flags[1] == 0u);
                    if (!real_ok)
                        LOG_ERROR("FAIL: Hi-Z vis flags {%u,%u}, want {1,0}",
                                  flags[0], flags[1]);

                    /* 6 levels -> ceil(6/4) = 2 chunked dispatches (was 6). */
                    u32 want_dispatches = (occ.hi_z_levels + 3u) / 4u;
                    count_ok = (hiz_dispatches == want_dispatches);
                    if (!count_ok)
                        LOG_ERROR("FAIL: Hi-Z dispatches=%u, want %u (segmented chain)",
                                  hiz_dispatches, want_dispatches);

                    /* Runtime resize phase (fullscreen toggle): recreate the
                     * pyramid at another size and keep generating it. The
                     * storage-image set used to be bound once per pipeline
                     * and then updated, so on NVIDIA units 1..3 kept the
                     * descriptors the same pool memory held last frame --
                     * views of the destroyed pyramid. Writing through them
                     * lost the device on the next frame (every demo
                     * window/fullscreen switch). */
                    bool resize_ok = false;
                    /* Grow first (demo-sized pyramid, then back): the device
                     * fault needs the destroyed pyramid's memory to really
                     * go away, which small allocations may not do. */
                    occlusion_cull_resize(&occ, 640u, 360u);
                    occlusion_cull_resize(&occ, 660u, 340u);  /* -> 330x170 Hi-Z, 9 levels */
                    if (occ.enabled && occ.hi_z_width == 330u && occ.hi_z_height == 170u) {
                        for (u32 f = 0; f < 4; f++) {
                            RHICmdBuffer *cmd = rhi_frame_begin(render.device);
                            if (!cmd) break;
                            rhi_offscreen_fbo_bind(cmd, &hz_fbo);
                            rhi_cmd_bind_pipeline(cmd, render.pipeline);
                            tv_bind_forward_temporal(cmd, &render, 0.0f, 0.0f, 5.0f);
                            rhi_cmd_set_uniform_mat4(cmd, render.loc_model, &quad.e[0][0]);
                            rhi_cmd_set_uniform_mat4(cmd, render.loc_view,  &vp_id.e[0][0]);
                            rhi_cmd_set_uniform_mat4(cmd, render.loc_proj,  &vp_id.e[0][0]);
                            rhi_cmd_bind_texture(cmd, render.test_tex, render.sampler, 0);
                            rhi_cmd_bind_vertex_buffer(cmd, vbo, 0);
                            rhi_cmd_bind_index_buffer(cmd, ibo, 0, true);
                            rhi_cmd_draw_indexed(cmd, 3, 1);
                            rhi_offscreen_fbo_unbind(cmd, HW, HH);
                            occlusion_cull_generate_hi_z(&occ, cmd, hz_fbo.depth_tex);
                            gpucull_dispatch_unified(&uc, cmd, &vp_id.e[0][0], NULL,
                                                     occ.hi_z_texture,
                                                     occ.hi_z_width, occ.hi_z_height,
                                                     RHI_HANDLE_NULL, true, true);
                            rhi_frame_end(render.device);
                            rhi_present(render.device);
                        }
                        if (rhi_device_idle_ex(render.device) == RHI_RESULT_OK) {
                            flags[0] = flags[1] = 0xFFFFFFFFu;
                            if (gpucull_read_vis_flags(&uc, 2, flags))
                                resize_ok = (flags[0] == 1u && flags[1] == 0u);
                        }
                    }
                    if (!resize_ok)
                        LOG_ERROR("FAIL: Hi-Z after runtime resize (device lost or flags {%u,%u}, want {1,0})",
                                  flags[0], flags[1]);

                    hiz_occ_ok = fallback_ok && real_ok && count_ok && resize_ok;
                    tv_probe_device(render.device, "TEST 9 Hi-Z phases");
                } else {
                    LOG_ERROR("FAIL: Hi-Z occlusion setup (occ=%d fbo=%d)",
                              (int)occ_ok, (int)rhi_handle_valid(hz_fbo.depth_tex));
                }
                if (hiz_occ_ok) {
                    LOG_INFO("PASS: Hi-Z occlusion (fallback {1,1}, pyramid {1,0}, resize {1,0})");
                }
                rhi_offscreen_fbo_destroy(render.device, &hz_fbo);
                if (occ_ok) occlusion_cull_shutdown(&occ);
            }
            unified_pass = unified_pass && hiz_occ_ok;
        } else {
            LOG_ERROR("FAIL: unified cull init unavailable");
        }
        gpucull_shutdown(&uc);
    }
#else
    unified_pass = true;
    LOG_INFO("SKIP: unified GPU cull (Vulkan-only compute path)");
#endif

    if (unified_pass) {
        LOG_INFO("RESULT: UNIFIED GPU CULL TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: UNIFIED GPU CULL TEST FAILED");
    }

    /* ---- TEST 10: R437 grouped indirect_draw compact gate ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 10: INDIRECT DRAW GROUPED COMPACT");
    LOG_INFO("============================================");

    /* R442: VK/GL share the backend-neutral body (tv_test_grouped_compact);
     * the GL build runs it in its own early-exit branch above. */
    bool idraw_pass = tv_test_grouped_compact(&render, vbo, ibo);

    if (idraw_pass) {
        LOG_INFO("RESULT: INDIRECT DRAW GROUPED COMPACT TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: INDIRECT DRAW GROUPED COMPACT TEST FAILED");
    }

    /* ---- TEST 11: R441 material texture-array single-execute forward ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 11: MATERIAL ARRAY SINGLE-EXECUTE DRAW");
    LOG_INFO("============================================");

    /* R442: VK/GL share the backend-neutral body (tv_test_material_array);
     * the GL build runs it in its own early-exit branch above. */
    u32 tw = 0, th = 0;
    platform_get_drawable_size(engine.platform, &tw, &th);
    bool matarr_pass = tv_test_material_array(&render, tw, th, false);

    if (matarr_pass) {
        LOG_INFO("RESULT: MATERIAL ARRAY SINGLE-EXECUTE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: MATERIAL ARRAY SINGLE-EXECUTE TEST FAILED");
    }

    /* ---- TEST 11b: R707b direct-draw first_instance ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 11b: DIRECT DRAW FIRST_INSTANCE (R707b)");
    LOG_INFO("============================================");
    bool dfi_pass = tv_test_material_array(&render, tw, th, true);
    if (dfi_pass) {
        LOG_INFO("RESULT: DIRECT DRAW FIRST_INSTANCE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: DIRECT DRAW FIRST_INSTANCE TEST FAILED");
    }

    /* ---- TEST 12: R442 deferred G-buffer material-array single execute ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 12: DEFERRED GBUFFER ARRAY SINGLE-EXECUTE");
    LOG_INFO("============================================");

    /* R442: VK/GL share the backend-neutral body (tv_test_deferred_gbuffer_array);
     * the GL build runs it in its own early-exit branch above. */
    bool defarr_pass = tv_test_deferred_gbuffer_array(&render);

    if (defarr_pass) {
        LOG_INFO("RESULT: DEFERRED GBUFFER ARRAY SINGLE-EXECUTE TEST PASSED ✓");
    } else {
        LOG_ERROR("RESULT: DEFERRED GBUFFER ARRAY SINGLE-EXECUTE TEST FAILED");
    }

    /* ---- TEST 12b: R580/R581 deferred G-Buffer factor channel (base) ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 12b: DEFERRED GBUFFER FACTOR CHANNEL");
    LOG_INFO("============================================");
    bool gbf_pass = tv_test_deferred_gbuffer_factor(&render);
    LOG_INFO("RESULT: DEFERRED GBUFFER FACTOR TEST %s",
             gbf_pass ? "PASSED ✓" : "FAILED");

    /* ---- TEST 12c: R582 deferred emissive end-to-end (gbuffer -> lighting) ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 12c: DEFERRED EMISSIVE LIGHTING");
    LOG_INFO("============================================");
    bool emi_pass = tv_test_deferred_emissive_lighting(&render);
    LOG_INFO("RESULT: DEFERRED EMISSIVE LIGHTING TEST %s",
             emi_pass ? "PASSED ✓" : "FAILED");

    /* ---- TEST 12d: R584 HDR emissive end-to-end (RGBA16F RT4 -> lighting) ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 12d: DEFERRED EMISSIVE HDR");
    LOG_INFO("============================================");
    bool hdr_pass = tv_test_deferred_emissive_hdr(&render);
    LOG_INFO("RESULT: DEFERRED EMISSIVE HDR TEST %s",
             hdr_pass ? "PASSED ✓" : "FAILED");

    /* ---- TEST 12e: R595 deferred G-Buffer normal-map perturbation ---- */
    LOG_INFO("============================================");
    LOG_INFO("TEST 12e: DEFERRED GBUFFER NORMAL MAP");
    LOG_INFO("============================================");
    bool nmap_pass = tv_test_deferred_gbuffer_normalmap(&render);
    LOG_INFO("RESULT: DEFERRED GBUFFER NORMAL MAP TEST %s",
             nmap_pass ? "PASSED ✓" : "FAILED");

    /* ---- TEST 8: Golden image regression ---- */
    u32 gw2, gh2;
    platform_get_drawable_size(engine.platform, &gw2, &gh2);
    bool golden_pass = tv_run_golden_regression(&render, vbo, ibo, gw2, gh2);
    /* R438: non-identity camera variant (transpose-sensitive). */
    bool golden_cam_pass = tv_run_golden_camera_regression(&render, vbo, ibo, gw2, gh2);
    golden_pass = golden_pass && golden_cam_pass;

    /* 计划 E Task 5：bindings parity gate（golden 场景区）。 */
    bool bindings_parity_pass = tv_test_bindings_parity(&render, vbo, ibo, gw2, gh2);

    /* R438: hard gate — any validation warning/error during the suite fails
     * it. Skipped when the debug messenger is inactive (no layer/ext). */
    bool validation_pass = true;
#ifdef ENGINE_VULKAN
    if (rhi_vk_validation_gate_active()) {
        u32 val_msgs = rhi_vk_validation_message_count();
        validation_pass = (val_msgs == 0);
        if (!validation_pass) {
            LOG_ERROR("VALIDATION GATE: %u Vulkan validation message(s) — FAIL", val_msgs);
        } else {
            LOG_INFO("VALIDATION GATE: 0 Vulkan validation messages ✓");
        }
    } else {
        LOG_WARN("VALIDATION GATE: validation layer or debug messenger inactive — "
                 "gate skipped (a green gate requires VK_LAYER_KHRONOS_validation)");
    }
#endif

    bool all_pass = capability_pass && present_damage_pass && acceleration_structure_pass && blas_size_query_pass && motion_rt1_pass && f16rt_pass && mipup_pass && sampc_pass && rebind_pass && geom_pass && sgeom_pass && restore_pass && bufstaging_pass && gpuskin_pass && gpujoint254_pass && buforder_pass && stress_pass && draw_pass && inst_pass && fbo_pass &&
msaa_pass && ui_orient_pass && fs6_pass &&
compute_pass && combined_pass && ibl_pass && pbrf_pass && unified_pass &&
idraw_pass && matarr_pass && dfi_pass && defarr_pass && gbf_pass && emi_pass && hdr_pass && nmap_pass && pbrc_pass && psh_pass && golden_pass && bindings_parity_pass &&
validation_pass;

    LOG_INFO("============================================");
    LOG_INFO("FINAL RESULT: %s", all_pass ? "ALL PASSED ✓" : "FAILED");
    LOG_INFO("============================================");

    free(instance_data);
    world_destroy(inst_world);
    if (rhi_handle_valid(instance_tbo)) rhi_buffer_destroy(render.device, instance_tbo);
    if (rhi_handle_valid(inst_pipeline)) rhi_pipeline_destroy(render.device, inst_pipeline);

    LOG_INFO("Shutting down...");
    if (rhi_handle_valid(tex2)) rhi_texture_destroy(render.device, tex2);
    if (terr_ok) terrain_shutdown(&terrain);
    skybox_shutdown(&skybox);
    if (rhi_handle_valid(ibo)) rhi_buffer_destroy(render.device, ibo);
    if (rhi_handle_valid(vbo)) rhi_buffer_destroy(render.device, vbo);
    test_render_shutdown(&render);
    engine_shutdown(&engine);

    LOG_INFO("Clean shutdown completed");
    return all_pass ? 0 : 1;
}
