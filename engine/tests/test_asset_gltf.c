/* test_asset_gltf.c — glTF loader input validation (R390)
 *
 * asset.c had no test coverage. It called cgltf_parse + cgltf_load_buffers and
 * went straight to reading vertex data, skipping cgltf_validate — the only step
 * that checks an accessor's span against its bufferView and a bufferView against
 * its buffer. Those are exactly the invariants cgltf_buffer_data and the
 * attribute loops assume.
 *
 * The malicious models below are generated at run time rather than committed as
 * binary fixtures, so what each one attacks stays readable. Every attribute loop
 * runs before the first rhi_buffer_create, so the out-of-bounds read reproduces
 * with stub RHI symbols and dev = NULL.
 */

#include "test_framework.h"
#include <asset/asset.h>
#include <asset/async_loader.h>
#include <asset/vfs.h>
#include <scene/scene_serial.h> /* R612: BSCN_RES_MESH manifest entry types */
#include <rhi/rhi.h>
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ---- RHI stubs (link-only) ---- */

RHIDevice *g_current_device = NULL;

static RHIBuffer  s_null_buffer  = {0};
static RHITexture s_null_texture = {0};
static u32 g_texture_create_count = 0;

/* R426: capture the last index-buffer payload so sparse-index tests can
 * verify topology without a real GPU. */
static u32 g_last_ib[64];
static u32 g_last_ib_count = 0;

/* R612: rebuild tests enable a capturing fake that snapshots each created
 * buffer's descriptor + payload and returns valid handles. */
#define GEOM_CAP_MAX 8
static struct { u32 usage; usize size; u8 data[512]; } g_geom_cap[GEOM_CAP_MAX];
static u32 g_geom_cap_count = 0;
static bool g_geom_capture = false;
static u32 g_geom_destroy_count = 0;

RHIBuffer rhi_buffer_create(RHIDevice *dev, const RHIBufferDesc *desc) {
    (void)dev;
    if (desc && desc->usage == RHI_BUFFER_USAGE_INDEX && desc->initial_data &&
        desc->size <= sizeof(g_last_ib)) {
        memcpy(g_last_ib, desc->initial_data, desc->size);
        g_last_ib_count = (u32)(desc->size / sizeof(u32));
    }
    /* R612: rebuild tests enable a capturing fake that snapshots each created
     * buffer's payload and returns valid handles. */
    if (g_geom_capture && desc && g_geom_cap_count < GEOM_CAP_MAX &&
        desc->size <= sizeof(g_geom_cap[0].data)) {
        g_geom_cap[g_geom_cap_count].usage = (u32)desc->usage;
        g_geom_cap[g_geom_cap_count].size = desc->size;
        if (desc->initial_data)
            memcpy(g_geom_cap[g_geom_cap_count].data, desc->initial_data,
                   desc->size);
        g_geom_cap_count++;
        RHIBuffer h = { g_geom_cap_count, 1u };
        return h;
    }
    return s_null_buffer;
}
void rhi_buffer_destroy(RHIDevice *dev, RHIBuffer buf) {
    (void)dev;
    if (g_geom_capture && rhi_handle_valid(buf)) g_geom_destroy_count++;
}
void rhi_buffer_update(RHIDevice *dev, RHIBuffer buf, const void *data, usize size) {
    (void)dev; (void)buf; (void)data; (void)size;
}
void rhi_buffer_update_region(RHIDevice *dev, RHIBuffer buf, usize offset,
                              const void *data, usize size) {
    (void)dev; (void)buf; (void)offset; (void)data; (void)size;
}
/* R612: link-only — the geometry reader adapter references it; these tests
 * never drive a readback. */
bool rhi_buffer_read(RHIDevice *dev, RHIBuffer buf, void *dst, usize offset,
                     usize size) {
    (void)dev; (void)buf; (void)dst; (void)offset; (void)size;
    return false;
}
u32 rhi_frame_index(RHIDevice *dev) { (void)dev; return 0u; }
RHITexture rhi_texture_create(RHIDevice *dev, const RHITextureDesc *desc) {
    (void)dev; (void)desc;
    g_texture_create_count++;
    return s_null_texture;
}
void rhi_texture_destroy(RHIDevice *dev, RHITexture tex) { (void)dev; (void)tex; }

/* Async loader stubs: asset.c's async entry points are not exercised here, but
 * they must resolve at link time. */
u64 async_loader_request(const char *path, AsyncLoadCallback callback, void *user_data) {
    (void)path; (void)callback; (void)user_data; return 0u;
}
u64 async_loader_request_texture(const char *path, AsyncLoadCallback callback,
                                 void *user_data, i32 priority) {
    (void)path; (void)callback; (void)user_data; (void)priority; return 0u;
}

/* ---- helpers ---- */

/* R444: per-pid path — parallel ctest trees raced on the fixed name.
 * Function-backed macro keeps every use site unchanged (static buffer). */
static const char *gltf_tmp_path(void)
{
    static char b[128];
    return test_tmp(b, sizeof b, "test_asset_gltf.gltf");
}
#define TMP_GLTF gltf_tmp_path()

static bool write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    usize n = strlen(text);
    bool ok = fwrite(text, 1, n, f) == n;
    fclose(f);
    return ok;
}

/* A 36-byte buffer holds exactly 3 VEC3 floats; every model below declares far
 * more than that so the mismatch is unambiguous. */
static const char *BUF36 =
    "\"buffers\":[{\"byteLength\":36,\"uri\":\"data:application/octet-stream;base64,"
    "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA\"}]";

/* ---- tests ---- */

/* R466: callers commonly create AssetCtx on the stack. Initialization must
 * reset every field so a stale VFS pointer cannot redirect later asset loads. */
TEST(asset_ctx_init_clears_vfs)
{
    AssetCtx ctx;
    ctx.device = (RHIDevice *)(usize)1;
    ctx.vfs = (VFS *)(usize)1;

    asset_ctx_init(&ctx, NULL);

    ASSERT_TRUE(ctx.device == NULL);
    ASSERT_TRUE(ctx.vfs == NULL);
}

/* R390: accessor count far beyond its bufferView. Pre-fix the POSITION loop read
 * 200000 * 12 bytes out of a 36-byte heap block (ASan: READ of size 12 after a
 * 36-byte region). */
TEST(gltf_rejects_accessor_count_past_buffer_view)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":200000,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "%s}", BUF36);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R390: accessor byteOffset placing an otherwise-small span past the view end. */
TEST(gltf_rejects_accessor_offset_past_buffer_view)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"byteOffset\":1000000,"
             "\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "%s}", BUF36);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R390: bufferView extending past the end of its buffer. */
TEST(gltf_rejects_buffer_view_past_buffer)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":24,\"byteLength\":500000}],"
             "%s}", BUF36);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R390: index accessor count past its view — the index loop is separate from the
 * attribute loops, so it needs its own case. */
TEST(gltf_rejects_index_count_past_buffer_view)
{
    char json[1280];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
             "\"indices\":1}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":1,\"componentType\":5125,"
             "\"count\":100000,\"type\":\"SCALAR\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":12}],"
             "%s}", BUF36);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R411: cgltf_size counts are file-controlled but the loader stores counts in
 * u32 and allocates count*sizeof(Vertex/Index). Reject extreme declarations
 * before casts or allocations, even if cgltf_validate accepts the JSON shape. */
TEST(gltf_rejects_extreme_accessor_count_before_alloc)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":10000001,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "%s}", BUF36);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* A 40-byte buffer: large enough that a 3xVEC3 span still fits after being
 * nudged off alignment, so the misaligned cases below pass cgltf_validate's size
 * checks and reach the actual load. */
static const char *BUF40 =
    "\"buffers\":[{\"byteLength\":40,\"uri\":\"data:application/octet-stream;base64,"
    "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAA==\"}]";

/* R391-A: accessor byteOffset of 2 is not a multiple of the 4-byte component
 * size. The span still fits the view, so pre-fix this passed cgltf_validate and
 * the POSITION loop then did a misaligned f32 load (UBSan: "load of misaligned
 * address ... requires 4 byte alignment"). */
TEST(gltf_rejects_misaligned_accessor_offset)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"byteOffset\":2,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":40}],"
             "%s}", BUF40);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R391-A: the misalignment can equally come from the bufferView, so the check
 * has to look at the sum rather than the accessor's own offset. */
TEST(gltf_rejects_misaligned_buffer_view_offset)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":2,\"byteLength\":38}],"
             "%s}", BUF40);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R391-A: an index accessor's misalignment is read by cgltf_calc_index_bound
 * inside cgltf_validate, which is why the alignment check has to run first.
 * Pre-fix this was a misaligned unsigned short load reached from validate. */
TEST(gltf_rejects_misaligned_index_accessor)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
             "\"indices\":1}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":1,\"byteOffset\":1,\"componentType\":5123,"
             "\"count\":3,\"type\":\"SCALAR\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":40}],"
             "%s}", BUF40);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* A well-formed model must still load, or the guard above would be a silent
 * regression in model loading — the success branch is otherwise untested. */
TEST(gltf_accepts_well_formed_model)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "%s}", BUF36);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    bool loaded = asset_load_gltf(&ctx, TMP_GLTF, &scene);
    ASSERT_TRUE(loaded);
    ASSERT_EQ(scene.node_count, 1u);
    ASSERT_EQ(scene.mesh_count, 1u);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

/* R415: node with a skin and JOINTS_0 but NO WEIGHTS_0, followed by a plain
 * mesh. The old counting pass classified the first primitive as skinned
 * (total_skinned=1, total_meshes=1) while the fill pass took the Mesh branch
 * for it (jnt && wgt required) — the second mesh then wrote meshes[1] past a
 * 1-element allocation (heap overflow). Post-fix both primitives classify as
 * plain meshes and mesh_count fits the allocation exactly. */
TEST(gltf_skinned_node_without_weights_no_overflow)
{
    char b64[113];
    memset(b64, 'A', 112); /* 84 zero bytes -> 112 base64 chars, no padding */
    b64[112] = '\0';
    char json[2048];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0,1]}],"
             "\"nodes\":[{\"mesh\":0,\"skin\":0},{\"mesh\":1},{}],"
             "\"skins\":[{\"joints\":[2]}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"JOINTS_0\":1}}]},"
             "{\"primitives\":[{\"attributes\":{\"POSITION\":2}}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":1,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
             "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":["
             "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12},"
             "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":36}],"
             "\"buffers\":[{\"byteLength\":84,\"uri\":\"data:application/octet-stream;base64,%s\"}]}",
             b64);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.mesh_count, 2u);
    ASSERT_EQ(scene.skinned_mesh_count, 0u);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

/* R415: cgltf_validate does not check accessor component_type, so a MAT4
 * inverse-bind accessor declared as UNSIGNED_BYTE passed validation and was
 * then memcpy'd as 16 f32 per joint — a 4x over-read of the real bytes.
 * Post-fix the loader converts non-float data through cgltf instead. */
TEST(gltf_non_float_inverse_bind_converted)
{
    char b64[25];
    memset(b64, 'A', 24); /* 18 zero bytes -> 24 base64 chars, no padding */
    b64[24] = '\0';
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{}],"
             "\"skins\":[{\"joints\":[0],\"inverseBindMatrices\":0}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5121,"
             "\"count\":1,\"type\":\"MAT4\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":16}],"
             "\"buffers\":[{\"byteLength\":18,\"uri\":\"data:application/octet-stream;base64,%s\"}]}",
             b64);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.joint_count, 1u);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

/* R415: same class of bug in the vertex path — POSITION declared as
 * UNSIGNED_BYTE was memcpy'd as 12 bytes/vertex out of a 3-byte/vertex span.
 * Post-fix it is converted through cgltf_accessor_read_float. */
TEST(gltf_non_float_position_converted)
{
    char b64[17];
    memset(b64, 'A', 16); /* 12 zero bytes -> 16 base64 chars, no padding */
    b64[16] = '\0';
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5121,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":9}],"
             "\"buffers\":[{\"byteLength\":12,\"uri\":\"data:application/octet-stream;base64,%s\"}]}",
             b64);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.mesh_count, 1u);
    ASSERT_EQ(scene.meshes[0].vertex_count, 3u);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

/* R415: external buffer URIs went to cgltf_load_buffers unchecked (the R353
 * gltf_uri_safe guard only covered image URIs). A "../" escape must be
 * rejected before any file outside the asset directory is read. */
TEST(gltf_rejects_traversal_buffer_uri)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "\"buffers\":[{\"byteLength\":36,\"uri\":\"../r415_evil.bin\"}]}");
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

/* R431 again, now on the URI guard: backslash and drive-letter URIs are
 * rejected outright. On Windows '\\' is a separator and "C:" a drive, so
 * fopen would follow them; the VFS refuses both too. On POSIX each URI below
 * also exists as a real 36-byte file (a backslash or colon is an ordinary
 * filename byte there), and the same bytes load under a plain name, so the
 * rejection can only come from the guard, not from a missing buffer. */
static void gltf_buffer_json(char *json, usize cap, const char *uri)
{
    snprintf(json, cap,
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "\"buffers\":[{\"byteLength\":36,\"uri\":\"%s\"}]}",
             uri);
}

static bool write_bin(const char *path, const void *data, usize n);

TEST(gltf_rejects_backslash_buffer_uri)
{
    static const f32 k_triangle[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    static const char *const k_json_uris[] = {"..\\\\r431_evil.bin",
                                              "sub\\\\..\\\\..\\\\x.bin",
                                              "C:evil.bin", "r431\\\\evil.bin"};
#if !defined(_WIN32)
    static const char *const k_file_names[] = {NULL, NULL, "C:evil.bin", "r431\\evil.bin"};
#endif
    char dir[128];
    snprintf(dir, sizeof dir, "%s", TMP_GLTF);
    *(strrchr(dir, '/') + 1) = '\0';
    char json[1024];
    char bin_path[256];
    AssetCtx ctx;
    Scene scene;

    snprintf(bin_path, sizeof bin_path, "%sr431_plain.bin", dir);
    ASSERT_TRUE(write_bin(bin_path, k_triangle, sizeof k_triangle));
    gltf_buffer_json(json, sizeof json, "r431_plain.bin");
    ASSERT_TRUE(write_text(TMP_GLTF, json));
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    asset_scene_free(&ctx, &scene);
    remove(bin_path);

    for (u32 i = 0; i < 4u; i++) {
#if !defined(_WIN32)
        if (k_file_names[i]) {
            snprintf(bin_path, sizeof bin_path, "%s%s", dir, k_file_names[i]);
            ASSERT_TRUE(write_bin(bin_path, k_triangle, sizeof k_triangle));
        }
#endif
        gltf_buffer_json(json, sizeof json, k_json_uris[i]);
        ASSERT_TRUE(write_text(TMP_GLTF, json));
        asset_ctx_init(&ctx, NULL);
        ctx.vfs = NULL;
        memset(&scene, 0, sizeof(scene));
        ASSERT_FALSE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
        remove(TMP_GLTF);
#if !defined(_WIN32)
        if (k_file_names[i]) remove(bin_path);
#endif
    }
}

/* R422: cgltf percent-decodes a buffer uri AFTER combining it with the gltf
 * directory (cgltf_decode_uri in cgltf_load_buffer_file), so a uri with no
 * literal ".." can still traverse: "%2e%2e/" decodes to "../" once the raw-text
 * check has already passed. Percent-encoding is now rejected outright. */
TEST(gltf_rejects_percent_encoded_buffer_uri)
{
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
             "\"buffers\":[{\"byteLength\":36,\"uri\":\"%%2e%%2e/%%2e%%2e/etc/passwd\"}]}");
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(!asset_load_gltf(&ctx, TMP_GLTF, &scene));
    remove(TMP_GLTF);
}

static bool write_bin(const char *path, const void *data, usize n) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    return ok;
}

#if !defined(ENGINE_PLATFORM_WINDOWS)
static bool make_deep_dir(char *dir, usize cap, char *base, usize base_cap,
                          usize target_len) {
    test_tmp(base, base_cap, "r474_gltf_tex");
    for (char *c = base; *c; c++) if (*c == '\\') *c = '/';
    if (TEST_MKDIR(base) != 0) return false;
    int n = snprintf(dir, cap, "%s/", base);
    if (n < 0 || (usize)n >= cap || (usize)n > target_len) return false;
    /* Windows path limit: _mkdir fails past ~260 chars, so keep the deepest
     * created path comfortably inside the limit. The test still exercises a
     * 510-char image URI (VFS_MAX_PATH join). */
    usize win_cap = 240u;
    while ((usize)n < target_len && (usize)n < win_cap) {
        usize remaining = target_len - (usize)n;
        if (remaining < 2) return false;
        usize part_len = remaining - 1;
        if (part_len > 100) part_len = 100;
        memset(dir + n, 'a', part_len);
        n += (int)part_len;
        dir[n++] = '/';
        dir[n] = '\0';
        if (TEST_MKDIR(dir) != 0) return false;
    }
    return true;
}

static void remove_deep_dir(char *dir, const char *base) {
    usize len = strlen(dir);
    if (len > 0 && dir[len - 1] == '/') dir[len - 1] = '\0';
    for (;;) {
        TEST_RMDIR(dir);
        if (strcmp(dir, base) == 0) break;
        char *slash = strrchr(dir, '/');
        if (!slash) break;
        *slash = '\0';
    }
}
#endif

static void put_f32(u8 *dst, f32 v) { memcpy(dst, &v, sizeof(v)); }
static void put_u16(u8 *dst, u16 v) { memcpy(dst, &v, sizeof(v)); }
static void put_u8v(u8 *dst, u8 a, u8 b, u8 c, u8 d) {
    dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
}

/* R422: the memcpy fast path in gltf_read_vec3_attr ignored acc->is_sparse —
 * a sparse float VEC3 POSITION read the base data only, silently dropping the
 * sparse overrides. Sparse accessors now take cgltf's conversion path (which
 * applies them), so the mesh AABB must reflect the override, not the base. */
TEST(gltf_sparse_position_applies_overrides)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_r422_sparse.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* [0..36)  base POSITION: (1,0,0),(0,1,0),(0,0,1)
     * [36..38) sparse index u16: 0        [38..40) pad
     * [40..52) sparse value VEC3 f32: (9,9,9) */
    u8 buf[52];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 0, 1.0f);
    put_f32(buf + 16, 1.0f);
    put_f32(buf + 32, 1.0f);
    put_u16(buf + 36, 0u);
    put_f32(buf + 40, 9.0f);
    put_f32(buf + 44, 9.0f);
    put_f32(buf + 48, 9.0f);
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1280];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":3,\"type\":\"VEC3\",\"sparse\":{\"count\":1,"
             "\"indices\":{\"bufferView\":1,\"componentType\":5123},"
             "\"values\":{\"bufferView\":2}}}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":4},"
             "{\"buffer\":0,\"byteOffset\":40,\"byteLength\":12}],"
             "\"buffers\":[{\"byteLength\":52,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.mesh_count, 1u);
    /* Vertex 0 must be the sparse override (9,9,9), not the base (1,0,0). */
    ASSERT_FLOAT_EQ(scene.meshes[0].aabb_max.e[0], 9.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.meshes[0].aabb_max.e[1], 9.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.meshes[0].aabb_max.e[2], 9.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.meshes[0].aabb_min.e[0], 0.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* R422: WEIGHTS_0 is legally normalized UNSIGNED_BYTE (glTF skinning). The
 * read must go through cgltf (which honours normalized) and the raw-memcpy
 * fallback must stay guarded to float data — this skinned mesh must load with
 * exactly one skinned mesh and no reinterpretation of the weight bytes. */
TEST(gltf_normalized_u8_weights_load_safely)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_r422_weights.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* [0..36)  POSITION 3xVEC3 f32: (1,0,0),(0,1,0),(0,0,1)
     * [36..48) JOINTS_0 3xVEC4 u8: {0,0,0,0} each
     * [48..60) WEIGHTS_0 3xVEC4 u8 normalized: {255,0,0,0} each */
    u8 buf[60];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 0, 1.0f);
    put_f32(buf + 16, 1.0f);
    put_f32(buf + 32, 1.0f);
    for (u32 v = 0; v < 3; v++) {
        put_u8v(buf + 36 + v * 4, 0u, 0u, 0u, 0u);
        put_u8v(buf + 48 + v * 4, 255u, 0u, 0u, 0u);
    }
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1280];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],"
             "\"nodes\":[{\"mesh\":0,\"skin\":0},{}],"
             "\"skins\":[{\"joints\":[1]}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{"
             "\"POSITION\":0,\"JOINTS_0\":1,\"WEIGHTS_0\":2}}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":1,\"componentType\":5121,\"count\":3,\"type\":\"VEC4\"},"
             "{\"bufferView\":2,\"componentType\":5121,\"normalized\":true,"
             "\"count\":3,\"type\":\"VEC4\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12},"
             "{\"buffer\":0,\"byteOffset\":48,\"byteLength\":12}],"
             "\"buffers\":[{\"byteLength\":60,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.skinned_mesh_count, 1u);
    ASSERT_EQ(scene.mesh_count, 0u);
    /* R613: the vertex count is recorded (the BSCN skinned-geometry save
     * path sizes its staging from it). */
    ASSERT_EQ(scene.skinned_meshes[0].vertex_count, 3u);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* R415: the memoized-DFS rewrite of scene_compute_world_transforms must give
 * the same results as the old iterate-until-stable loop when children precede
 * their parents in nodes[] (glTF does not guarantee parent-first order). */
TEST(scene_world_transforms_child_before_parent)
{
    Scene scene;
    memset(&scene, 0, sizeof(scene));
    SceneNode nodes[3];
    memset(nodes, 0, sizeof(nodes));
    scene.nodes = nodes;
    scene.node_count = 3;
    nodes[0].parent_index = 1; /* grandchild sits at the lowest index */
    nodes[0].local_transform = mat4_translation(1.0f, 0.0f, 0.0f);
    nodes[1].parent_index = 2;
    nodes[1].local_transform = mat4_translation(0.0f, 2.0f, 0.0f);
    nodes[2].parent_index = UINT32_MAX;
    nodes[2].local_transform = mat4_translation(0.0f, 0.0f, 3.0f);

    scene_compute_world_transforms(&scene);

    /* Translations compose additively; translation lives in e[3][0..2]. */
    ASSERT_FLOAT_EQ(nodes[2].world_transform.e[3][0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[2].world_transform.e[3][1], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[2].world_transform.e[3][2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[1].world_transform.e[3][0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[1].world_transform.e[3][1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[1].world_transform.e[3][2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[0].world_transform.e[3][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[0].world_transform.e[3][1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[0].world_transform.e[3][2], 3.0f, 1e-6f);
}

/* R415: a parent cycle (malformed scene) must terminate deterministically —
 * the visited-state DFS breaks the cycle by treating the re-entered node as
 * its own root. */
TEST(scene_world_transforms_parent_cycle_terminates)
{
    Scene scene;
    memset(&scene, 0, sizeof(scene));
    SceneNode nodes[2];
    memset(nodes, 0, sizeof(nodes));
    scene.nodes = nodes;
    scene.node_count = 2;
    nodes[0].parent_index = 1;
    nodes[0].local_transform = mat4_translation(1.0f, 0.0f, 0.0f);
    nodes[1].parent_index = 0;
    nodes[1].local_transform = mat4_translation(0.0f, 1.0f, 0.0f);

    scene_compute_world_transforms(&scene); /* must not hang */

    ASSERT_FLOAT_EQ(nodes[0].world_transform.e[3][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[0].world_transform.e[3][1], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[1].world_transform.e[3][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(nodes[1].world_transform.e[3][1], 1.0f, 1e-6f);
}

/* R426: sparse primitive indices — the raw 8/16/32 reads only saw the base
 * data, silently dropping the sparse overrides (wrong topology). Sparse
 * accessors now go through cgltf_accessor_read_index (sparse-aware). Base
 * indices are (0,1,2); the sparse override rewrites index 2 to 0. */
TEST(gltf_sparse_indices_change_topology)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_r426_sparse_idx.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* [0..36)  POSITION 3xVEC3 f32: (1,0,0),(0,1,0),(0,0,1)
     * [36..42) base indices 3xu16: 0,1,2
     * [42..44) sparse index u16: 2
     * [44..46) sparse value u16: 0 */
    u8 buf[46];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 0, 1.0f);
    put_f32(buf + 16, 1.0f);
    put_f32(buf + 32, 1.0f);
    put_u16(buf + 36, 0u);
    put_u16(buf + 38, 1u);
    put_u16(buf + 40, 2u);
    put_u16(buf + 42, 2u); /* sparse: element 2 ... */
    put_u16(buf + 44, 0u); /* ... becomes 0 */
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1536];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
             "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
             "\"indices\":1}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":1,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\","
             "\"sparse\":{\"count\":1,\"indices\":{\"bufferView\":2,"
             "\"componentType\":5123},\"values\":{\"bufferView\":3}}}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":6},"
             "{\"buffer\":0,\"byteOffset\":42,\"byteLength\":2},"
             "{\"buffer\":0,\"byteOffset\":44,\"byteLength\":2}],"
             "\"buffers\":[{\"byteLength\":46,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    g_last_ib_count = 0;
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.mesh_count, 1u);
    ASSERT_EQ(scene.meshes[0].index_count, 3u);
    /* Topology must reflect the sparse override: (0,1,0), not base (0,1,2). */
    ASSERT_EQ(g_last_ib_count, 3u);
    ASSERT_EQ(g_last_ib[0], 0u);
    ASSERT_EQ(g_last_ib[1], 1u);
    ASSERT_EQ(g_last_ib[2], 0u);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* R426: sparse animation sampler OUTPUT — the float fast path memcpy'd
 * values[k*comp+c] from the base data, silently dropping sparse overrides.
 * Base outputs are zero; the sparse override rewrites key 1 to (7,8,9). */
TEST(gltf_sparse_animation_output_applies_overrides)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_r426_sparse_anim.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* [0..8)   input times 2xf32: 0.0, 1.0
     * [8..32)  output base 2xVEC3 f32: zeros
     * [32..34) sparse index u16: 1        [34..36) pad
     * [36..48) sparse value VEC3 f32: (7,8,9) */
    u8 buf[48];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 4, 1.0f);
    put_u16(buf + 32, 1u);
    put_f32(buf + 36, 7.0f);
    put_f32(buf + 40, 8.0f);
    put_f32(buf + 44, 9.0f);
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[2048];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{},{}],"
             "\"skins\":[{\"joints\":[1]}],"
             "\"animations\":[{\"channels\":[{\"sampler\":0,"
             "\"target\":{\"node\":1,\"path\":\"translation\"}}],"
             "\"samplers\":[{\"input\":0,\"output\":1}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
             "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\","
             "\"sparse\":{\"count\":1,\"indices\":{\"bufferView\":2,"
             "\"componentType\":5123},\"values\":{\"bufferView\":3}}}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8},"
             "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":24},"
             "{\"buffer\":0,\"byteOffset\":32,\"byteLength\":2},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":12}],"
             "\"buffers\":[{\"byteLength\":48,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.anim_clip_count, 1u);
    ASSERT_EQ(scene.anim_clips[0].channel_count, 1u);
    const AnimChannel *ch = &scene.anim_clips[0].channels[0];
    ASSERT_EQ(ch->keyframe_count, 2u);
    /* Key 0 keeps the base value (0,0,0). */
    ASSERT_FLOAT_EQ(ch->values[0][0], 0.0f, 1e-6f);
    /* Key 1 must be the sparse override (7,8,9), not the base (0,0,0). */
    ASSERT_FLOAT_EQ(ch->values[1][0], 7.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[1][1], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[1][2], 9.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* R426: in VFS mode cgltf_load_buffers resolved external buffer URIs with its
 * own fopen, bypassing the VFS — a pak/dir-mounted .gltf read same-named files
 * from disk. External buffers now load via vfs_read_all. This test mounts a
 * dir that exists ONLY inside the VFS view: the CWD has no scene.bin, so a
 * successful load proves the buffer came through the VFS, not cgltf's fopen. */
TEST(gltf_vfs_external_buffer_loads_via_vfs)
{
    char root[512];  test_tmp(root, sizeof root, "r426_vfs_root"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    char gltf_disk[1024], bin_disk[1024];
    snprintf(gltf_disk, sizeof(gltf_disk), "%s/scene.gltf", root);
    snprintf(bin_disk, sizeof(bin_disk), "%s/scene.bin", root);
    TEST_MKDIR(root);

    /* 36-byte POSITION buffer: (1,0,0),(0,1,0),(0,0,1). */
    u8 buf[36];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 0, 1.0f);
    put_f32(buf + 16, 1.0f);
    put_f32(buf + 32, 1.0f);
    ASSERT_TRUE(write_bin(bin_disk, buf, sizeof(buf)));

    const char *json =
        "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
        "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
        "\"count\":3,\"type\":\"VEC3\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
        "\"buffers\":[{\"byteLength\":36,\"uri\":\"scene.bin\"}]}";
    ASSERT_TRUE(write_text(gltf_disk, json));

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_dir(vfs, root));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = vfs;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    /* VFS-relative path; CWD has no scene.bin for cgltf's fopen to find. */
    ASSERT_TRUE(asset_load_gltf(&ctx, "scene.gltf", &scene));
    ASSERT_EQ(scene.mesh_count, 1u);
    ASSERT_FLOAT_EQ(scene.meshes[0].aabb_max.e[0], 1.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    vfs_destroy(vfs);
    remove(gltf_disk);
    remove(bin_disk);
    TEST_RMDIR(root);
}

/* R474: image URIs are joined to the glTF directory in a fixed 512-byte
 * buffer. An overlong join previously loaded a valid file named by the
 * truncated URI instead of reporting that the intended image cannot fit. */
TEST(gltf_texture_path_truncation_does_not_load_prefix_file)
{
#if defined(ENGINE_PLATFORM_WINDOWS)
    return;
#else
    char base[128], dir[1024];
    ASSERT_TRUE(make_deep_dir(dir, sizeof(dir), base, sizeof(base), 510));
    char gltf_path[1024], prefix_image[1024];
    usize dir_len = strlen(dir);
    ASSERT_TRUE(dir_len + sizeof("scene.gltf") <= sizeof(gltf_path));
    ASSERT_TRUE(dir_len + sizeof("x") <= sizeof(prefix_image));
    memcpy(gltf_path, dir, dir_len);
    memcpy(gltf_path + dir_len, "scene.gltf", sizeof("scene.gltf"));
    memcpy(prefix_image, dir, dir_len);
    memcpy(prefix_image + dir_len, "x", sizeof("x"));
    static const u8 ppm_1x1[] = {
        'P', '6', '\n', '1', ' ', '1', '\n', '2', '5', '5', '\n', 255, 0, 0
    };
    ASSERT_TRUE(write_bin(prefix_image, ppm_1x1, sizeof(ppm_1x1)));

    const char *json =
        "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
        "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0},"
        "\"material\":0}]}],\"materials\":[{\"pbrMetallicRoughness\":{"
        "\"baseColorTexture\":{\"index\":0}}}],\"textures\":[{\"source\":0}],"
        "\"images\":[{\"uri\":\"x_real.png\"}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
        "\"count\":3,\"type\":\"VEC3\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36}],"
        "\"buffers\":[{\"byteLength\":36,\"uri\":\"data:application/octet-stream;base64,"
        "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA\"}]}";
    ASSERT_TRUE(write_text(gltf_path, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    Scene scene;
    memset(&scene, 0, sizeof(scene));
    g_texture_create_count = 0;
    ASSERT_TRUE(asset_load_gltf(&ctx, gltf_path, &scene));
    ASSERT_EQ(g_texture_create_count, 0u);

    asset_scene_free(&ctx, &scene);
    remove(gltf_path);
    remove(prefix_image);
    remove_deep_dir(dir, base);
 #endif
}

/* R431 (CONTENT LOSS): a mesh with MULTIPLE primitives (common: one mesh,
 * two materials) used to store only the FIRST primitive's mesh on the node —
 * primitives 2..N loaded but were never rendered. Each additional primitive
 * now gets a duplicate SceneNode (same transform/parent) pointing at its own
 * mesh index. */
TEST(gltf_multi_primitive_mesh_emits_node_per_primitive)
{
    char b64[97];
    memset(b64, 'A', 96); /* 72 zero bytes -> 96 base64 chars, no padding */
    b64[96] = '\0';
    char json[2048];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[1]}],"
             "\"nodes\":[{\"mesh\":0,\"translation\":[1,2,3]},{\"children\":[0]}],"
             "\"meshes\":[{\"primitives\":["
             "{\"attributes\":{\"POSITION\":0},\"material\":0},"
             "{\"attributes\":{\"POSITION\":1},\"material\":1}]}],"
             "\"materials\":[{},{}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
             "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
             "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36}],"
             "\"buffers\":[{\"byteLength\":72,\"uri\":\"data:application/octet-stream;base64,%s\"}]}",
             b64);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.mesh_count, 2u);
    /* 2 cgltf nodes + 1 duplicate for the second primitive. */
    ASSERT_EQ(scene.node_count, 3u);
    ASSERT_EQ(scene.nodes[0].mesh_index, 0u);
    ASSERT_EQ(scene.nodes[0].material_idx, 0u);
    /* The duplicate mirrors the original node's transform and parent. */
    ASSERT_EQ(scene.nodes[2].mesh_index, 1u);
    ASSERT_EQ(scene.nodes[2].material_idx, 1u);
    ASSERT_EQ(scene.nodes[0].parent_index, 1u);
    ASSERT_EQ(scene.nodes[2].parent_index, scene.nodes[0].parent_index);
    ASSERT_FLOAT_EQ(scene.nodes[2].local_transform.e[3][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.nodes[2].local_transform.e[3][1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.nodes[2].local_transform.e[3][2], 3.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

/* R431: vfs_rel_path_safe only scanned for '/' separators, so "..\\foo"
 * passed and a DIR mount's fopen("mount/..\\foo") escapes the mount root on
 * Windows. Backslash segments are now rejected too (mirrors gltf_uri_safe). */
TEST(vfs_rejects_backslash_traversal)
{
    char root[512];  test_tmp(root, sizeof root, "r431_vfs_root"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    char disk[1024];
    snprintf(disk, sizeof(disk), "%s/ok.bin", root);
    TEST_MKDIR(root);
    u8 byte = 0x42;
    ASSERT_TRUE(write_bin(disk, &byte, sizeof(byte)));

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_dir(vfs, root));

    ASSERT_TRUE(vfs_open(vfs, "..\\escape.bin") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "sub\\..\\escape.bin") == NULL);
    /* A plain relative path still opens. */
    VFSFile *f = vfs_open(vfs, "ok.bin");
    ASSERT_NOT_NULL(f);
    vfs_close(f);

    vfs_destroy(vfs);
    remove(disk);
    TEST_RMDIR(root);
}

/* ASan-confirmed heap-buffer-overflow (READ of size 4): the animation sampler
 * output fast path read values[k*comp+c] assuming compact VEC3 float data,
 * but cgltf adopts bufferView.byteStride verbatim into acc->stride with no
 * lower bound — byteStride 4 passes cgltf_validate (4*(2-1)+12 <= 16) and the
 * compact read of key 1 then ran past the 24-byte buffer. Non-compact output
 * now converts through cgltf's stride-aware cgltf_accessor_read_float, so
 * key k reads the VEC3 at byteOffset + k*byteStride. */
TEST(gltf_strided_anim_output_reads_strided_keys)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_strided_anim_out.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* [0..8)   input times 2xf32: 0.0, 1.0
     * [8..24)  output span declared byteStride 4: floats 1,2,3,4 —
     *          strided key 0 = (1,2,3) at byte 8, key 1 = (2,3,4) at byte 12 */
    u8 buf[24];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 4, 1.0f);
    put_f32(buf + 8, 1.0f);
    put_f32(buf + 12, 2.0f);
    put_f32(buf + 16, 3.0f);
    put_f32(buf + 20, 4.0f);
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1536];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{},{}],"
             "\"skins\":[{\"joints\":[1]}],"
             "\"animations\":[{\"channels\":[{\"sampler\":0,"
             "\"target\":{\"node\":1,\"path\":\"translation\"}}],"
             "\"samplers\":[{\"input\":0,\"output\":1}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
             "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8},"
             "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":16,\"byteStride\":4}],"
             "\"buffers\":[{\"byteLength\":24,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    /* Under ASan, reaching the end of the load is the no-over-read proof. */
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.anim_clip_count, 1u);
    ASSERT_EQ(scene.anim_clips[0].channel_count, 1u);
    const AnimChannel *ch = &scene.anim_clips[0].channels[0];
    ASSERT_EQ(ch->keyframe_count, 2u);
    ASSERT_FLOAT_EQ(ch->times[1], 1.0f, 1e-6f);
    /* Stride-aware values: key 1 starts one float after key 0. */
    ASSERT_FLOAT_EQ(ch->values[0][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[0][1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[0][2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[1][0], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[1][1], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[1][2], 4.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* ASan-confirmed heap-buffer-overflow (READ of size 64): the inverse-bind
 * fast path memcpy'd 16 f32 per joint assuming compact MAT4 float data. A
 * bufferView byteStride 4 passes cgltf_validate (4*(2-1)+64 <= 68) and the
 * raw read of joint 1 then walked 64 bytes past the 68-byte buffer.
 * Non-compact IBM data now converts through cgltf_accessor_read_float. */
TEST(gltf_strided_inverse_bind_reads_strided_joints)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_strided_ibm.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* 17 f32: 1.0..17.0. Declared byteStride 4 on a MAT4 accessor, so the
     * strided joint matrices overlap: joint 0 = floats[0..15] (1..16),
     * joint 1 = floats[1..16] (2..17). */
    u8 buf[68];
    for (u32 i = 0; i < 17; i++) put_f32(buf + i * 4, (f32)(i + 1));
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1024];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{},{}],"
             "\"skins\":[{\"joints\":[0,1],\"inverseBindMatrices\":0}],"
             "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,"
             "\"count\":2,\"type\":\"MAT4\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":68,"
             "\"byteStride\":4}],"
             "\"buffers\":[{\"byteLength\":68,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    /* Under ASan, reaching the end of the load is the no-over-read proof. */
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.joint_count, 2u);
    /* Stride-aware: joint 1's matrix starts one float after joint 0's. */
    ASSERT_FLOAT_EQ(scene.inverse_bind[0].e[0][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.inverse_bind[0].e[3][3], 16.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.inverse_bind[1].e[0][0], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.inverse_bind[1].e[3][3], 17.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* Same byteStride class in the animation TIMES fast paths (clip duration scan
 * and per-channel key times): both indexed raw f32 assuming 4-byte elements.
 * A padded byteStride 8 is legal and in-bounds, but the raw index reads the
 * wrong key — wrong clip duration and key times, not an over-read.
 * Non-compact times now read through cgltf_accessor_read_float. */
/* glTF: a joint's global transform includes its non-joint ancestors
 * (CesiumMan: Z_UP -> Armature -> root joint). The loader dropped them, so
 * real rigs rendered lying on their side. They now become a synthetic root
 * joint carrying the ancestors' world transform as constant channels. */
TEST(gltf_skin_root_keeps_non_joint_ancestor_transform)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_skin_ancestor.bin");
    /* [0..8) times 0,1   [8..32) 2x VEC3 translation (0,1,0),(0,2,0) */
    u8 buf[32];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 4, 1.0f);
    put_f32(buf + 12, 1.0f);
    put_f32(buf + 24, 2.0f);
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1536];
    /* node 0: +90 deg about X and translated (5,0,0); node 1: joint child. */
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],"
             "\"nodes\":[{\"children\":[1],\"translation\":[5,0,0],"
             "\"rotation\":[0.70710678,0,0,0.70710678]},{}],"
             "\"skins\":[{\"joints\":[1]}],"
             "\"animations\":[{\"channels\":[{\"sampler\":0,"
             "\"target\":{\"node\":1,\"path\":\"translation\"}}],"
             "\"samplers\":[{\"input\":0,\"output\":1}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
             "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":8},"
             "{\"buffer\":0,\"byteOffset\":8,\"byteLength\":24}],"
             "\"buffers\":[{\"byteLength\":32,\"uri\":\"%s\"}]}",
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.joint_count, 2u);
    ASSERT_EQ(scene.joint_parents[0], 1u);
    ASSERT_EQ(scene.joint_parents[1], UINT32_MAX);
    ASSERT_FLOAT_EQ(scene.inverse_bind[1].e[0][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(scene.inverse_bind[1].e[3][3], 1.0f, 1e-6f);

    Skeleton sk;
    memset(&sk, 0, sizeof(sk));
    sk.joint_count = scene.joint_count;
    for (u32 i = 0; i < scene.joint_count; i++) {
        sk.joint_parents[i] = scene.joint_parents[i];
        sk.inverse_bind[i] = scene.inverse_bind[i];
    }
    AnimClip *clip = &scene.anim_clips[0];
    clip->time = 1.0f;
    skeleton_evaluate(&sk, clip, 0.0f);
    /* Joint local translation (0,2,0); +90 deg about X maps +Y to +Z, then
     * the ancestor translation adds (5,0,0). */
    const Mat4 *m = &sk.current_pose[0];
    ASSERT_FLOAT_EQ(m->e[3][0], 5.0f, 1e-4f);
    ASSERT_FLOAT_EQ(m->e[3][1], 0.0f, 1e-4f);
    ASSERT_FLOAT_EQ(m->e[3][2], 2.0f, 1e-4f);
    /* Basis: local +Y -> world +Z. */
    ASSERT_FLOAT_EQ(m->e[1][2], 1.0f, 1e-4f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* No ancestors (or identity ones): rig left exactly as authored. */
TEST(gltf_skin_root_identity_ancestor_adds_no_joint)
{
    char json[512];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0]}],"
             "\"nodes\":[{\"children\":[1]},{}],"
             "\"skins\":[{\"joints\":[1]}]}");
    ASSERT_TRUE(write_text(TMP_GLTF, json));
    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.joint_count, 1u);
    ASSERT_EQ(scene.joint_parents[0], UINT32_MAX);
    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

TEST(gltf_strided_anim_times_read_correctly)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_strided_anim_times.bin"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* [0..16)  input times, declared byteStride 8: key 0 = 0.0 at byte 0,
     *          key 1 = 2.0 at byte 8
     * [16..40) output 2xVEC3 f32 compact: (1,2,3), (4,5,6) */
    u8 buf[40];
    memset(buf, 0, sizeof(buf));
    put_f32(buf + 8, 2.0f);
    put_f32(buf + 16, 1.0f);
    put_f32(buf + 20, 2.0f);
    put_f32(buf + 24, 3.0f);
    put_f32(buf + 28, 4.0f);
    put_f32(buf + 32, 5.0f);
    put_f32(buf + 36, 6.0f);
    ASSERT_TRUE(write_bin(bin_path, buf, sizeof(buf)));

    char json[1536];
    snprintf(json, sizeof(json),
             "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
             "\"scenes\":[{\"nodes\":[0,1]}],\"nodes\":[{},{}],"
             "\"skins\":[{\"joints\":[1]}],"
             "\"animations\":[{\"channels\":[{\"sampler\":0,"
             "\"target\":{\"node\":1,\"path\":\"translation\"}}],"
             "\"samplers\":[{\"input\":0,\"output\":1}]}],"
             "\"accessors\":["
             "{\"bufferView\":0,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
             "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}],"
             "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":0,\"byteLength\":16,"
             "\"byteStride\":8},"
             "{\"buffer\":0,\"byteOffset\":16,\"byteLength\":24}],"
             "\"buffers\":[{\"byteLength\":40,\"uri\":\"%s\"}]}",
             /* R444: URI resolves next to the .gltf; embed the per-pid basename */
             strrchr(bin_path, '/') + 1);
    ASSERT_TRUE(write_text(TMP_GLTF, json));

    AssetCtx ctx;
    asset_ctx_init(&ctx, NULL);
    ctx.vfs = NULL;
    Scene scene;
    memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.anim_clips[0].channel_count, 1u);
    const AnimChannel *ch = &scene.anim_clips[0].channels[0];
    ASSERT_EQ(ch->keyframe_count, 2u);
    /* Stride-aware key times: the second key sits at byte 8, not byte 4. */
    ASSERT_FLOAT_EQ(ch->times[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->times[1], 2.0f, 1e-6f);
    /* The duration scan reads the same strided last key. */
    ASSERT_FLOAT_EQ(scene.anim_clips[0].duration, 2.0f, 1e-6f);
    /* Compact output still takes the fast path: key 1 = (4,5,6). */
    ASSERT_FLOAT_EQ(ch->values[1][0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch->values[1][2], 6.0f, 1e-6f);

    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

/* ---- R612: asset_scene_rebuild_meshes (BSCN mesh geometry GPU half) ---- */

/* 4 vertices (32B stride: pos3 + pattern rest) with a known AABB. */
static void geom_test_vertices(u8 *v) {
    static const f32 pos[4][3] = {
        { 0.0f, 0.0f, 0.0f }, { 1.0f, 2.0f, 3.0f },
        { -1.0f, -1.0f, -1.0f }, { 2.0f, 0.0f, 2.0f },
    };
    for (u32 i = 0; i < 4; i++) {
        memcpy(v + i * 32, pos[i], sizeof(f32) * 3);
        for (u32 b = 12; b < 32; b++) v[i * 32 + b] = (u8)(0xA0u + i);
    }
}

static SceneMeshGeometry *geom_test_add_record(Scene *scene, u32 mesh_index) {
    scene->mesh_geometry_count = 1;
    scene->mesh_geometry =
        (SceneMeshGeometry *)calloc(1, sizeof(SceneMeshGeometry));
    if (!scene->mesh_geometry) return NULL;
    SceneMeshGeometry *g = &scene->mesh_geometry[0];
    g->mesh_index = mesh_index;
    g->vertex_count = 4;
    g->index_count = 3;
    g->vertices = (u8 *)malloc(4 * 32);
    g->indices = (u32 *)malloc(3 * sizeof(u32));
    if (!g->vertices || !g->indices) return NULL;
    geom_test_vertices(g->vertices);
    g->indices[0] = 2u; g->indices[1] = 1u; g->indices[2] = 0u;
    return g;
}

static bool geom_test_add_mesh_entry(Scene *scene, u32 ref, u32 icount,
                                     u32 vcount, u32 mat_idx) {
    scene->resource_count = 1;
    scene->resources = (SceneResource *)calloc(1, sizeof(SceneResource));
    if (!scene->resources) return false;
    scene->resources[0].type = BSCN_RES_MESH;
    scene->resources[0].ref_index = ref;
    scene->resources[0].flags = 1u; /* inline descriptor */
    scene->resources[0].u0 = icount;
    scene->resources[0].u1 = vcount;
    scene->resources[0].u2 = mat_idx;
    return true;
}

TEST(rebuild_meshes_roundtrip)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(geom_test_add_mesh_entry(&scene, 0u, 3u, 4u, 1u));
    SceneMeshGeometry *g = geom_test_add_record(&scene, 0u);
    ASSERT_NOT_NULL(g);

    g_geom_capture = true;
    g_geom_cap_count = 0;
    g_geom_destroy_count = 0;
    ASSERT_TRUE(asset_scene_rebuild_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(scene.mesh_count, 1u);
    const Mesh *m = &scene.meshes[0];
    ASSERT_EQ(m->vertex_count, 4u);
    ASSERT_EQ(m->index_count, 3u);
    ASSERT_EQ(m->material_idx, 1u); /* from the descriptor's u2 */
    ASSERT_TRUE(rhi_handle_valid(m->vertex_buf));
    ASSERT_TRUE(rhi_handle_valid(m->index_buf));
    /* AABB recomputed from the geometry, not trusted from anywhere else. */
    ASSERT_FLOAT_EQ(m->aabb_min.e[0], -1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(m->aabb_min.e[1], -1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(m->aabb_min.e[2], -1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(m->aabb_max.e[0], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(m->aabb_max.e[1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(m->aabb_max.e[2], 3.0f, 1e-6f);
    /* Exact payloads reached the buffer creations (vertex first). */
    ASSERT_EQ(g_geom_cap_count, 2u);
    ASSERT_EQ(g_geom_cap[0].usage, (u32)RHI_BUFFER_USAGE_VERTEX);
    ASSERT_EQ(g_geom_cap[0].size, (usize)(4 * 32));
    ASSERT_TRUE(memcmp(g_geom_cap[0].data, g->vertices, 4 * 32) == 0);
    ASSERT_EQ(g_geom_cap[1].usage, (u32)RHI_BUFFER_USAGE_INDEX);
    ASSERT_EQ(g_geom_cap[1].size, (usize)(3 * sizeof(u32)));
    ASSERT_TRUE(memcmp(g_geom_cap[1].data, g->indices, 3 * sizeof(u32)) == 0);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_meshes_rejects_manifest_mismatch)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Descriptor claims 99 indices; the geometry record carries 3. */
    ASSERT_TRUE(geom_test_add_mesh_entry(&scene, 0u, 99u, 4u, 0u));
    ASSERT_NOT_NULL(geom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_FALSE(asset_scene_rebuild_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(g_geom_cap_count, 0u); /* refused before any buffer creation */
    ASSERT_TRUE(scene.meshes == NULL);
    ASSERT_EQ(scene.mesh_count, 0u);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_meshes_rejects_orphan_geometry)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Geometry for slot 0 but no manifest mesh entry at all. */
    ASSERT_NOT_NULL(geom_test_add_record(&scene, 0u));

    ASSERT_FALSE(asset_scene_rebuild_meshes(&ctx, &scene));
    ASSERT_TRUE(scene.meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_meshes_rejects_out_of_range_manifest_ref)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* ref_index 3 >= resource_count 1 — corrupt manifest (R606 rule). */
    ASSERT_TRUE(geom_test_add_mesh_entry(&scene, 3u, 3u, 4u, 0u));

    ASSERT_FALSE(asset_scene_rebuild_meshes(&ctx, &scene));
    ASSERT_TRUE(scene.meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_meshes_sparse_slot_stays_empty)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Two manifest mesh slots; geometry only for slot 0. */
    scene.resource_count = 2;
    scene.resources = (SceneResource *)calloc(2, sizeof(SceneResource));
    ASSERT_NOT_NULL(scene.resources);
    for (u32 i = 0; i < 2; i++) {
        scene.resources[i].type = BSCN_RES_MESH;
        scene.resources[i].ref_index = i;
        scene.resources[i].flags = 1u;
    }
    scene.resources[0].u0 = 3u; scene.resources[0].u1 = 4u;
    scene.resources[1].u0 = 9u; scene.resources[1].u1 = 9u;
    ASSERT_NOT_NULL(geom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_TRUE(asset_scene_rebuild_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(scene.mesh_count, 2u);
    ASSERT_TRUE(rhi_handle_valid(scene.meshes[0].vertex_buf));
    ASSERT_EQ(scene.meshes[0].vertex_count, 4u);
    /* Slot 1 has no geometry: zeroed Mesh with invalid handles (old files
     * without a MESH_DATA chunk degrade to empty meshes, never corrupt). */
    ASSERT_TRUE(!rhi_handle_valid(scene.meshes[1].vertex_buf));
    ASSERT_TRUE(!rhi_handle_valid(scene.meshes[1].index_buf));
    ASSERT_EQ(scene.meshes[1].vertex_count, 0u);
    ASSERT_EQ(scene.meshes[1].index_count, 0u);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_meshes_no_manifest_is_vacuous)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_scene_rebuild_meshes(&ctx, &scene));
    ASSERT_TRUE(scene.meshes == NULL);
    ASSERT_EQ(scene.mesh_count, 0u);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_meshes_replaces_existing)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Pre-existing mesh with a valid buffer handle must be destroyed, not
     * leaked, when the rebuild replaces the array. */
    scene.mesh_count = 1;
    scene.meshes = (Mesh *)calloc(1, sizeof(Mesh));
    ASSERT_NOT_NULL(scene.meshes);
    scene.meshes[0].vertex_buf.index = 42u;
    scene.meshes[0].vertex_buf.generation = 1u;
    scene.meshes[0].vertex_count = 99u;

    ASSERT_TRUE(geom_test_add_mesh_entry(&scene, 0u, 3u, 4u, 0u));
    ASSERT_NOT_NULL(geom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    g_geom_destroy_count = 0;
    ASSERT_TRUE(asset_scene_rebuild_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(g_geom_destroy_count, 1u); /* the old vertex buffer */
    ASSERT_EQ(scene.mesh_count, 1u);
    ASSERT_EQ(scene.meshes[0].vertex_count, 4u);
    ASSERT_TRUE(rhi_handle_valid(scene.meshes[0].vertex_buf));

    asset_scene_free(&ctx, &scene);
}

/* ---- R613: asset_scene_rebuild_skinned_meshes (BSCN skinned GPU half) ---- */

/* 3 skinned vertices (64B stride: pos3 + pattern rest). */
static void sgeom_test_vertices(u8 *v) {
    for (u32 i = 0; i < 3; i++) {
        static const f32 pos[3][3] = {
            { 0.0f, 0.0f, 0.0f }, { 1.0f, 2.0f, 3.0f }, { -1.0f, -1.0f, -1.0f },
        };
        memcpy(v + i * 64, pos[i], sizeof(f32) * 3);
        for (u32 b = 12; b < 64; b++) v[i * 64 + b] = (u8)(0xB0u + i);
    }
}

static SceneMeshGeometry *sgeom_test_add_record(Scene *scene, u32 mesh_index) {
    scene->skinned_mesh_geometry_count = 1;
    scene->skinned_mesh_geometry =
        (SceneMeshGeometry *)calloc(1, sizeof(SceneMeshGeometry));
    if (!scene->skinned_mesh_geometry) return NULL;
    SceneMeshGeometry *g = &scene->skinned_mesh_geometry[0];
    g->mesh_index = mesh_index;
    g->vertex_count = 3;
    g->index_count = 3;
    g->vertices = (u8 *)malloc(3 * 64);
    g->indices = (u32 *)malloc(3 * sizeof(u32));
    if (!g->vertices || !g->indices) return NULL;
    sgeom_test_vertices(g->vertices);
    g->indices[0] = 2u; g->indices[1] = 1u; g->indices[2] = 0u;
    return g;
}

static bool sgeom_test_add_mesh_entry(Scene *scene, u32 ref, u32 icount,
                                      u32 vcount, u32 mat_idx) {
    scene->resource_count = 1;
    scene->resources = (SceneResource *)calloc(1, sizeof(SceneResource));
    if (!scene->resources) return false;
    scene->resources[0].type = BSCN_RES_SKINNED_MESH;
    scene->resources[0].ref_index = ref;
    scene->resources[0].flags = 1u; /* inline descriptor */
    scene->resources[0].u0 = icount;
    scene->resources[0].u1 = vcount;
    scene->resources[0].u2 = mat_idx;
    return true;
}

TEST(rebuild_skinned_meshes_roundtrip)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(sgeom_test_add_mesh_entry(&scene, 0u, 3u, 3u, 1u));
    SceneMeshGeometry *g = sgeom_test_add_record(&scene, 0u);
    ASSERT_NOT_NULL(g);

    g_geom_capture = true;
    g_geom_cap_count = 0;
    g_geom_destroy_count = 0;
    ASSERT_TRUE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(scene.skinned_mesh_count, 1u);
    const SkinnedMesh *m = &scene.skinned_meshes[0];
    ASSERT_EQ(m->vertex_count, 3u);
    ASSERT_EQ(m->index_count, 3u);
    ASSERT_EQ(m->material_idx, 1u); /* from the descriptor's u2 */
    ASSERT_TRUE(m->skinned);
    ASSERT_TRUE(rhi_handle_valid(m->vertex_buf));
    ASSERT_TRUE(rhi_handle_valid(m->index_buf));
    /* Exact payloads reached the buffer creations (vertex first). */
    ASSERT_EQ(g_geom_cap_count, 2u);
    ASSERT_EQ(g_geom_cap[0].usage, (u32)RHI_BUFFER_USAGE_VERTEX);
    ASSERT_EQ(g_geom_cap[0].size, (usize)(3 * 64));
    ASSERT_TRUE(memcmp(g_geom_cap[0].data, g->vertices, 3 * 64) == 0);
    ASSERT_EQ(g_geom_cap[1].usage, (u32)RHI_BUFFER_USAGE_INDEX);
    ASSERT_EQ(g_geom_cap[1].size, (usize)(3 * sizeof(u32)));
    ASSERT_TRUE(memcmp(g_geom_cap[1].data, g->indices, 3 * sizeof(u32)) == 0);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_skinned_meshes_rejects_manifest_mismatch)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Descriptor claims 99 indices; the geometry record carries 3. */
    ASSERT_TRUE(sgeom_test_add_mesh_entry(&scene, 0u, 99u, 3u, 0u));
    ASSERT_NOT_NULL(sgeom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_FALSE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(g_geom_cap_count, 0u); /* refused before any buffer creation */
    ASSERT_TRUE(scene.skinned_meshes == NULL);
    ASSERT_EQ(scene.skinned_mesh_count, 0u);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_skinned_meshes_rejects_orphan_geometry)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Geometry for slot 0 but no manifest skinned-mesh entry at all. */
    ASSERT_NOT_NULL(sgeom_test_add_record(&scene, 0u));

    ASSERT_FALSE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    ASSERT_TRUE(scene.skinned_meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_skinned_meshes_rejects_out_of_range_manifest_ref)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* ref_index 3 >= resource_count 1 — corrupt manifest (R606 rule). */
    ASSERT_TRUE(sgeom_test_add_mesh_entry(&scene, 3u, 3u, 3u, 0u));

    ASSERT_FALSE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    ASSERT_TRUE(scene.skinned_meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_skinned_meshes_sparse_slot_stays_empty)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Two manifest skinned slots; geometry only for slot 0. */
    scene.resource_count = 2;
    scene.resources = (SceneResource *)calloc(2, sizeof(SceneResource));
    ASSERT_NOT_NULL(scene.resources);
    for (u32 i = 0; i < 2; i++) {
        scene.resources[i].type = BSCN_RES_SKINNED_MESH;
        scene.resources[i].ref_index = i;
        scene.resources[i].flags = 1u;
    }
    scene.resources[0].u0 = 3u; scene.resources[0].u1 = 3u;
    scene.resources[1].u0 = 9u; scene.resources[1].u1 = 9u;
    ASSERT_NOT_NULL(sgeom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_TRUE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(scene.skinned_mesh_count, 2u);
    ASSERT_TRUE(rhi_handle_valid(scene.skinned_meshes[0].vertex_buf));
    ASSERT_EQ(scene.skinned_meshes[0].vertex_count, 3u);
    ASSERT_TRUE(scene.skinned_meshes[0].skinned);
    /* Slot 1 has no geometry: zeroed SkinnedMesh with invalid handles (old
     * files without a SKIN_MESH_DATA chunk degrade to empty meshes). */
    ASSERT_TRUE(!rhi_handle_valid(scene.skinned_meshes[1].vertex_buf));
    ASSERT_TRUE(!rhi_handle_valid(scene.skinned_meshes[1].index_buf));
    ASSERT_EQ(scene.skinned_meshes[1].vertex_count, 0u);
    ASSERT_EQ(scene.skinned_meshes[1].index_count, 0u);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_skinned_meshes_no_manifest_is_vacuous)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));

    ASSERT_TRUE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    ASSERT_TRUE(scene.skinned_meshes == NULL);
    ASSERT_EQ(scene.skinned_mesh_count, 0u);

    asset_scene_free(&ctx, &scene);
}

TEST(rebuild_skinned_meshes_replaces_existing)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Pre-existing skinned mesh with a valid buffer handle must be destroyed,
     * not leaked, when the rebuild replaces the array. */
    scene.skinned_mesh_count = 1;
    scene.skinned_meshes = (SkinnedMesh *)calloc(1, sizeof(SkinnedMesh));
    ASSERT_NOT_NULL(scene.skinned_meshes);
    scene.skinned_meshes[0].vertex_buf.index = 42u;
    scene.skinned_meshes[0].vertex_buf.generation = 1u;
    scene.skinned_meshes[0].vertex_count = 99u;

    ASSERT_TRUE(sgeom_test_add_mesh_entry(&scene, 0u, 3u, 3u, 0u));
    ASSERT_NOT_NULL(sgeom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    g_geom_destroy_count = 0;
    ASSERT_TRUE(asset_scene_rebuild_skinned_meshes(&ctx, &scene));
    g_geom_capture = false;

    ASSERT_EQ(g_geom_destroy_count, 1u); /* the old vertex buffer */
    ASSERT_EQ(scene.skinned_mesh_count, 1u);
    ASSERT_EQ(scene.skinned_meshes[0].vertex_count, 3u);
    ASSERT_TRUE(rhi_handle_valid(scene.skinned_meshes[0].vertex_buf));

    asset_scene_free(&ctx, &scene);
}

/* ---- R615: asset_scene_restore (BSCN consumption chain) ---- */

/* Combined manifest builder — the restore tests need material + mesh +
 * skinned entries in ONE resources array (the R612/R613 helpers each own a
 * fresh single-entry array). */
typedef struct {
    u32 type; u32 ref; u32 flags; u32 u0, u1, u2;
} RestoreEntry;

static bool restore_test_manifest(Scene *scene, const RestoreEntry *es,
                                  u32 n) {
    scene->resources = (SceneResource *)calloc(n ? n : 1,
                                               sizeof(SceneResource));
    if (!scene->resources) return false;
    scene->resource_count = n;
    for (u32 i = 0; i < n; i++) {
        scene->resources[i].type = es[i].type;
        scene->resources[i].ref_index = es[i].ref;
        scene->resources[i].flags = es[i].flags;
        scene->resources[i].u0 = es[i].u0;
        scene->resources[i].u1 = es[i].u1;
        scene->resources[i].u2 = es[i].u2;
        memset(scene->resources[i].tex_slots, 0xFF,
               sizeof(scene->resources[i].tex_slots));
    }
    return true;
}

TEST(scene_restore_roundtrip)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    const RestoreEntry es[3] = {
        { BSCN_RES_MATERIAL, 0u, 0u, 0u, 0u, 0u },      /* refs-only: defaults */
        { BSCN_RES_MESH, 0u, 1u, 3u, 4u, 1u },          /* 3 idx, 4 v, mat 1 */
        { BSCN_RES_SKINNED_MESH, 0u, 1u, 3u, 3u, 0u }, /* 3 idx, 3 v, mat 0 */
    };
    ASSERT_TRUE(restore_test_manifest(&scene, es, 3u));
    SceneMeshGeometry *g = geom_test_add_record(&scene, 0u);
    ASSERT_NOT_NULL(g);
    SceneMeshGeometry *sg = sgeom_test_add_record(&scene, 0u);
    ASSERT_NOT_NULL(sg);

    g_geom_capture = true;
    g_geom_cap_count = 0;
    g_geom_destroy_count = 0;
    ASSERT_TRUE(asset_scene_restore(&ctx, &scene, NULL));
    g_geom_capture = false;

    /* Materials from the manifest (refs-only → R606 glTF defaults). */
    ASSERT_EQ(scene.material_count, 1u);
    ASSERT_FLOAT_EQ(scene.materials[0].roughness_factor, 1.0f, 1e-6f);
    /* Meshes rebuilt from the geometry store (R612). */
    ASSERT_EQ(scene.mesh_count, 1u);
    ASSERT_EQ(scene.meshes[0].vertex_count, 4u);
    ASSERT_EQ(scene.meshes[0].material_idx, 1u);
    ASSERT_TRUE(rhi_handle_valid(scene.meshes[0].vertex_buf));
    /* Skinned meshes rebuilt (R613). */
    ASSERT_EQ(scene.skinned_mesh_count, 1u);
    ASSERT_EQ(scene.skinned_meshes[0].vertex_count, 3u);
    ASSERT_TRUE(scene.skinned_meshes[0].skinned);
    ASSERT_TRUE(rhi_handle_valid(scene.skinned_meshes[0].vertex_buf));
    /* vertex+index buffers for both meshes reached the device. */
    ASSERT_EQ(g_geom_cap_count, 4u);

    asset_scene_free(&ctx, &scene);
}

TEST(scene_restore_rejects_corrupt_materials)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* ref_index 3 >= resource_count 1 — corrupt manifest (R606 rule). */
    const RestoreEntry es[1] = { { BSCN_RES_MATERIAL, 3u, 0u, 0u, 0u, 0u } };
    ASSERT_TRUE(restore_test_manifest(&scene, es, 1u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_FALSE(asset_scene_restore(&ctx, &scene, NULL));
    g_geom_capture = false;

    ASSERT_EQ(g_geom_cap_count, 0u); /* refused before any buffer creation */
    ASSERT_TRUE(scene.materials == NULL);
    ASSERT_TRUE(scene.meshes == NULL);
    ASSERT_TRUE(scene.skinned_meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(scene_restore_rejects_corrupt_meshes)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    /* Valid material, but geometry for a slot the manifest never declares. */
    const RestoreEntry es[1] = { { BSCN_RES_MATERIAL, 0u, 0u, 0u, 0u, 0u } };
    ASSERT_TRUE(restore_test_manifest(&scene, es, 1u));
    ASSERT_NOT_NULL(geom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_FALSE(asset_scene_restore(&ctx, &scene, NULL));
    g_geom_capture = false;

    ASSERT_EQ(g_geom_cap_count, 0u); /* orphan check precedes creation */
    /* Materials were rebuilt before the meshes step failed (documented
     * partial state — the caller discards the scene on false). */
    ASSERT_EQ(scene.material_count, 1u);
    ASSERT_TRUE(scene.meshes == NULL);
    ASSERT_TRUE(scene.skinned_meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(scene_restore_rejects_corrupt_skinned)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    const RestoreEntry es[2] = {
        { BSCN_RES_MATERIAL, 0u, 0u, 0u, 0u, 0u },
        { BSCN_RES_MESH, 0u, 1u, 3u, 4u, 0u },
    };
    ASSERT_TRUE(restore_test_manifest(&scene, es, 2u));
    ASSERT_NOT_NULL(geom_test_add_record(&scene, 0u));
    /* Skinned geometry with no skinned manifest entry. */
    ASSERT_NOT_NULL(sgeom_test_add_record(&scene, 0u));

    g_geom_capture = true;
    g_geom_cap_count = 0;
    ASSERT_FALSE(asset_scene_restore(&ctx, &scene, NULL));
    g_geom_capture = false;

    /* The static mesh rebuilt first (vertex+index), then the skinned step
     * refused before creating anything. */
    ASSERT_EQ(g_geom_cap_count, 2u);
    ASSERT_EQ(scene.mesh_count, 1u);
    ASSERT_TRUE(scene.skinned_meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

TEST(scene_restore_vacuous_for_bare_scene)
{
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));

    /* An old v1-v3 file with no manifest/payloads restores to an honestly
     * empty scene (R612/R613 vacuous rules compose). */
    ASSERT_TRUE(asset_scene_restore(&ctx, &scene, NULL));
    ASSERT_TRUE(scene.materials == NULL);
    ASSERT_TRUE(scene.meshes == NULL);
    ASSERT_TRUE(scene.skinned_meshes == NULL);

    asset_scene_free(&ctx, &scene);
}

static const char b64_alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void b64_encode(const u8 *src, usize n, char *dst) {
    usize i = 0, o = 0;
    while (i < n) {
        u32 a = src[i++], b = i < n ? src[i++] : 0u, c = i < n ? src[i++] : 0u;
        u32 v = (a << 16) | (b << 8) | c;
        dst[o++] = b64_alphabet[(v >> 18) & 63u]; dst[o++] = b64_alphabet[(v >> 12) & 63u];
        dst[o++] = b64_alphabet[(v >> 6) & 63u]; dst[o++] = b64_alphabet[v & 63u];
    }
    if (n % 3u == 1u) { dst[o - 2u] = '='; dst[o - 1u] = '='; }
    else if (n % 3u == 2u) dst[o - 1u] = '=';
    dst[o] = '\0';
}

static void put_u32le(u8 *dst, u32 v, usize *off) {
    dst[(*off)++] = (u8)v; dst[(*off)++] = (u8)(v >> 8);
    dst[(*off)++] = (u8)(v >> 16); dst[(*off)++] = (u8)(v >> 24);
}

static bool write_msft_fixture(const char *path, const char *ids0, const char *ids1) {
    const u32 dims[3] = { 16u, 8u, 4u };
    u32 vc[3], ic[3], po[3], io[3];
    u8 bin[32768], b64[49152];
    usize off = 0;
    for (u32 m = 0; m < 3u; m++) {
        u32 d = dims[m], n = d + 1u;
        vc[m] = n * n; ic[m] = d * d * 6u;
        po[m] = (u32)off;
        for (u32 y = 0; y < n; y++) for (u32 x = 0; x < n; x++) {
            f32 pos[3] = { (f32)x / d, (f32)y / d, 0.0f };
            const f32 scale[3] = { 0.2f, 0.1f, 0.05f }, bias[3] = { 0.0f, 0.01f, 0.02f };
            pos[2] = scale[m] * pos[0] * pos[1] + bias[m];
            memcpy(bin + off, pos, sizeof(pos)); off += sizeof(pos);
        }
        io[m] = (u32)off;
        for (u32 y = 0; y < d; y++) for (u32 x = 0; x < d; x++) {
            u32 a = y * n + x, b = a + n;
            u32 tri[6] = { a, b, a + 1u, a + 1u, b, b + 1u };
            for (u32 k = 0; k < 6u; k++) put_u32le(bin, tri[k], &off);
        }
    }
    b64_encode(bin, off, (char *)b64);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[");
    fprintf(f, "{\"mesh\":0,\"extensions\":{\"MSFT_lod\":{\"ids\":[%s],\"extras\":{}}},", ids0);
    fprintf(f, "\"extras\":{\"MSFT_screencoverage\":[0.5,0.25]}},");
    if (ids1) fprintf(f, "{\"mesh\":1,\"extensions\":{\"MSFT_lod\":{\"ids\":[%s]}}},", ids1);
    else fprintf(f, "{\"mesh\":1},");
    fprintf(f, "{\"mesh\":2}],\"meshes\":[");
    for (u32 m = 0; m < 3u; m++) {
        fprintf(f, "%s{\"primitives\":[{\"attributes\":{\"POSITION\":%u},\"indices\":%u}]}",
                m ? "," : "", m * 2u, m * 2u + 1u);
    }
    fprintf(f, "],\"accessors\":[");
    for (u32 m = 0; m < 3u; m++) {
        fprintf(f, "{\"bufferView\":%u,\"componentType\":5126,\"count\":%u,\"type\":\"VEC3\"},",
                m * 2u, vc[m]);
        fprintf(f, "{\"bufferView\":%u,\"componentType\":5125,\"count\":%u,\"type\":\"SCALAR\"}%s",
                m * 2u + 1u, ic[m], m == 2u ? "" : ",");
    }
    fprintf(f, "],\"bufferViews\":[");
    for (u32 m = 0; m < 3u; m++) {
        fprintf(f, "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u},",
                po[m], vc[m] * 12u);
        fprintf(f, "{\"buffer\":0,\"byteOffset\":%u,\"byteLength\":%u}%s",
                io[m], ic[m] * 4u, m == 2u ? "" : ",");
    }
    fprintf(f, "],\"buffers\":[{\"byteLength\":%u,\"uri\":\"data:application/octet-stream;base64,%s\"}]}",
            (u32)off, b64);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

TEST(gltf_msft_lod_links_authored_levels_and_skips_standalone_alternatives) {
    ASSERT_TRUE(write_msft_fixture(TMP_GLTF, "1,2", NULL));
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.mesh_count, 3u);
    ASSERT_EQ(scene.node_count, 3u);
    ASSERT_TRUE(scene.nodes[0].has_mesh);
    ASSERT_FALSE(scene.nodes[1].has_mesh);
    ASSERT_FALSE(scene.nodes[2].has_mesh);
    ASSERT_EQ(scene.meshes[0].authored_lod_count, 2u);
    ASSERT_EQ(scene.meshes[0].authored_lod[0], 1u);
    ASSERT_EQ(scene.meshes[0].authored_lod[1], 2u);
    ASSERT_EQ(scene.meshes[1].authored_lod_count, 0u);
    ASSERT_EQ(scene.meshes[0].vertex_count, 289u);
    ASSERT_EQ(scene.meshes[1].vertex_count, 81u);
    ASSERT_EQ(scene.meshes[2].vertex_count, 25u);
    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

TEST(gltf_msft_lod_extra_levels_are_dropped) {
    ASSERT_TRUE(write_msft_fixture(TMP_GLTF, "2,1,2,1", NULL));
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    ASSERT_EQ(scene.meshes[0].authored_lod_count, 2u);
    ASSERT_EQ(scene.meshes[0].authored_lod[0], 2u);
    ASSERT_EQ(scene.meshes[0].authored_lod[1], 1u);
    ASSERT_TRUE(scene.nodes[0].has_mesh);
    ASSERT_FALSE(scene.nodes[1].has_mesh);
    ASSERT_FALSE(scene.nodes[2].has_mesh);
    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
}

TEST(gltf_msft_lod_invalid_ids_fall_back_without_cycles) {
    /* out of range, self, cycle 0<->1, non-integer, negative, huge, nested 0->1->2, empty */
    const char *bad0[] = { "9", "0", "1", "1.5", "-1", "99999999999", "1", "" };
    const char *bad1[] = { NULL, NULL, "0", NULL, NULL, NULL, "2", NULL };
    for (u32 i = 0; i < 8u; i++) {
        ASSERT_TRUE(write_msft_fixture(TMP_GLTF, bad0[i], bad1[i]));
        AssetCtx ctx; asset_ctx_init(&ctx, NULL);
        Scene scene; memset(&scene, 0, sizeof(scene));
        ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
        ASSERT_EQ(scene.meshes[0].authored_lod_count, 0u);
        ASSERT_TRUE(scene.nodes[0].has_mesh);
        ASSERT_TRUE(scene.nodes[1].has_mesh);
        ASSERT_TRUE(scene.nodes[2].has_mesh);
        asset_scene_free(&ctx, &scene);
    }
    remove(TMP_GLTF);
}

static bool write_joint_capacity_fixture(const char *path, const char *bin_path,
                                         u32 joint_count, const u32 joint_values[3]) {
    u8 bytes[132];
    memset(bytes, 0, sizeof(bytes));
    put_f32(bytes + 0, 1.0f);
    put_f32(bytes + 16, 1.0f);
    put_f32(bytes + 32, 1.0f);
    for (u32 v = 0; v < 3u; v++) {
        for (u32 k = 0; k < 4u; k++) {
            u32 joint = k == 0u ? joint_values[v] : 0u;
            memcpy(bytes + 36u + v * 16u + k * 4u, &joint, sizeof(joint));
            put_f32(bytes + 84u + v * 16u + k * 4u, k == 0u ? 1.0f : 0.0f);
        }
    }
    if (!write_bin(bin_path, bytes, sizeof(bytes))) return false;

    FILE *f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,"
               "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0,\"skin\":0}");
    for (u32 i = 0; i < joint_count; i++) fprintf(f, ",{}");
    fprintf(f, "],\"skins\":[{\"joints\":[1");
    for (u32 i = 1; i < joint_count; i++) fprintf(f, ",%u", i + 1u);
    fprintf(f, "]}],\"meshes\":[{\"primitives\":[{\"attributes\":{"
               "\"POSITION\":0,\"JOINTS_0\":1,\"WEIGHTS_0\":2}}]}],"
               "\"accessors\":["
               "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
               "{\"bufferView\":1,\"componentType\":5125,\"count\":3,\"type\":\"VEC4\"},"
               "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC4\"}],"
               "\"bufferViews\":["
               "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
               "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":48},"
               "{\"buffer\":0,\"byteOffset\":84,\"byteLength\":48}],"
               "\"buffers\":[{\"byteLength\":132,\"uri\":\"%s\"}]}",
            strrchr(bin_path, '/') + 1);
    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    return ok;
}

TEST(gltf_skin_preserves_255_joints_and_clamps_beyond_capacity)
{
    char bin_path[128]; test_tmp(bin_path, sizeof bin_path, "test_joint_capacity.bin");
    const u32 valid_indices[3] = {254u, 254u, 254u};
    ASSERT_TRUE(write_joint_capacity_fixture(TMP_GLTF, bin_path, 255u, valid_indices));
    AssetCtx ctx; asset_ctx_init(&ctx, NULL);
    Scene scene; memset(&scene, 0, sizeof(scene));
    g_geom_cap_count = 0u;
    g_geom_capture = true;
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    g_geom_capture = false;
    ASSERT_EQ(scene.joint_count, 255u);
    ASSERT_EQ(scene.joint_parents[254], UINT32_MAX);
    ASSERT_EQ(g_geom_cap_count, 1u);
    ASSERT_EQ(g_geom_cap[0].usage, (u32)RHI_BUFFER_USAGE_VERTEX);
    ASSERT_EQ(g_geom_cap[0].size, 3u * 64u);
    for (u32 v = 0; v < 3u; v++) {
        u32 joint = 0u;
        memcpy(&joint, g_geom_cap[0].data + v * 64u + 32u, sizeof(joint));
        ASSERT_EQ(joint, 254u);
    }
    asset_scene_free(&ctx, &scene);

    const u32 oversized_indices[3] = {255u, 256u, 300u};
    ASSERT_TRUE(write_joint_capacity_fixture(TMP_GLTF, bin_path, 256u, oversized_indices));
    memset(&scene, 0, sizeof(scene));
    g_geom_cap_count = 0u;
    g_geom_capture = true;
    ASSERT_TRUE(asset_load_gltf(&ctx, TMP_GLTF, &scene));
    g_geom_capture = false;
    ASSERT_EQ(scene.joint_count, 256u);
    ASSERT_EQ(scene.joint_parents[255], UINT32_MAX);
    static Skeleton sk;
    skeleton_init(&sk, NULL);
    skeleton_set_joints(&sk, scene.joint_count, scene.joint_parents, scene.inverse_bind);
    ASSERT_EQ(sk.joint_count, 255u);
    ASSERT_EQ(sk.joint_parents[254], UINT32_MAX);
    ASSERT_EQ(g_geom_cap_count, 1u);
    for (u32 v = 0; v < 3u; v++) {
        u32 joint = 0u;
        memcpy(&joint, g_geom_cap[0].data + v * 64u + 32u, sizeof(joint));
        ASSERT_EQ(joint, 254u);
    }
    skeleton_shutdown(&sk);
    asset_scene_free(&ctx, &scene);
    remove(TMP_GLTF);
    remove(bin_path);
}

TEST_MAIN_BEGIN()
    RUN_TEST(gltf_skin_preserves_255_joints_and_clamps_beyond_capacity);
    RUN_TEST(asset_ctx_init_clears_vfs);
    RUN_TEST(rebuild_meshes_roundtrip);
    RUN_TEST(rebuild_meshes_rejects_manifest_mismatch);
    RUN_TEST(rebuild_meshes_rejects_orphan_geometry);
    RUN_TEST(rebuild_meshes_rejects_out_of_range_manifest_ref);
    RUN_TEST(rebuild_meshes_sparse_slot_stays_empty);
    RUN_TEST(rebuild_meshes_no_manifest_is_vacuous);
    RUN_TEST(rebuild_meshes_replaces_existing);
    RUN_TEST(rebuild_skinned_meshes_roundtrip);
    RUN_TEST(rebuild_skinned_meshes_rejects_manifest_mismatch);
    RUN_TEST(rebuild_skinned_meshes_rejects_orphan_geometry);
    RUN_TEST(rebuild_skinned_meshes_rejects_out_of_range_manifest_ref);
    RUN_TEST(rebuild_skinned_meshes_sparse_slot_stays_empty);
    RUN_TEST(rebuild_skinned_meshes_no_manifest_is_vacuous);
    RUN_TEST(rebuild_skinned_meshes_replaces_existing);
    RUN_TEST(scene_restore_roundtrip);
    RUN_TEST(scene_restore_rejects_corrupt_materials);
    RUN_TEST(scene_restore_rejects_corrupt_meshes);
    RUN_TEST(scene_restore_rejects_corrupt_skinned);
    RUN_TEST(scene_restore_vacuous_for_bare_scene);
    RUN_TEST(gltf_rejects_accessor_count_past_buffer_view);
    RUN_TEST(gltf_rejects_accessor_offset_past_buffer_view);
    RUN_TEST(gltf_rejects_buffer_view_past_buffer);
    RUN_TEST(gltf_rejects_index_count_past_buffer_view);
    RUN_TEST(gltf_rejects_extreme_accessor_count_before_alloc);
    RUN_TEST(gltf_rejects_misaligned_accessor_offset);
    RUN_TEST(gltf_rejects_misaligned_buffer_view_offset);
    RUN_TEST(gltf_rejects_misaligned_index_accessor);
    RUN_TEST(gltf_accepts_well_formed_model);
    RUN_TEST(gltf_skinned_node_without_weights_no_overflow);
    RUN_TEST(gltf_non_float_inverse_bind_converted);
    RUN_TEST(gltf_non_float_position_converted);
    RUN_TEST(gltf_rejects_traversal_buffer_uri);
    RUN_TEST(gltf_rejects_backslash_buffer_uri);
    RUN_TEST(gltf_rejects_percent_encoded_buffer_uri);
    RUN_TEST(gltf_sparse_position_applies_overrides);
    RUN_TEST(gltf_normalized_u8_weights_load_safely);
    RUN_TEST(gltf_sparse_indices_change_topology);
    RUN_TEST(gltf_sparse_animation_output_applies_overrides);
    RUN_TEST(gltf_vfs_external_buffer_loads_via_vfs);
    RUN_TEST(gltf_texture_path_truncation_does_not_load_prefix_file);
    RUN_TEST(scene_world_transforms_child_before_parent);
    RUN_TEST(scene_world_transforms_parent_cycle_terminates);
    RUN_TEST(gltf_multi_primitive_mesh_emits_node_per_primitive);
    RUN_TEST(vfs_rejects_backslash_traversal);
    RUN_TEST(gltf_strided_anim_output_reads_strided_keys);
    RUN_TEST(gltf_strided_inverse_bind_reads_strided_joints);
    RUN_TEST(gltf_strided_anim_times_read_correctly);
    RUN_TEST(gltf_skin_root_keeps_non_joint_ancestor_transform);
    RUN_TEST(gltf_skin_root_identity_ancestor_adds_no_joint);
    RUN_TEST(gltf_msft_lod_links_authored_levels_and_skips_standalone_alternatives);
    RUN_TEST(gltf_msft_lod_extra_levels_are_dropped);
    RUN_TEST(gltf_msft_lod_invalid_ids_fall_back_without_cycles);
TEST_MAIN_END()
