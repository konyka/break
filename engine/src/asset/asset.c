#include <asset/asset.h>
#include <asset/async_loader.h>
#include <asset/vfs.h>
#include <scene/scene_serial.h> /* R607: BSCN_RES_* for asset_scene_rebind_textures */
#include <core/log.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define STBI_NO_FAILURE_STRINGS
#include <stb_image.h>

#define CGLTF_IMPLEMENTATION
#define CGLTF_NO_STRTOD
#include <cgltf.h>

static const char *asset_path_last_sep(const char *path) {
    const char *slash = strrchr(path, '/');
#if defined(ENGINE_PLATFORM_WINDOWS) || defined(_WIN32)
    const char *backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    return slash;
}

void asset_ctx_init(AssetCtx *ctx, RHIDevice *dev) {
    ctx->device = dev;
    ctx->vfs = NULL;
}

RHITexture asset_load_texture(AssetCtx *ctx, const char *path) {
    int w, h, channels;
    u8 *data;

    if (ctx->vfs) {
        usize sz = 0;
        u8 *raw = vfs_read_all(ctx->vfs, path, &sz);
        if (!raw) {
            LOG_ERROR("VFS: texture not found: %s", path);
            return RHI_HANDLE_NULL;
        }
        if (sz > (usize)INT32_MAX) {
            /* R144: stbi_load_from_memory takes int len — reject >2GB to prevent truncation */
            LOG_ERROR("Texture too large (>%d bytes): %s", INT32_MAX, path);
            free(raw);
            return RHI_HANDLE_NULL;
        }
        data = stbi_load_from_memory(raw, (int)sz, &w, &h, &channels, 4);
        free(raw);
    } else {
        data = stbi_load(path, &w, &h, &channels, 4);
    }

    if (!data) {
        LOG_ERROR("Failed to load texture: %s", path);
        return RHI_HANDLE_NULL;
    }

    RHITextureDesc desc = {
        .width      = (u32)w,
        .height     = (u32)h,
        .format     = RHI_FORMAT_R8G8B8A8_UNORM,
        .mip_levels = 1,
        .data       = data,
    };
    RHITexture tex = rhi_texture_create(ctx->device, &desc);
    stbi_image_free(data);

    if (!rhi_handle_valid(tex)) {
        LOG_ERROR("Failed to create GPU texture: %s", path);
    }
    return tex;
}

void asset_texture_free(AssetCtx *ctx, RHITexture tex) {
    if (rhi_handle_valid(tex)) rhi_texture_destroy(ctx->device, tex);
}

u32 asset_scene_rebind_textures(AssetCtx *ctx, Scene *scene,
                                const char *base_dir) {
    if (!ctx || !scene || !scene->resources || !scene->materials) return 0;
    /* Dedup cache: texture ref_index -> loaded handle. Cold path; one
     * allocation bounded by the manifest size (distinct texture entries
     * can't exceed resource_count). */
    typedef struct { u32 ref; RHITexture tex; } RebindCache;
    RebindCache *cache = (RebindCache *)calloc(scene->resource_count,
                                               sizeof(RebindCache));
    if (!cache) return 0;
    u32 cache_n = 0, rebound = 0;
    for (u32 i = 0; i < scene->resource_count; i++) {
        const SceneResource *me = &scene->resources[i];
        if (me->type != (u32)BSCN_RES_MATERIAL) continue;
        if (me->ref_index >= scene->material_count) continue; /* corrupt/mismatched */
        Material *mat = &scene->materials[me->ref_index];
        RHITexture *slots[5] = { &mat->albedo, &mat->metallic_roughness,
                                 &mat->normal_map, &mat->emissive,
                                 &mat->occlusion };
        for (u32 k = 0; k < 5; k++) {
            u32 ref = me->tex_slots[k];
            if (ref == ~0u || rhi_handle_valid(*slots[k])) continue;
            const SceneResource *te = NULL;
            for (u32 j = 0; j < scene->resource_count; j++) {
                if (scene->resources[j].type == (u32)BSCN_RES_TEXTURE &&
                    scene->resources[j].ref_index == ref) { te = &scene->resources[j]; break; }
            }
            if (!te || !te->path[0]) continue; /* unknown ref / no identity */
            RHITexture tex = RHI_HANDLE_NULL;
            for (u32 c = 0; c < cache_n; c++)
                if (cache[c].ref == ref) { tex = cache[c].tex; break; }
            if (!rhi_handle_valid(tex)) {
                char full[512];
                if (base_dir && *base_dir) {
                    int len = snprintf(full, sizeof(full), "%s/%s",
                                       base_dir, te->path);
                    if (len < 0 || (usize)len >= sizeof(full)) {
                        LOG_WARN("rebind: path too long: %s", te->path);
                        continue;
                    }
                } else {
                    usize pl = strlen(te->path);
                    if (pl >= sizeof(full)) {
                        LOG_WARN("rebind: path too long: %s", te->path);
                        continue;
                    }
                    memcpy(full, te->path, pl + 1);
                }
                tex = asset_load_texture(ctx, full);
                if (!rhi_handle_valid(tex)) continue; /* already logged */
                cache[cache_n].ref = ref;
                cache[cache_n].tex = tex;
                cache_n++;
            }
            *slots[k] = tex;
            rebound++;
        }
    }
    free(cache);
    return rebound;
}

/* R612: see asset.h. Host readback of the mesh's GPU buffers — the R186
 * MegaBuffer bake has done exactly this on DEVICE_LOCAL mesh buffers since
 * its introduction, on both backends. */
bool asset_mesh_geometry_reader(void *user, const Mesh *mesh, u32 mesh_index,
                                void *dst_vertices, usize vertex_bytes,
                                void *dst_indices, usize index_bytes) {
    (void)mesh_index;
    RHIDevice *dev = (RHIDevice *)user;
    if (!dev || !mesh || !dst_vertices) return false;
    if (!rhi_handle_valid(mesh->vertex_buf)) return false;
    if (!rhi_buffer_read(dev, mesh->vertex_buf, dst_vertices, 0, vertex_bytes))
        return false;
    if (mesh->index_count == 0) return true; /* non-indexed: no payload */
    if (!dst_indices || !rhi_handle_valid(mesh->index_buf)) return false;
    return rhi_buffer_read(dev, mesh->index_buf, dst_indices, 0, index_bytes);
}

/* R612: see asset.h. The manifest's mesh entries are the slot-count
 * authority; the geometry store supplies the bytes. */
bool asset_scene_rebuild_meshes(AssetCtx *ctx, Scene *scene) {
    if (!ctx || !scene) return false;

    /* Replace semantics (R606 mirror): destroy existing GPU buffers before
     * dropping the array. */
    for (u32 i = 0; i < scene->mesh_count; i++) {
        Mesh *m = &scene->meshes[i];
        if (rhi_handle_valid(m->vertex_buf))
            rhi_buffer_destroy(ctx->device, m->vertex_buf);
        if (rhi_handle_valid(m->index_buf))
            rhi_buffer_destroy(ctx->device, m->index_buf);
    }
    free(scene->meshes);
    scene->meshes = NULL;
    scene->mesh_count = 0;

    /* mesh_count = max manifest mesh ref_index + 1; an out-of-range ref is
     * corrupt (same rule as scene_rebuild_materials_from_manifest). */
    u32 max_ref = 0;
    bool any = false;
    for (u32 i = 0; i < scene->resource_count; i++) {
        const SceneResource *r = &scene->resources[i];
        if (r->type != (u32)BSCN_RES_MESH) continue;
        if (r->ref_index >= scene->resource_count) return false;
        if (!any || r->ref_index > max_ref) max_ref = r->ref_index;
        any = true;
    }
    u32 mesh_count = any ? max_ref + 1u : 0u;

    /* Geometry records must name a declared slot — orphan geometry means the
     * manifest and the payload disagree about the scene. */
    for (u32 i = 0; i < scene->mesh_geometry_count; i++) {
        if (scene->mesh_geometry[i].mesh_index >= mesh_count) return false;
    }
    if (mesh_count == 0) return true; /* nothing declared: vacuous */

    Mesh *arr = (Mesh *)calloc(mesh_count, sizeof(Mesh));
    if (!arr) return false;

    for (u32 i = 0; i < scene->mesh_geometry_count; i++) {
        const SceneMeshGeometry *g = &scene->mesh_geometry[i];
        Mesh *m = &arr[g->mesh_index];
        u32 material_idx = 0;
        for (u32 j = 0; j < scene->resource_count; j++) {
            const SceneResource *r = &scene->resources[j];
            if (r->type != (u32)BSCN_RES_MESH || r->ref_index != g->mesh_index)
                continue;
            if (r->flags & 1u) {
                /* The inline descriptor's counts must agree with the
                 * payload; a mismatch means one of them was tampered with. */
                if (r->u0 != g->index_count || r->u1 != g->vertex_count)
                    goto fail;
                material_idx = r->u2;
            }
            break;
        }
        RHIBufferDesc vd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                             .size = (usize)g->vertex_count * BSCN_MESH_VERTEX_STRIDE,
                             .initial_data = g->vertices };
        m->vertex_buf = rhi_buffer_create(ctx->device, &vd);
        if (!rhi_handle_valid(m->vertex_buf)) goto fail;
        if (g->index_count > 0) {
            RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                                 .size = (usize)g->index_count * sizeof(u32),
                                 .initial_data = g->indices };
            m->index_buf = rhi_buffer_create(ctx->device, &id);
            if (!rhi_handle_valid(m->index_buf)) goto fail;
        }
        m->index_count = g->index_count;
        m->vertex_count = g->vertex_count;
        m->material_idx = material_idx;
        /* AABB from the geometry itself — the only source that cannot lie
         * about what was actually saved. */
        m->aabb_min = vec3(1e30f, 1e30f, 1e30f);
        m->aabb_max = vec3(-1e30f, -1e30f, -1e30f);
        for (u32 vi = 0; vi < g->vertex_count; vi++) {
            const f32 *p = (const f32 *)(g->vertices +
                (usize)vi * BSCN_MESH_VERTEX_STRIDE);
            f32 *mn = m->aabb_min.e, *mx = m->aabb_max.e;
            for (u32 c = 0; c < 3; c++) {
                if (p[c] < mn[c]) mn[c] = p[c];
                if (p[c] > mx[c]) mx[c] = p[c];
            }
        }
    }
    scene->meshes = arr;
    scene->mesh_count = mesh_count;
    return true;

fail:
    for (u32 i = 0; i < mesh_count; i++) {
        if (rhi_handle_valid(arr[i].vertex_buf))
            rhi_buffer_destroy(ctx->device, arr[i].vertex_buf);
        if (rhi_handle_valid(arr[i].index_buf))
            rhi_buffer_destroy(ctx->device, arr[i].index_buf);
    }
    free(arr);
    return false;
}

/* R613: see asset.h. Host readback of the skinned mesh's GPU buffers — the
 * same R186-proven path as the static reader. */
bool asset_skinned_mesh_geometry_reader(void *user,
                                        const SkinnedMesh *mesh,
                                        u32 mesh_index,
                                        void *dst_vertices,
                                        usize vertex_bytes,
                                        void *dst_indices,
                                        usize index_bytes) {
    (void)mesh_index;
    RHIDevice *dev = (RHIDevice *)user;
    if (!dev || !mesh || !dst_vertices) return false;
    if (!rhi_handle_valid(mesh->vertex_buf)) return false;
    if (!rhi_buffer_read(dev, mesh->vertex_buf, dst_vertices, 0, vertex_bytes))
        return false;
    if (mesh->index_count == 0) return true; /* non-indexed: no payload */
    if (!dst_indices || !rhi_handle_valid(mesh->index_buf)) return false;
    return rhi_buffer_read(dev, mesh->index_buf, dst_indices, 0, index_bytes);
}

/* R613: see asset.h. The manifest's skinned-mesh entries are the slot-count
 * authority; the geometry store supplies the bytes. Mirrors
 * asset_scene_rebuild_meshes minus the AABB (skinned meshes carry none). */
bool asset_scene_rebuild_skinned_meshes(AssetCtx *ctx, Scene *scene) {
    if (!ctx || !scene) return false;

    /* Replace semantics (R606 mirror): destroy existing GPU buffers before
     * dropping the array. */
    for (u32 i = 0; i < scene->skinned_mesh_count; i++) {
        SkinnedMesh *m = &scene->skinned_meshes[i];
        if (rhi_handle_valid(m->vertex_buf))
            rhi_buffer_destroy(ctx->device, m->vertex_buf);
        if (rhi_handle_valid(m->index_buf))
            rhi_buffer_destroy(ctx->device, m->index_buf);
    }
    free(scene->skinned_meshes);
    scene->skinned_meshes = NULL;
    scene->skinned_mesh_count = 0;

    /* skinned_mesh_count = max manifest skinned-mesh ref_index + 1; an
     * out-of-range ref is corrupt (same rule as
     * scene_rebuild_materials_from_manifest). */
    u32 max_ref = 0;
    bool any = false;
    for (u32 i = 0; i < scene->resource_count; i++) {
        const SceneResource *r = &scene->resources[i];
        if (r->type != (u32)BSCN_RES_SKINNED_MESH) continue;
        if (r->ref_index >= scene->resource_count) return false;
        if (!any || r->ref_index > max_ref) max_ref = r->ref_index;
        any = true;
    }
    u32 mesh_count = any ? max_ref + 1u : 0u;

    /* Geometry records must name a declared slot — orphan geometry means the
     * manifest and the payload disagree about the scene. */
    for (u32 i = 0; i < scene->skinned_mesh_geometry_count; i++) {
        if (scene->skinned_mesh_geometry[i].mesh_index >= mesh_count)
            return false;
    }
    if (mesh_count == 0) return true; /* nothing declared: vacuous */

    SkinnedMesh *arr = (SkinnedMesh *)calloc(mesh_count, sizeof(SkinnedMesh));
    if (!arr) return false;

    for (u32 i = 0; i < scene->skinned_mesh_geometry_count; i++) {
        const SceneMeshGeometry *g = &scene->skinned_mesh_geometry[i];
        SkinnedMesh *m = &arr[g->mesh_index];
        u32 material_idx = 0;
        for (u32 j = 0; j < scene->resource_count; j++) {
            const SceneResource *r = &scene->resources[j];
            if (r->type != (u32)BSCN_RES_SKINNED_MESH ||
                r->ref_index != g->mesh_index)
                continue;
            if (r->flags & 1u) {
                /* The inline descriptor's counts must agree with the
                 * payload; a mismatch means one of them was tampered with. */
                if (r->u0 != g->index_count || r->u1 != g->vertex_count)
                    goto fail;
                material_idx = r->u2;
            }
            break;
        }
        RHIBufferDesc vd = { .usage = RHI_BUFFER_USAGE_VERTEX,
                             .size = (usize)g->vertex_count *
                                     BSCN_SKINNED_MESH_VERTEX_STRIDE,
                             .initial_data = g->vertices };
        m->vertex_buf = rhi_buffer_create(ctx->device, &vd);
        if (!rhi_handle_valid(m->vertex_buf)) goto fail;
        if (g->index_count > 0) {
            RHIBufferDesc id = { .usage = RHI_BUFFER_USAGE_INDEX,
                                 .size = (usize)g->index_count * sizeof(u32),
                                 .initial_data = g->indices };
            m->index_buf = rhi_buffer_create(ctx->device, &id);
            if (!rhi_handle_valid(m->index_buf)) goto fail;
        }
        m->index_count = g->index_count;
        m->vertex_count = g->vertex_count;
        m->material_idx = material_idx;
        m->skinned = true;
    }
    scene->skinned_meshes = arr;
    scene->skinned_mesh_count = mesh_count;
    return true;

fail:
    for (u32 i = 0; i < mesh_count; i++) {
        if (rhi_handle_valid(arr[i].vertex_buf))
            rhi_buffer_destroy(ctx->device, arr[i].vertex_buf);
        if (rhi_handle_valid(arr[i].index_buf))
            rhi_buffer_destroy(ctx->device, arr[i].index_buf);
    }
    free(arr);
    return false;
}

/* R615: see asset.h. Composition of the four rebuild steps in dependency
 * order; each step's own validation/rollback semantics apply (R606/R612/
 * R613), and the R607 rebind stays best-effort. */
bool asset_scene_restore(AssetCtx *ctx, Scene *scene,
                         const char *texture_base_dir) {
    if (!ctx || !scene) return false;
    if (!scene_rebuild_materials_from_manifest(scene)) return false;
    if (!asset_scene_rebuild_meshes(ctx, scene)) return false;
    if (!asset_scene_rebuild_skinned_meshes(ctx, scene)) return false;
    asset_scene_rebind_textures(ctx, scene, texture_base_dir);
    return true;
}

typedef struct {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
} Vertex;

typedef struct {
    f32 pos[3];
    f32 normal[3];
    f32 uv[2];
    u32 joints[4];
    f32 weights[4];
} SkinnedVertex;

#define GLTF_MAX_SCENE_ITEMS     100000u
#define GLTF_MAX_VERTEX_COUNT    10000000u
#define GLTF_MAX_INDEX_COUNT     30000000u
#define GLTF_MAX_KEYFRAME_COUNT  1000000u

static bool gltf_count_fits_u32(cgltf_size count) {
    return count <= (cgltf_size)UINT32_MAX;
}

static bool gltf_count_fits_size(cgltf_size count, usize elem_size) {
    if (elem_size == 0) return false;
    return (usize)count <= SIZE_MAX / elem_size;
}

static bool gltf_count_bounded(cgltf_size count, u32 max_count, usize elem_size) {
    return gltf_count_fits_u32(count) &&
           count <= (cgltf_size)max_count &&
           gltf_count_fits_size(count, elem_size);
}

static bool cgltf_accessor_is_type(cgltf_accessor *acc, cgltf_type type) {
    return acc && acc->type == type;
}

static bool gltf_uri_safe(const char *uri) {
    if (!uri || !*uri) return false;
    if (uri[0] == '/' || uri[0] == '\\') return false;
    /* R422: cgltf percent-decodes the uri AFTER combining it with the gltf
     * directory (cgltf_decode_uri in cgltf_load_buffer_file), so "%2e%2e/"
     * decodes to "../" only after this raw-text check has run — a traversal
     * that no literal ".." scan can see. Reject percent-encoding outright;
     * legitimate relative asset paths never need it. (Images are combined
     * and loaded engine-side via asset_load_texture, never through cgltf's
     * decode, but sharing this guard keeps both paths uniformly strict.) */
    if (strchr(uri, '%')) return false;
    /* Same rule as the VFS (vfs_rel_path_safe): no backslash (on Windows it
     * is a separator, so it would carry "..\\" past the VFS check), no
     * drive letter and no empty, "." or ".." segment, so a URI the parser
     * accepts is also a path the VFS will open instead of rejecting later. */
    if (strchr(uri, '\\') || strchr(uri, ':')) return false;
    const char *p = uri;
    for (;;) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (len == 0u || (len == 1u && p[0] == '.') ||
            (len == 2u && p[0] == '.' && p[1] == '.'))
            return false;
        if (!slash) break;
        p = slash + 1;
    }
    return true;
}

/* R415: external buffer URIs went straight to cgltf_load_buffers with no path
 * check — the R353 gltf_uri_safe guard only covered image URIs, so a file
 * could point a buffer at "../../etc/..." and have cgltf read it. NULL (GLB
 * binary chunk) and data: URIs are loaded inline and need no check. */
static bool gltf_buffer_uris_safe(const cgltf_data *data, const char *path) {
    for (cgltf_size bi = 0; bi < data->buffers_count; bi++) {
        const char *uri = data->buffers[bi].uri;
        if (!uri || strncmp(uri, "data:", 5) == 0) continue;
        if (!gltf_uri_safe(uri)) {
            LOG_ERROR("glTF: rejecting unsafe buffer uri '%s': %s", uri, path);
            return false;
        }
    }
    return true;
}

/* R426: in VFS mode cgltf_load_buffers resolves external buffer URIs with its
 * own fopen, bypassing the VFS — a pak-mounted .gltf would read same-named
 * files from disk. Load external buffers through the VFS here and hand cgltf
 * the bytes; cgltf_load_buffers skips buffers whose data is already set, so it
 * still handles the GLB binary chunk and data: URIs (neither touches the
 * filesystem). Runs after gltf_buffer_uris_safe, so uri is a safe relative
 * path with no percent-encoding. */
static cgltf_result gltf_load_buffers_vfs(VFS *vfs, cgltf_data *data, const char *gltf_path) {
    for (cgltf_size bi = 0; bi < data->buffers_count; bi++) {
        cgltf_buffer *buf = &data->buffers[bi];
        if (buf->data || !buf->uri || strncmp(buf->uri, "data:", 5) == 0) continue;

        /* Mirror cgltf_combine_paths: gltf directory + uri. */
        char full[1024];
        const char *slash = asset_path_last_sep(gltf_path);
        usize dir_len = slash ? (usize)(slash - gltf_path + 1) : 0;
        if (dir_len >= sizeof(full) || strlen(buf->uri) >= sizeof(full) - dir_len) {
            LOG_ERROR("glTF: buffer uri path too long: %s", gltf_path);
            return cgltf_result_invalid_options;
        }
        memcpy(full, gltf_path, dir_len);
        strcpy(full + dir_len, buf->uri);

        usize sz = 0;
        u8 *raw = vfs_read_all(vfs, full, &sz);
        if (!raw) {
            LOG_ERROR("VFS: glTF buffer not found: %s", full);
            return cgltf_result_file_not_found;
        }
        /* cgltf_validate bounds bufferViews against the DECLARED byteLength,
         * so the VFS bytes must cover it in full. */
        if (sz < (usize)buf->size) {
            LOG_ERROR("VFS: glTF buffer too short (%zu < %llu): %s",
                      sz, (unsigned long long)buf->size, full);
            free(raw);
            return cgltf_result_data_too_short;
        }
        /* vfs_read_all mallocs; cgltf_free releases via memory_free (free). */
        buf->data = raw;
        buf->data_free_method = cgltf_data_free_method_memory_free;
    }
    return cgltf_result_success;
}

static RHITexture load_gltf_texture(AssetCtx *ctx, const char *gltf_path, cgltf_texture *tex) {
    if (!tex || !tex->image || !tex->image->uri) return RHI_HANDLE_NULL;
    /* R353: reject path escape in image.uri (pairs with vfs_rel_path_safe). */
    if (!gltf_uri_safe(tex->image->uri)) {
        LOG_WARN("glTF: rejecting unsafe texture uri '%s'", tex->image->uri);
        return RHI_HANDLE_NULL;
    }
    char tex_path[512];
    const char *last_slash = asset_path_last_sep(gltf_path);
    usize dir_len = last_slash ? (usize)(last_slash - gltf_path + 1) : 0;
    usize uri_len = strlen(tex->image->uri);
    if (dir_len >= sizeof(tex_path) || uri_len >= sizeof(tex_path) - dir_len) {
        LOG_WARN("glTF: texture uri path too long: %s", gltf_path);
        return RHI_HANDLE_NULL;
    }
    if (last_slash) {
        memcpy(tex_path, gltf_path, dir_len);
        memcpy(tex_path + dir_len, tex->image->uri, uri_len + 1);
    } else {
        memcpy(tex_path, tex->image->uri, uri_len + 1);
    }
    return asset_load_texture(ctx, tex_path);
}

/* R426: load_gltf_texture is called per material texture slot with no dedup,
 * so N materials sharing one cgltf_image uploaded N identical GPU textures.
 * During the material loop, cache the loaded handle by image index (cgltf
 * images are a contiguous array, pointer diff = index). The shared handle is
 * safe to store in several materials: RHI handles are generational, so the
 * duplicate rhi_texture_destroy in asset_scene_free is a no-op. */
static RHITexture load_gltf_texture_cached(AssetCtx *ctx, const char *gltf_path,
                                           cgltf_texture *tex, const cgltf_data *data,
                                           RHITexture *cache, u8 *tried) {
    if (!tex || !tex->image) return RHI_HANDLE_NULL;
    if (!cache || !tried) return load_gltf_texture(ctx, gltf_path, tex); /* OOM: no dedup */
    usize idx = (usize)(tex->image - data->images);
    if (idx >= data->images_count) return load_gltf_texture(ctx, gltf_path, tex);
    if (!tried[idx]) {
        tried[idx] = 1;
        cache[idx] = load_gltf_texture(ctx, gltf_path, tex);
    }
    return cache[idx];
}

/* R604: record which uri a texture handle was loaded from so the BSCN
 * serializer can fill SceneResource.path — the glTF image uri (as authored,
 * relative to the glTF file) is the texture's content-stable identity,
 * unlike the handle index, which is meaningless across processes. Dedup by
 * handle (R426 shares one handle across materials/slots). Tracking failure
 * is non-fatal: the manifest is advisory and an incomplete one still loads. */
static void scene_track_texture_source(Scene *scene, RHITexture tex,
                                       const cgltf_texture *src) {
    if (!scene || !rhi_handle_valid(tex) || !src || !src->image ||
        !src->image->uri) return;
    for (u32 i = 0; i < scene->texture_source_count; i++)
        if (scene->texture_sources[i].handle_index == tex.index) return;
    u32 n = scene->texture_source_count;
    SceneTextureSource *grown = (SceneTextureSource *)realloc(
        scene->texture_sources, (usize)(n + 1) * sizeof(*grown));
    if (!grown) {
        LOG_WARN("glTF: texture source tracking OOM — path manifest incomplete");
        return;
    }
    scene->texture_sources = grown;
    grown[n].handle_index = tex.index;
    snprintf(grown[n].uri, sizeof(grown[n].uri), "%s", src->image->uri);
    scene->texture_source_count = n + 1;
}

/* R604: load + source-track in one place so no material slot can forget the
 * manifest entry (the BSCN texture path is only as complete as this list). */
static RHITexture load_gltf_texture_tracked(AssetCtx *ctx, const char *gltf_path,
                                            cgltf_texture *tex, const cgltf_data *data,
                                            RHITexture *cache, u8 *tried, Scene *scene) {
    RHITexture t = load_gltf_texture_cached(ctx, gltf_path, tex, data, cache, tried);
    scene_track_texture_source(scene, t, tex);
    return t;
}

static const u8 *cgltf_buffer_data(cgltf_accessor *acc) {
    if (!acc || !acc->buffer_view) return NULL;
    cgltf_buffer_view *bv = acc->buffer_view;
    /* R109-2: Validate buffer and buffer->data to prevent NULL + offset
     * from producing a non-NULL dangling pointer that callers won't detect. */
    if (!bv->buffer || !bv->buffer->data) return NULL;
    return (const u8 *)bv->buffer->data + bv->offset + acc->offset;
}

static usize cgltf_accessor_stride(cgltf_accessor *acc) {
    /* R249: honor the accessor byte stride. cgltf's fixup sets acc->stride to the
     * bufferView's byteStride, or the compact element size when byteStride==0
     * (see cgltf_fixup_pointers). The previous compact-only computation ignored
     * interleaved buffers (byteStride > element size), so pos/normal/uv/joints/
     * weights were read from wrong offsets and meshes came out mangled. For
     * compact (non-interleaved) accessors acc->stride already equals the element
     * size, so this is byte-identical there. */
    if (acc->stride) return (usize)acc->stride;
    cgltf_size component_size = cgltf_component_size(acc->component_type);
    return component_size * cgltf_num_components(acc->type);
}

/* R391: glTF 2.0 §3.6.2.4 requires an accessor's offset into its buffer
 * (bufferView.byteOffset + accessor.byteOffset) and its byteStride to both be
 * multiples of the component size. cgltf_validate checks sizes, not alignment.
 *
 * Nothing enforced it, and every reader dereferences a typed pointer built from
 * those file-controlled offsets — ours in the attribute and animation loops, and
 * cgltf's own cgltf_component_read_float (*(const float *)in) and
 * cgltf_calc_index_bound (((unsigned short *)data)[i]). A non-conforming file
 * therefore produces misaligned loads (UBSan: "load of misaligned address ...
 * which requires 4 byte alignment", found by fuzz_asset_gltf). That is UB in C
 * and a SIGBUS on strict-alignment targets such as ARM.
 *
 * Checked against the resolved pointer rather than the offset sum alone, because
 * buffer->data for a GLB points into the binary chunk: a file whose JSON chunk
 * length is not the spec-mandated multiple of 4 lands the chunk itself at an odd
 * address, and then a perfectly conforming offset is still misaligned.
 *
 * Runs before cgltf_validate, not after: validate calls cgltf_calc_index_bound,
 * so by the time it returns the misaligned read has already happened. Only
 * integer arithmetic on uintptr_t is used, never a computed pointer, since an
 * out-of-range offset would make forming one UB in its own right. */
static bool gltf_span_aligned(const cgltf_buffer_view *view, cgltf_size offset,
                              cgltf_size stride, cgltf_size cs) {
    if (!view || !view->buffer || cs == 0) return true;
    uintptr_t base = (uintptr_t)view->buffer->data + (uintptr_t)view->offset + (uintptr_t)offset;
    return (base % (uintptr_t)cs) == 0 && (stride % cs) == 0;
}

static bool gltf_accessors_aligned(const cgltf_data *data, const char *path) {
    for (cgltf_size i = 0; i < data->accessors_count; i++) {
        const cgltf_accessor *acc = &data->accessors[i];
        cgltf_size cs = cgltf_component_size(acc->component_type);

        if (!gltf_span_aligned(acc->buffer_view, acc->offset, acc->stride, cs)) {
            LOG_ERROR("glTF accessor %u misaligned (component size %u): %s",
                      (u32)i, (u32)cs, path);
            return false;
        }
        /* Sparse indices and values carry their own views, offsets and component
         * type, and are read by the same unaligned-unsafe helpers. */
        if (acc->is_sparse) {
            cgltf_size ics = cgltf_component_size(acc->sparse.indices_component_type);
            if (!gltf_span_aligned(acc->sparse.indices_buffer_view,
                                   acc->sparse.indices_byte_offset, ics, ics) ||
                !gltf_span_aligned(acc->sparse.values_buffer_view,
                                   acc->sparse.values_byte_offset, cs, cs)) {
                LOG_ERROR("glTF accessor %u sparse data misaligned: %s", (u32)i, path);
                return false;
            }
        }
    }
    return true;
}

static bool gltf_counts_bounded(const cgltf_data *data, const char *path) {
    if (!gltf_count_bounded(data->nodes_count, GLTF_MAX_SCENE_ITEMS, sizeof(SceneNode)) ||
        !gltf_count_bounded(data->meshes_count, GLTF_MAX_SCENE_ITEMS, sizeof(Mesh)) ||
        !gltf_count_bounded(data->materials_count, GLTF_MAX_SCENE_ITEMS, sizeof(Material))) {
        LOG_ERROR("glTF scene count exceeds loader limits: %s", path);
        return false;
    }

    for (cgltf_size i = 0; i < data->accessors_count; i++) {
        const cgltf_accessor *acc = &data->accessors[i];
        usize elem_size = cgltf_component_size(acc->component_type) * cgltf_num_components(acc->type);
        u32 max_count = acc->type == cgltf_type_scalar ? GLTF_MAX_INDEX_COUNT : GLTF_MAX_VERTEX_COUNT;
        if (!gltf_count_bounded(acc->count, max_count, elem_size ? elem_size : 1u)) {
            LOG_ERROR("glTF accessor %u count exceeds loader limits: %s", (u32)i, path);
            return false;
        }
    }

    for (cgltf_size i = 0; i < data->skins_count; i++) {
        if (!gltf_count_bounded(data->skins[i].joints_count, GLTF_MAX_SCENE_ITEMS, sizeof(Mat4))) {
            LOG_ERROR("glTF skin %u joint count exceeds loader limits: %s", (u32)i, path);
            return false;
        }
    }

    for (cgltf_size ai = 0; ai < data->animations_count; ai++) {
        const cgltf_animation *anim = &data->animations[ai];
        if (!gltf_count_bounded(anim->channels_count, GLTF_MAX_SCENE_ITEMS, sizeof(cgltf_animation_channel)) ||
            !gltf_count_bounded(anim->samplers_count, GLTF_MAX_SCENE_ITEMS, sizeof(cgltf_animation_sampler))) {
            LOG_ERROR("glTF animation %u count exceeds loader limits: %s", (u32)ai, path);
            return false;
        }
        for (cgltf_size si = 0; si < anim->samplers_count; si++) {
            const cgltf_animation_sampler *samp = &anim->samplers[si];
            if (samp->input && !gltf_count_bounded(samp->input->count, GLTF_MAX_KEYFRAME_COUNT, sizeof(f32))) {
                LOG_ERROR("glTF animation %u sampler %u has too many keyframes: %s", (u32)ai, (u32)si, path);
                return false;
            }
        }
    }

    return true;
}

/* R415: read a VEC3 float attribute (POSITION/NORMAL) into a strided
 * destination. The raw memcpy fast path is only valid when the accessor is
 * actually float VEC3 — cgltf_validate does not check component types, so a
 * file declaring e.g. POSITION as UNSIGNED_BYTE was reinterpreted as f32 and
 * over-read (12 bytes/vertex out of a 3-byte/vertex span). Convert through
 * cgltf in that case, mirroring the R278/R279 weights/UV handling. */
static void gltf_read_vec3_attr(cgltf_accessor *acc, u32 count, u8 *dst, usize dst_stride) {
    /* R422: a sparse float VEC3 accessor's buffer data is only the BASE — the
     * sparse overrides live in separate views that the memcpy fast path never
     * applies, silently producing wrong geometry. Take cgltf's conversion
     * path (which honours sparse) for any sparse accessor. */
    if (acc->component_type == cgltf_component_type_r_32f &&
        cgltf_accessor_is_type(acc, cgltf_type_vec3) &&
        !acc->is_sparse) {
        const u8 *d = cgltf_buffer_data(acc);
        usize s = cgltf_accessor_stride(acc);
        for (u32 vi = 0; d && vi < count; vi++) {
            memcpy(dst + vi * dst_stride, d + vi * s, sizeof(f32) * 3);
        }
    } else {
        for (u32 vi = 0; vi < count; vi++) {
            cgltf_accessor_read_float(acc, vi, (f32 *)(dst + vi * dst_stride), 3);
        }
    }
}

typedef struct {
    u32 ids[2];
    u32 count;
    bool present;
} GltfLodIds;

/* R705: MSFT_lod is an unprocessed cgltf extension, so ids are parsed from its
 * raw JSON object text. Only a plain array of non-negative integers is
 * accepted; anything else makes the whole MSFT_lod graph invalid. */
/* A skin root joint's global transform includes every ancestor node, joints
 * or not (glTF 2.0 skinning: jointMatrix = globalTransform(joint) * IBM).
 * The skeleton only walks joint parents, so each distinct non-joint parent of
 * a root joint becomes one synthetic root joint whose constant T/R/S channels
 * reproduce that parent's world transform. Up to GLTF_SKIN_MAX_ANCESTORS. */
#define GLTF_SKIN_MAX_ANCESTORS 8u

static bool gltf_mat_is_identity(const f32 *m) {
    for (u32 i = 0; i < 16; i++) {
        f32 want = (i % 5u == 0u) ? 1.0f : 0.0f;
        if (fabsf(m[i] - want) > 1e-6f) return false;
    }
    return true;
}

/* Column-major affine matrix -> T, R (unit quaternion xyzw), S. A negative
 * determinant is carried by negating the x scale. */
static void gltf_decompose(const f32 *m, f32 t[3], f32 q[4], f32 sc[3]) {
    f32 c[3][3];
    for (u32 k = 0; k < 3; k++) {
        f32 len = sqrtf(m[k * 4] * m[k * 4] + m[k * 4 + 1] * m[k * 4 + 1] +
                        m[k * 4 + 2] * m[k * 4 + 2]);
        sc[k] = len;
        f32 inv = len > 0.0f ? 1.0f / len : 0.0f;
        for (u32 r = 0; r < 3; r++) c[k][r] = m[k * 4 + r] * inv;
    }
    f32 det = c[0][0] * (c[1][1] * c[2][2] - c[2][1] * c[1][2]) -
              c[1][0] * (c[0][1] * c[2][2] - c[2][1] * c[0][2]) +
              c[2][0] * (c[0][1] * c[1][2] - c[1][1] * c[0][2]);
    if (det < 0.0f) {
        sc[0] = -sc[0];
        for (u32 r = 0; r < 3; r++) c[0][r] = -c[0][r];
    }
    t[0] = m[12]; t[1] = m[13]; t[2] = m[14];
    /* c[col][row]: rotation element R(row, col) = c[col][row]. */
    f32 r00 = c[0][0], r11 = c[1][1], r22 = c[2][2];
    f32 tr = r00 + r11 + r22;
    if (tr > 0.0f) {
        f32 s4 = sqrtf(tr + 1.0f) * 2.0f;
        q[3] = 0.25f * s4;
        q[0] = (c[1][2] - c[2][1]) / s4;
        q[1] = (c[2][0] - c[0][2]) / s4;
        q[2] = (c[0][1] - c[1][0]) / s4;
    } else if (r00 > r11 && r00 > r22) {
        f32 s4 = sqrtf(1.0f + r00 - r11 - r22) * 2.0f;
        q[3] = (c[1][2] - c[2][1]) / s4;
        q[0] = 0.25f * s4;
        q[1] = (c[1][0] + c[0][1]) / s4;
        q[2] = (c[2][0] + c[0][2]) / s4;
    } else if (r11 > r22) {
        f32 s4 = sqrtf(1.0f + r11 - r00 - r22) * 2.0f;
        q[3] = (c[2][0] - c[0][2]) / s4;
        q[0] = (c[1][0] + c[0][1]) / s4;
        q[1] = 0.25f * s4;
        q[2] = (c[2][1] + c[1][2]) / s4;
    } else {
        f32 s4 = sqrtf(1.0f + r22 - r00 - r11) * 2.0f;
        q[3] = (c[0][1] - c[1][0]) / s4;
        q[0] = (c[2][0] + c[0][2]) / s4;
        q[1] = (c[2][1] + c[1][2]) / s4;
        q[2] = 0.25f * s4;
    }
    f32 ql = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (ql > 0.0f) for (u32 i = 0; i < 4; i++) q[i] /= ql;
}

static bool gltf_lod_parse_ids(const cgltf_node *node, u32 node_index, GltfLodIds *out) {
    memset(out, 0, sizeof(*out));
    for (cgltf_size e = 0; e < node->extensions_count; e++) {
        const cgltf_extension *ext = &node->extensions[e];
        if (strcmp(ext->name, "MSFT_lod") != 0) continue;
        out->present = true;
        const char *p = ext->data ? strstr(ext->data, "\"ids\"") : NULL;
        if (!p) return false;
        p = strchr(p + 5, '[');
        if (!p) return false;
        p++;
        u32 total = 0;
        for (;;) {
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p == ']') { p++; break; }
            if (*p < '0' || *p > '9') return false;
            u64 id = 0;
            while (*p >= '0' && *p <= '9') {
                id = id * 10u + (u32)(*p++ - '0');
                if (id > UINT32_MAX) return false;
            }
            if (total < 2u) out->ids[total] = (u32)id;
            total++;
            if (total > 1024u) return false;
            while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
            if (*p == ',') { p++; continue; }
            if (*p == ']') { p++; break; }
            return false;
        }
        out->count = total < 2u ? total : 2u;
        if (total > 2u)
            LOG_WARN("glTF MSFT_lod: node %u lists %u levels; keeping the first two, dropping %u",
                     node_index, total, total - 2u);
        return true;
    }
    return true;
}

static bool gltf_lod_graph_valid(const cgltf_data *data, const GltfLodIds *infos) {
    for (u32 i = 0; i < data->nodes_count; i++) {
        if (!infos[i].present) continue;
        for (u32 j = 0; j < infos[i].count; j++) {
            u32 id = infos[i].ids[j];
            /* Direct alternatives only. Besides keeping the import bounded,
             * rejecting nested links makes cycles impossible by construction. */
            if (id >= data->nodes_count || id == i || infos[id].present) return false;
        }
    }
    return true;
}

/* R431 (CONTENT LOSS): a glTF mesh with MULTIPLE PRIMITIVES (common: one
 * mesh, several materials) produces one Mesh/SkinnedMesh per primitive, but
 * the node used to keep only the FIRST — primitives 2..N were loaded yet
 * never rendered. Emit one SceneNode PER PRIMITIVE: once the original node
 * already references a mesh, each further primitive gets a duplicate of it
 * (same transform/parent/skin flags) appended after the cgltf node range,
 * pointing at its own mesh index. Original node indices are unchanged, so
 * parent_index needs no remap; consumers simply see more nodes. */
static SceneNode *gltf_primitive_node(Scene *scene, SceneNode *sn,
                                      u32 *extra_next, u32 node_cap) {
    if (sn->mesh_index == UINT32_MAX && sn->skin_mesh_index == UINT32_MAX)
        return sn;
    if (*extra_next >= node_cap) return NULL; /* R415-style defensive clamp */
    SceneNode *dup = &scene->nodes[*extra_next];
    *dup = *sn;
    dup->mesh_index = UINT32_MAX;
    dup->skin_mesh_index = UINT32_MAX;
    (*extra_next)++;
    return dup;
}

bool asset_load_gltf(AssetCtx *ctx, const char *path, Scene *out_scene) {
    cgltf_options opts = {0};
    cgltf_data *data = NULL;
    cgltf_result result;

    if (ctx->vfs) {
        usize sz = 0;
        u8 *raw = vfs_read_all(ctx->vfs, path, &sz);
        if (!raw) {
            LOG_ERROR("VFS: glTF not found: %s", path);
            return false;
        }
        result = cgltf_parse(&opts, raw, sz, &data);
        free(raw);
        if (result != cgltf_result_success) {
            LOG_ERROR("cgltf parse failed (%d): %s", result, path);
            return false;
        }
        if (!gltf_buffer_uris_safe(data, path)) {
            cgltf_free(data);
            return false;
        }
        /* R426: external buffers via the VFS (see gltf_load_buffers_vfs);
         * cgltf_load_buffers then only handles GLB/data: buffers. */
        result = gltf_load_buffers_vfs(ctx->vfs, data, path);
        if (result == cgltf_result_success)
            result = cgltf_load_buffers(&opts, data, path);
    } else {
        result = cgltf_parse_file(&opts, path, &data);
        if (result != cgltf_result_success) {
            LOG_ERROR("cgltf parse failed (%d): %s", result, path);
            return false;
        }
        if (!gltf_buffer_uris_safe(data, path)) {
            cgltf_free(data);
            return false;
        }
        result = cgltf_load_buffers(&opts, data, path);
    }

    if (result != cgltf_result_success) {
        LOG_ERROR("cgltf buffer load failed (%d): %s", result, path);
        cgltf_free(data);
        return false;
    }

    /* R390: neither cgltf_parse nor cgltf_load_buffers bounds check the data —
     * that is what cgltf_validate is for, and it was never called. The two
     * invariants it establishes are exactly the ones every read below assumes:
     * an accessor's span (offset + stride * (count - 1) + element_size) fits in
     * its bufferView, and a bufferView (offset + size) fits in its buffer.
     *
     * Without it, cgltf_buffer_data returns buffer->data + view->offset +
     * accessor->offset and the attribute loops walk accessor->count elements
     * from there, all four values straight from the file. A model declaring
     * count = 200000 against a 36-byte bufferView read 2.4 MB past a 36-byte
     * heap block (ASan: READ of size 12 after a 36-byte region) — a crash, or
     * adjacent heap contents copied into vertex buffers. */
    /* R391: must precede cgltf_validate — see gltf_accessors_aligned. */
    if (!gltf_accessors_aligned(data, path)) {
        cgltf_free(data);
        return false;
    }

    if (!gltf_counts_bounded(data, path)) {
        cgltf_free(data);
        return false;
    }

    result = cgltf_validate(data);
    if (result != cgltf_result_success) {
        LOG_ERROR("cgltf validation failed (%d): %s", result, path);
        cgltf_free(data);
        return false;
    }

    u32 total_meshes = 0;
    u32 total_skinned = 0;
    /* R431: extra SceneNodes for meshes with multiple primitives (see
     * gltf_primitive_node) — one duplicate per primitive past the first. */
    u32 total_extra_nodes = 0;

    for (u32 ni = 0; ni < data->nodes_count; ni++) {
        cgltf_node *node = &data->nodes[ni];
        if (!node->mesh) continue;
        u32 node_prims = 0;
        for (u32 pi = 0; pi < node->mesh->primitives_count; pi++) {
            cgltf_primitive *prim = &node->mesh->primitives[pi];
            /* R415: this predicate MUST be identical to the fill passes below
             * (node->skin && JOINTS_0 && WEIGHTS_0). The old version counted a
             * primitive as skinned when node->skin was set OR any JOINTS
             * attribute existed, while the fill pass only took the skinned
             * branch when both JOINTS_0 and WEIGHTS_0 were present — such a
             * primitive was counted as skinned but written into
             * meshes[mesh_count++] with no room allocated (heap overflow). */
            bool has_skin = false;
            if (node->skin) {
                bool has_joints = false, has_weights = false;
                for (u32 ai = 0; ai < prim->attributes_count; ai++) {
                    cgltf_attribute *attr = &prim->attributes[ai];
                    if (attr->type == cgltf_attribute_type_joints  && attr->index == 0) has_joints = true;
                    if (attr->type == cgltf_attribute_type_weights && attr->index == 0) has_weights = true;
                }
                has_skin = has_joints && has_weights;
            }
            /* R431: the fill pass only emits a mesh record for primitives
             * with a POSITION attribute (`if (!pos_acc) continue`), so count
             * exactly those towards the per-primitive duplicate nodes. */
            for (u32 ai = 0; ai < prim->attributes_count; ai++) {
                if (prim->attributes[ai].type == cgltf_attribute_type_position) {
                    node_prims++;
                    break;
                }
            }
            if (has_skin) {
                if (total_skinned == GLTF_MAX_SCENE_ITEMS) {
                    LOG_ERROR("glTF: too many skinned mesh primitives: %s", path);
                    cgltf_free(data);
                    asset_scene_free(ctx, out_scene);
                    return false;
                }
                total_skinned++;
            } else {
                if (total_meshes == GLTF_MAX_SCENE_ITEMS) {
                    LOG_ERROR("glTF: too many mesh primitives: %s", path);
                    cgltf_free(data);
                    asset_scene_free(ctx, out_scene);
                    return false;
                }
                total_meshes++;
            }
        }
        if (node_prims > 1) total_extra_nodes += node_prims - 1;
    }

    /* R431: the node array holds the cgltf nodes PLUS one duplicate per
     * additional mesh primitive (filled by gltf_primitive_node below). */
    u32 node_cap = (u32)data->nodes_count + total_extra_nodes;
    out_scene->nodes = calloc(node_cap > 0 ? node_cap : 1, sizeof(SceneNode));
    out_scene->node_count = 0;
    /* R384: the node loop below writes nodes[ni] unconditionally — mirror the
     * skin path (below) and bail on OOM instead of faulting. */
    if (!out_scene->nodes) {
        LOG_ERROR("glTF: node allocation failed");
        cgltf_free(data);
        asset_scene_free(ctx, out_scene);
        return false;
    }

    out_scene->meshes = calloc(total_meshes > 0 ? total_meshes : 1, sizeof(Mesh));
    out_scene->skinned_meshes = calloc(total_skinned > 0 ? total_skinned : 1, sizeof(SkinnedMesh));
    out_scene->mesh_count = 0;
    out_scene->skinned_mesh_count = 0;
    if (!out_scene->meshes || !out_scene->skinned_meshes) {
        LOG_ERROR("glTF: mesh allocation failed");
        cgltf_free(data);
        asset_scene_free(ctx, out_scene);
        return false;
    }

    /* Pre-build materials from cgltf data for O(1) lookup by pointer diff */
    if (data->materials_count > 0) {
        out_scene->materials = calloc(data->materials_count, sizeof(Material));
        if (!out_scene->materials) {
            LOG_ERROR("glTF: material allocation failed");
            cgltf_free(data);
            asset_scene_free(ctx, out_scene);
            return false;
        }
        out_scene->material_count = (u32)data->materials_count;
        /* R426: per-load texture dedup cache (see load_gltf_texture_cached). */
        RHITexture *image_tex_cache = NULL;
        u8 *image_tex_tried = NULL;
        if (data->images_count > 0) {
            image_tex_cache = (RHITexture *)calloc(data->images_count, sizeof(RHITexture));
            image_tex_tried = (u8 *)calloc(data->images_count, 1);
        }
        for (u32 mi = 0; mi < data->materials_count; mi++) {
            cgltf_material *cm = &data->materials[mi];
            Material *mat = &out_scene->materials[mi];
            memset(mat, 0, sizeof(Material));
            mat->_material_ptr = (void *)cm;
            { static const f32 white4[4] = {1.0f, 1.0f, 1.0f, 1.0f};
              memcpy(mat->base_color, white4, sizeof(white4)); }
            mat->metallic_factor = cm->pbr_metallic_roughness.metallic_factor;
            mat->roughness_factor = cm->pbr_metallic_roughness.roughness_factor;
            mat->emissive_strength = cm->has_emissive_strength ?
                cm->emissive_strength.emissive_strength : 1.0f;
            /* R582: cgltf zero-defaults emissive_factor (glTF spec default
             * [0,0,0]) when the JSON omits it. */
            memcpy(mat->emissive_factor, cm->emissive_factor,
                   sizeof(mat->emissive_factor));
            /* R581: occlusion strength rides the deferred factor channel;
             * R583: it scales the per-pixel occlusion texture in the
             * gbuffer shaders (cgltf texture_view.scale defaults to 1.0
             * when the view exists but omits "strength"). */
            mat->occlusion_strength = cm->occlusion_texture.texture ?
                cm->occlusion_texture.scale : 1.0f;
            if (cm->alpha_mode == cgltf_alpha_mode_opaque) mat->alpha_mode = ALPHA_OPAQUE;
            else if (cm->alpha_mode == cgltf_alpha_mode_mask) mat->alpha_mode = ALPHA_MASK;
            else mat->alpha_mode = ALPHA_BLEND;
            mat->alpha_cutoff = cm->alpha_cutoff;

            mat->albedo = load_gltf_texture_tracked(ctx, path,
                cm->pbr_metallic_roughness.base_color_texture.texture,
                data, image_tex_cache, image_tex_tried, out_scene);
            mat->metallic_roughness = load_gltf_texture_tracked(ctx, path,
                cm->pbr_metallic_roughness.metallic_roughness_texture.texture,
                data, image_tex_cache, image_tex_tried, out_scene);
            mat->normal_map = load_gltf_texture_tracked(ctx, path,
                cm->normal_texture.texture,
                data, image_tex_cache, image_tex_tried, out_scene);
            mat->emissive = load_gltf_texture_tracked(ctx, path,
                cm->emissive_texture.texture,
                data, image_tex_cache, image_tex_tried, out_scene);
            /* R583: glTF occlusionTexture — the R channel modulates ambient
             * occlusion per-pixel in the deferred G-Buffer (strength already
             * parsed above into occlusion_strength). */
            mat->occlusion = load_gltf_texture_tracked(ctx, path,
                cm->occlusion_texture.texture,
                data, image_tex_cache, image_tex_tried, out_scene);
        }
        free(image_tex_cache);
        free(image_tex_tried);
    }

    /* R705: parse direct MSFT_lod links before emitting nodes so referenced
     * alternatives can be hidden without hiding their mesh resources. */
    GltfLodIds *lod_infos = NULL;
    u32 *node_mesh_base = NULL, *node_static_prims = NULL;
    u8 *node_lod_alt = NULL;
    bool lod_graph = data->nodes_count > 0u;
    if (lod_graph) {
        lod_infos = (GltfLodIds *)calloc(data->nodes_count, sizeof(GltfLodIds));
        node_mesh_base = (u32 *)malloc(data->nodes_count * sizeof(u32));
        node_static_prims = (u32 *)calloc(data->nodes_count, sizeof(u32));
        node_lod_alt = (u8 *)calloc(data->nodes_count, 1);
        if (!lod_infos || !node_mesh_base || !node_static_prims || !node_lod_alt) {
            free(lod_infos); free(node_mesh_base); free(node_static_prims); free(node_lod_alt);
            lod_infos = NULL; node_mesh_base = NULL; node_static_prims = NULL; node_lod_alt = NULL;
            lod_graph = false;
            LOG_WARN("glTF MSFT_lod: metadata allocation failed; using generated LODs");
        } else {
            for (u32 ni = 0; ni < data->nodes_count; ni++) {
                node_mesh_base[ni] = UINT32_MAX;
                if (!gltf_lod_parse_ids(&data->nodes[ni], ni, &lod_infos[ni])) lod_graph = false;
            }
            if (!gltf_lod_graph_valid(data, lod_infos)) lod_graph = false;
            if (lod_graph) {
                for (u32 ni = 0; ni < data->nodes_count; ni++)
                    for (u32 j = 0; j < lod_infos[ni].count; j++)
                        node_lod_alt[lod_infos[ni].ids[j]] = 1u;
            } else {
                memset(node_lod_alt, 0, data->nodes_count);
                LOG_WARN("glTF MSFT_lod: invalid ids or nested/cyclic links; using generated LODs");
            }
        }
    }

    /* R431: next free slot in the appended duplicate-node range (after the
     * cgltf nodes); see gltf_primitive_node. */
    u32 extra_next = (u32)data->nodes_count;

    for (u32 ni = 0; ni < data->nodes_count; ni++) {
        cgltf_node *node = &data->nodes[ni];
        SceneNode *sn = &out_scene->nodes[ni];
        sn->parent_index = UINT32_MAX;
        sn->mesh_index = UINT32_MAX;
        sn->skin_mesh_index = UINT32_MAX;
        sn->material_idx = 0;
        sn->has_mesh = false;
        sn->skinned = false;

        if (node->parent) {
            /* O(1): cgltf nodes are a contiguous array, pointer diff = index */
            sn->parent_index = (u32)(node->parent - data->nodes);
        }

        cgltf_float node_matrix[16];
        cgltf_node_transform_local(node, node_matrix);
        memcpy(sn->local_transform.e, node_matrix, sizeof(f32) * 16);

        if (!node->mesh) continue;

        sn->has_mesh = node_lod_alt && node_lod_alt[ni] ? false : true;

        for (u32 pi = 0; pi < node->mesh->primitives_count; pi++) {
            cgltf_primitive *prim = &node->mesh->primitives[pi];

            cgltf_accessor *pos_acc = NULL;
            cgltf_accessor *nrm_acc = NULL;
            cgltf_accessor *uv_acc  = NULL;
            cgltf_accessor *jnt_acc = NULL;
            cgltf_accessor *wgt_acc = NULL;
            cgltf_accessor *idx_acc = prim->indices;

            for (u32 ai = 0; ai < prim->attributes_count; ai++) {
                cgltf_attribute *attr = &prim->attributes[ai];
                if (attr->type == cgltf_attribute_type_position) pos_acc = attr->data;
                if (attr->type == cgltf_attribute_type_normal)   nrm_acc = attr->data;
                /* R252: pick set 0 explicitly. glTF allows multiple TEXCOORD_n /
                 * JOINTS_n / WEIGHTS_n; the previous unconditional assignment kept
                 * whichever set appeared LAST in the attribute list. When TEXCOORD_1
                 * (lightmap/detail UV) followed TEXCOORD_0, the mesh got bound to the
                 * secondary UV set while materials default to texCoord 0 → visibly
                 * wrong/stretched texturing. The engine consumes a single UV set and
                 * a single 4-influence skin set, so bind index 0 for all three. */
                if (attr->type == cgltf_attribute_type_texcoord && attr->index == 0) uv_acc  = attr->data;
                if (attr->type == cgltf_attribute_type_joints   && attr->index == 0) jnt_acc = attr->data;
                if (attr->type == cgltf_attribute_type_weights  && attr->index == 0) wgt_acc = attr->data;
            }

            if (!pos_acc) continue;

            u32 mat_idx = 0;
            if (prim->material) {
                /* O(1): cgltf materials are a contiguous array, pointer diff = index */
                mat_idx = (u32)(prim->material - data->materials);
            }

            u32 vert_count = (u32)pos_acc->count;
            u32 idx_count = 0;
            RHIBuffer ibuf = {0};

            if (idx_acc) {
                idx_count = (u32)idx_acc->count;
                /* R115-2/R115-3: Validate calloc and cgltf_buffer_data to prevent
                 * NULL dereference on malformed glTF files with missing buffers. */
                u32 *indices = calloc(idx_count, sizeof(u32));
                const u8 *idx_data = cgltf_buffer_data(idx_acc);
                /* R426: a sparse index accessor may have no base bufferView at
                 * all (indices live only in the sparse views), so a NULL base
                 * pointer is not fatal for sparse accessors. */
                if (indices && (idx_data || idx_acc->is_sparse)) {
                    /* R426: the raw typed reads below only see the BASE data —
                     * sparse overrides in their separate views would be silently
                     * dropped, changing topology. Route sparse accessors through
                     * cgltf_accessor_read_index (sparse-aware); keep the raw
                     * fast paths for non-sparse. */
                    if (idx_acc->is_sparse) {
                        for (u32 ii = 0; ii < idx_count; ii++)
                            indices[ii] = (u32)cgltf_accessor_read_index(idx_acc, ii);
                    } else if (idx_acc->component_type == cgltf_component_type_r_16u) {
                        const u16 *src = (const u16 *)idx_data;
                        for (u32 ii = 0; ii < idx_count; ii++) indices[ii] = (u32)src[ii];
                    } else if (idx_acc->component_type == cgltf_component_type_r_32u) {
                        memcpy(indices, idx_data, idx_count * sizeof(u32));
                    } else {
                        const u8 *src = idx_data;
                        for (u32 ii = 0; ii < idx_count; ii++) indices[ii] = (u32)src[ii];
                    }
                    RHIBufferDesc ibdesc = { .usage = RHI_BUFFER_USAGE_INDEX, .size = idx_count * sizeof(u32), .initial_data = indices };
                    ibuf = rhi_buffer_create(ctx->device, &ibdesc);
                }
                free(indices);
            }

            /* R415: identical to the counting-pass predicate (node->skin &&
             * JOINTS_0 && WEIGHTS_0) so the allocated totals always match. */
            if (node->skin && jnt_acc && wgt_acc) {
                /* R415: defensive clamp — never write past the allocated
                 * skinned_meshes array even if the predicates ever diverge. */
                if (out_scene->skinned_mesh_count >= total_skinned) {
                    if (rhi_handle_valid(ibuf)) rhi_buffer_destroy(ctx->device, ibuf);
                    continue;
                }
                SkinnedVertex *sverts = calloc(vert_count, sizeof(SkinnedVertex));
                /* R115-2/R115-3: Skip primitive if allocation or buffer data fails.
                 * R422: destroy the index buffer already created above before
                 * bailing, mirroring the R415 clamp branches. */
                if (!sverts) {
                    if (rhi_handle_valid(ibuf)) rhi_buffer_destroy(ctx->device, ibuf);
                    continue;
                }
                const u8 *pd = cgltf_buffer_data(pos_acc);
                if (!pd) {
                    free(sverts);
                    if (rhi_handle_valid(ibuf)) rhi_buffer_destroy(ctx->device, ibuf);
                    continue;
                }
                /* R426: flag the node skinned only AFTER the bail paths above —
                 * a skipped primitive otherwise left sn->skinned set with
                 * skin_mesh_index == UINT32_MAX. */
                sn->skinned = true;
                /* R415: validated component type inside (raw f32 memcpy only
                 * for actual float VEC3 data; converted otherwise). */
                gltf_read_vec3_attr(pos_acc, vert_count, (u8 *)&sverts[0].pos, sizeof(SkinnedVertex));
                if (nrm_acc) {
                    gltf_read_vec3_attr(nrm_acc, vert_count, (u8 *)&sverts[0].normal, sizeof(SkinnedVertex));
                }
                if (uv_acc && cgltf_accessor_is_type(uv_acc, cgltf_type_vec2)) {
                    const u8 *ud = cgltf_buffer_data(uv_acc);
                    usize us = cgltf_accessor_stride(uv_acc);
                    for (u32 vi = 0; ud && vi < vert_count; vi++) {
                        /* R279 (CORRECTNESS): TEXCOORD_0 may be normalized
                         * UNSIGNED_BYTE/UNSIGNED_SHORT (glTF permits it for UV
                         * compression), not just FLOAT. A raw memcpy-as-float
                         * reinterprets those bytes and corrupts texture coords.
                         * cgltf_accessor_read_float honours component_type +
                         * normalized + stride; FLOAT UVs are unchanged. */
                        if (!cgltf_accessor_read_float(uv_acc, vi, sverts[vi].uv, 2) &&
                            uv_acc->component_type == cgltf_component_type_r_32f)
                            /* R415: fallback memcpy only when the accessor is
                             * actually float — never reinterpret other types. */
                            memcpy(sverts[vi].uv, ud + vi * us, sizeof(f32) * 2);
                    }
                }

                usize jnt_stride = cgltf_accessor_stride(jnt_acc);
                const u8 *jd = cgltf_buffer_data(jnt_acc);
                usize wgt_stride = cgltf_accessor_stride(wgt_acc);
                const u8 *wd = cgltf_buffer_data(wgt_acc);
                /* R426: a sparse JOINTS_0/WEIGHTS_0 may have no base bufferView
                 * (data only in the sparse views), so accept a NULL base pointer
                 * for sparse accessors instead of skipping the vertex loop. */
                for (u32 vi = 0; (jd || jnt_acc->is_sparse) &&
                                 (wd || wgt_acc->is_sparse) && vi < vert_count; vi++) {
                    /* R426: the raw typed reads below only see the BASE data —
                     * sparse overrides would be silently dropped. Route sparse
                     * JOINTS_0 through cgltf (sparse-aware); joint indices are
                     * small ints, exactly representable as f32. Keep the raw
                     * fast paths for non-sparse. */
                    if (jnt_acc->is_sparse) {
                        f32 jf[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                        cgltf_accessor_read_float(jnt_acc, vi, jf, 4);
                        for (u32 k = 0; k < 4; k++) sverts[vi].joints[k] = (u32)jf[k];
                    } else if (jnt_acc->component_type == cgltf_component_type_r_8u) {
                        const u8 *j = jd + vi * jnt_stride;
                        for (u32 k = 0; k < 4; k++) sverts[vi].joints[k] = (u32)j[k];
                    } else if (jnt_acc->component_type == cgltf_component_type_r_16u) {
                        const u16 *j = (const u16 *)(jd + vi * jnt_stride);
                        for (u32 k = 0; k < 4; k++) sverts[vi].joints[k] = (u32)j[k];
                    } else if (jnt_acc->component_type == cgltf_component_type_r_32u) {
                        /* R249: glTF 2.0 permits UNSIGNED_INT JOINTS_0 (e.g. skins
                         * with >255 joints). Without this branch joints stayed 0,
                         * collapsing all skinned verts onto joint 0. */
                        const u32 *j = (const u32 *)(jd + vi * jnt_stride);
                        for (u32 k = 0; k < 4; k++) sverts[vi].joints[k] = j[k];
                    }
                    /* R253: the skinning shaders index texelFetch(u_joints, j*4+..).
                     * CPU pose arrays and each GPU current/previous region share
                     * SKELETON_MAX_JOINTS matrices; skeleton_set_joints clamps
                     * joint_count to that capacity and uploads only the used matrices.
                     * R249 enabled u32 JOINTS_0, so an index >= the limit
                     * now reads out of bounds (UB) on both GL and VK. Clamp to the
                     * last valid joint so the fetch stays in-bounds (oversized skins
                     * are warned about below; deformation is degraded but not UB). */
                    for (u32 k = 0; k < 4; k++) {
                        if (sverts[vi].joints[k] >= (u32)SKELETON_MAX_JOINTS)
                            sverts[vi].joints[k] = (u32)SKELETON_MAX_JOINTS - 1u;
                    }
                    /* R278 (CORRECTNESS): WEIGHTS_0 is commonly exported as
                     * normalized UNSIGNED_BYTE/UNSIGNED_SHORT (e.g. Blender), not
                     * FLOAT. The previous raw 16-byte memcpy reinterpreted those
                     * 4/8 bytes as IEEE754 floats, producing garbage weights
                     * (0xFF00_0000 -> ~1.4e-45) and breaking skinning. Use cgltf's
                     * accessor reader, which honours component_type + normalized +
                     * stride + sparse (mirrors the integer JOINTS branch above).
                     * FLOAT weights are unchanged. */
                    if (!cgltf_accessor_read_float(wgt_acc, vi, sverts[vi].weights, 4) &&
                        wgt_acc->component_type == cgltf_component_type_r_32f &&
                        !wgt_acc->is_sparse) {
                        /* R422: fallback memcpy only when the accessor is
                         * actually float (same guard the R415 UV fallback
                         * has) — never reinterpret other component types.
                         * R426: never raw-copy a sparse accessor either —
                         * its overrides live outside the base data. */
                        memcpy(sverts[vi].weights, wd + vi * wgt_stride, sizeof(f32) * 4);
                    }
                    f32 wsum = sverts[vi].weights[0] + sverts[vi].weights[1] + sverts[vi].weights[2] + sverts[vi].weights[3];
                    if (wsum > 0.0f) {
                        f32 inv = 1.0f / wsum;
                        sverts[vi].weights[0] *= inv;
                        sverts[vi].weights[1] *= inv;
                        sverts[vi].weights[2] *= inv;
                        sverts[vi].weights[3] *= inv;
                    }
                }

                RHIBufferDesc vbdesc = { .usage = RHI_BUFFER_USAGE_VERTEX, .size = vert_count * sizeof(SkinnedVertex), .initial_data = sverts };
                RHIBuffer vbuf = rhi_buffer_create(ctx->device, &vbdesc);
                free(sverts);

                SkinnedMesh *sm = &out_scene->skinned_meshes[out_scene->skinned_mesh_count++];
                sm->vertex_buf = vbuf;
                sm->index_buf = ibuf;
                sm->index_count = idx_count;
                /* R613: recorded for the BSCN skinned-geometry save path
                 * (the serializer sizes its staging from it). */
                sm->vertex_count = vert_count;
                sm->material_idx = mat_idx;
                sm->skinned = true;
                /* R431: one node per primitive — duplicates for primitives
                 * past the first (see gltf_primitive_node). */
                SceneNode *psn = gltf_primitive_node(out_scene, sn, &extra_next, node_cap);
                if (psn) {
                    psn->skin_mesh_index = out_scene->skinned_mesh_count - 1;
                    psn->material_idx = mat_idx;
                    psn->skinned = true;
                }
            } else {
                /* R415: defensive clamp — never write past the allocated
                 * meshes array even if the predicates ever diverge. */
                if (out_scene->mesh_count >= total_meshes) {
                    if (rhi_handle_valid(ibuf)) rhi_buffer_destroy(ctx->device, ibuf);
                    continue;
                }
                Vertex *verts = calloc(vert_count, sizeof(Vertex));
                /* R115-2/R115-3: Skip primitive if allocation or buffer data fails.
                 * R422: destroy the index buffer already created above before
                 * bailing, mirroring the R415 clamp branches. */
                if (!verts) {
                    if (rhi_handle_valid(ibuf)) rhi_buffer_destroy(ctx->device, ibuf);
                    continue;
                }
                const u8 *pd = cgltf_buffer_data(pos_acc);
                if (!pd) {
                    free(verts);
                    if (rhi_handle_valid(ibuf)) rhi_buffer_destroy(ctx->device, ibuf);
                    continue;
                }
                /* R415: validated component type inside (raw f32 memcpy only
                 * for actual float VEC3 data; converted otherwise). */
                gltf_read_vec3_attr(pos_acc, vert_count, (u8 *)&verts[0].pos, sizeof(Vertex));
                if (nrm_acc) {
                    gltf_read_vec3_attr(nrm_acc, vert_count, (u8 *)&verts[0].normal, sizeof(Vertex));
                }
                if (uv_acc && cgltf_accessor_is_type(uv_acc, cgltf_type_vec2)) {
                    const u8 *ud = cgltf_buffer_data(uv_acc);
                    usize us = cgltf_accessor_stride(uv_acc);
                    for (u32 vi = 0; ud && vi < vert_count; vi++) {
                        /* R279 (CORRECTNESS): TEXCOORD_0 may be normalized
                         * UNSIGNED_BYTE/UNSIGNED_SHORT (glTF permits it for UV
                         * compression), not just FLOAT. A raw memcpy-as-float
                         * reinterprets those bytes and corrupts texture coords.
                         * cgltf_accessor_read_float honours component_type +
                         * normalized + stride; FLOAT UVs are unchanged. */
                        if (!cgltf_accessor_read_float(uv_acc, vi, verts[vi].uv, 2) &&
                            uv_acc->component_type == cgltf_component_type_r_32f)
                            /* R415: fallback memcpy only when the accessor is
                             * actually float — never reinterpret other types. */
                            memcpy(verts[vi].uv, ud + vi * us, sizeof(f32) * 2);
                    }
                }

                RHIBufferDesc vbdesc = { .usage = RHI_BUFFER_USAGE_VERTEX, .size = vert_count * sizeof(Vertex), .initial_data = verts };
                RHIBuffer vbuf = rhi_buffer_create(ctx->device, &vbdesc);

                Mesh *m = &out_scene->meshes[out_scene->mesh_count++];
                m->vertex_buf = vbuf;
                m->index_buf = ibuf;
                m->index_count = idx_count;
                m->vertex_count = vert_count;
                m->material_idx = mat_idx;
                if (node_mesh_base) {
                    if (node_mesh_base[ni] == UINT32_MAX)
                        node_mesh_base[ni] = out_scene->mesh_count - 1u;
                    node_static_prims[ni]++;
                }
                m->aabb_min = vec3(1e30f, 1e30f, 1e30f);
                m->aabb_max = vec3(-1e30f, -1e30f, -1e30f);
                {
                f32 *mn = m->aabb_min.e, *mx = m->aabb_max.e;
                for (u32 vi = 0; vi < vert_count; vi++) {
                    const f32 *p = verts[vi].pos;
                    if (p[0] < mn[0]) mn[0] = p[0];
                    if (p[0] > mx[0]) mx[0] = p[0];
                    if (p[1] < mn[1]) mn[1] = p[1];
                    if (p[1] > mx[1]) mx[1] = p[1];
                    if (p[2] < mn[2]) mn[2] = p[2];
                    if (p[2] > mx[2]) mx[2] = p[2];
                }
                }
                free(verts);
                /* R431: one node per primitive — duplicates for primitives
                 * past the first (see gltf_primitive_node). */
                SceneNode *psn = gltf_primitive_node(out_scene, sn, &extra_next, node_cap);
                if (psn) {
                    psn->mesh_index = out_scene->mesh_count - 1;
                    psn->material_idx = mat_idx;
                }
            }
        }
    }

    if (lod_graph && lod_infos && node_mesh_base && node_static_prims) {
        for (u32 ni = 0; ni < data->nodes_count; ni++) {
            u32 levels = lod_infos[ni].count;
            if (levels == 0u) continue;
            u32 prims = node_static_prims[ni], first = node_mesh_base[ni];
            bool ok = prims > 0u && first != UINT32_MAX && first + prims <= out_scene->mesh_count;
            for (u32 j = 0; ok && j < levels; j++) {
                u32 alt_node = lod_infos[ni].ids[j], alt_first = node_mesh_base[alt_node];
                if (node_static_prims[alt_node] != prims || alt_first == UINT32_MAX ||
                    alt_first + prims > out_scene->mesh_count) {
                    ok = false;
                    break;
                }
                for (u32 pi = 0; pi < prims; pi++) {
                    const Mesh *base = &out_scene->meshes[first + pi];
                    const Mesh *alt = &out_scene->meshes[alt_first + pi];
                    if (alt->vertex_count == 0u || alt->index_count == 0u || alt->index_count % 3u != 0u) {
                        ok = false;
                        break;
                    }
                    /* Culling/LOD spheres come from LOD0's AABB, so an
                     * alternative may exceed it by at most 10% of its diagonal. */
                    f32 eps = 0.1f * vec3_len(vec3_sub(base->aabb_max, base->aabb_min)) + 1e-5f;
                    for (u32 c = 0; c < 3u; c++) {
                        if (alt->aabb_min.e[c] < base->aabb_min.e[c] - eps ||
                            alt->aabb_max.e[c] > base->aabb_max.e[c] + eps) {
                            ok = false;
                            break;
                        }
                    }
                    if (!ok) break;
                }
            }
            if (!ok) {
                LOG_WARN("glTF MSFT_lod: node %u has incompatible authored levels; using generated LODs", ni);
                continue;
            }
            for (u32 pi = 0; pi < prims; pi++) {
                Mesh *base = &out_scene->meshes[first + pi];
                base->authored_lod_count = (u8)levels;
                for (u32 j = 0; j < levels; j++)
                    base->authored_lod[j] = node_mesh_base[lod_infos[ni].ids[j]] + pi;
                LOG_INFO("glTF MSFT_lod: mesh %u uses %u authored level(s)", first + pi, levels);
            }
        }
    }
    free(lod_infos); free(node_mesh_base); free(node_static_prims); free(node_lod_alt);

    /* R431: include the appended duplicate nodes (extra_next advanced once
     * per duplicate created). */
    out_scene->node_count = extra_next;

    /* R415: node_index → joint_index map. Previously built and freed inside
     * the skin block, then the animation loop linearly rescanned skin->joints
     * per channel (O(channels × joints)). Kept alive through animation
     * parsing now and freed just before cgltf_free. */
    u32 *node_to_joint = NULL;
    cgltf_node *skin_anc[GLTF_SKIN_MAX_ANCESTORS];
    u32 skin_anc_count = 0u;

    if (data->skins_count > 0) {
        cgltf_skin *skin = &data->skins[0];
        /* R253: CPU pose arrays and each GPU current/previous region share
         * SKELETON_MAX_JOINTS matrices, and skeleton_set_joints clamps to that
         * capacity. A larger rig can't be skinned correctly (vertex joint indices
         * are clamped above to avoid an out-of-bounds texelFetch); warn so the
         * truncation is visible. */
        if (skin->joints_count > (cgltf_size)SKELETON_MAX_JOINTS) {
            LOG_WARN("glTF skin has %u joints but engine supports %u; extra joints are "
                     "dropped and affected vertices clamped (skinning will be incorrect)",
                     (u32)skin->joints_count, SKELETON_MAX_JOINTS);
        }
        /* Distinct non-joint parents of root joints with a non-identity
         * world transform (only meaningful when a clip drives the rig). */
        if (data->animations_count > 0) {
            for (u32 jj = 0; jj < skin->joints_count; jj++) {
                cgltf_node *par = skin->joints[jj]->parent;
                if (!par) continue;
                bool par_is_joint = false;
                for (u32 kk = 0; kk < skin->joints_count && !par_is_joint; kk++)
                    par_is_joint = skin->joints[kk] == par;
                if (par_is_joint) continue;
                bool seen = false;
                for (u32 a = 0; a < skin_anc_count && !seen; a++) seen = skin_anc[a] == par;
                if (seen) continue;
                f32 wm[16];
                cgltf_node_transform_world(par, wm);
                if (gltf_mat_is_identity(wm)) continue;
                if (skin_anc_count == GLTF_SKIN_MAX_ANCESTORS ||
                    skin->joints_count + skin_anc_count + 1u > (cgltf_size)SKELETON_MAX_JOINTS) {
                    LOG_WARN("glTF skin: ancestor transform above root joint %u dropped "
                             "(joint limit)", jj);
                    continue;
                }
                skin_anc[skin_anc_count++] = par;
            }
        }
        cgltf_size total_joints = skin->joints_count + skin_anc_count;
        out_scene->joint_count = (u32)total_joints;
        /* Single alloc: joint_parents (u32[]) + inverse_bind (Mat4[]) */
        usize jp_bytes = total_joints * sizeof(u32);
        usize ib_off   = (jp_bytes + 15u) & ~(usize)15u;
        u8 *skin_buf    = (u8 *)calloc(1, ib_off + total_joints * sizeof(Mat4));
        if (!skin_buf) {
            LOG_ERROR("glTF: skin allocation failed");
            cgltf_free(data);
            /* R353: meshes/materials may already be on out_scene. */
            asset_scene_free(ctx, out_scene);
            return false;
        }
        out_scene->joint_parents = (u32 *)skin_buf;
        out_scene->inverse_bind  = (Mat4 *)(skin_buf + ib_off);

        /* Build node_index → joint_index mapping for O(1) parent lookup */
        node_to_joint = (u32 *)malloc(data->nodes_count * sizeof(u32));
        if (!node_to_joint) {
            LOG_ERROR("glTF: node_to_joint allocation failed");
            cgltf_free(data);
            /* R353: joint_parents already owned by out_scene — free via scene. */
            asset_scene_free(ctx, out_scene);
            return false;
        }
        for (u32 ni2 = 0; ni2 < data->nodes_count; ni2++) node_to_joint[ni2] = UINT32_MAX;
        for (u32 jj = 0; jj < skin->joints_count; jj++) {
            node_to_joint[(u32)(skin->joints[jj] - data->nodes)] = jj;
        }

        for (u32 ji = 0; ji < skin->joints_count; ji++) {
            cgltf_node *joint = skin->joints[ji];
            if (joint->parent) {
                u32 parent_node_idx = (u32)(joint->parent - data->nodes);
                out_scene->joint_parents[ji] = node_to_joint[parent_node_idx];
                for (u32 a = 0; a < skin_anc_count; a++)
                    if (skin_anc[a] == joint->parent)
                        out_scene->joint_parents[ji] = (u32)skin->joints_count + a;
            } else {
                out_scene->joint_parents[ji] = UINT32_MAX;
            }
        }
        for (u32 a = 0; a < skin_anc_count; a++) {
            out_scene->joint_parents[skin->joints_count + a] = UINT32_MAX;
            out_scene->inverse_bind[skin->joints_count + a] = mat4_identity();
        }
        /* R415: node_to_joint NOT freed here — reused by the animation loop. */

        if (skin->inverse_bind_matrices) {
            cgltf_accessor *ibm = skin->inverse_bind_matrices;
            /* R415: the raw f32 cast below requires float MAT4 data, but
             * cgltf_validate does not check component_type — a file declaring
             * MAT4/UNSIGNED_BYTE passed validation and was then read as f32
             * (4× over-read of the accessor's real bytes). Convert through
             * cgltf for anything that is not actually float MAT4. */
            if (ibm->component_type == cgltf_component_type_r_32f &&
                cgltf_accessor_is_type(ibm, cgltf_type_mat4) &&
                !ibm->is_sparse /* R426: raw memcpy skips sparse overrides */ &&
                /* The raw memcpy below assumes compact 64-byte elements, but
                 * cgltf adopts bufferView.byteStride verbatim into acc->stride
                 * with no lower bound: byteStride 4 passes cgltf_validate
                 * (stride*(count-1)+64 still fits the view) and the compact
                 * read then walks 64 bytes per joint out of a far smaller span
                 * (ASan: heap-buffer-overflow READ of size 64). Anything
                 * non-compact goes through cgltf's stride-aware conversion. */
                cgltf_accessor_stride(ibm) == sizeof(f32) * 16) {
                const f32 *ibm_data = (const f32 *)cgltf_buffer_data(ibm);
                usize ibm_count = (usize)ibm->count;
                /* R115-3: Check ibm_data for NULL (cgltf_buffer_data may return NULL). */
                for (u32 ji = 0; ibm_data && ji < ibm_count && ji < skin->joints_count; ji++) {
                    memcpy(out_scene->inverse_bind[ji].e, ibm_data + ji * 16, sizeof(f32) * 16);
                }
            } else {
                for (u32 ji = 0; ji < ibm->count && ji < skin->joints_count; ji++) {
                    cgltf_accessor_read_float(ibm, ji, &out_scene->inverse_bind[ji].e[0][0], 16);
                }
            }
        } else {
            for (u32 ji = 0; ji < skin->joints_count; ji++) {
                out_scene->inverse_bind[ji] = mat4_identity();
            }
        }
    }

    if (data->animations_count > 0) {
        cgltf_animation *anim = &data->animations[0];
        out_scene->anim_clip_count = 1;
        out_scene->anim_clips = calloc(1, sizeof(AnimClip));
        /* R422: OOM bail — anim_clip_init below dereferences the allocation.
         * Mirror the surrounding failure paths: free node_to_joint (kept
         * alive from the skin block) and unwind the partial scene. */
        if (!out_scene->anim_clips) {
            LOG_ERROR("glTF: anim clip allocation failed");
            out_scene->anim_clip_count = 0;
            free(node_to_joint);
            cgltf_free(data);
            asset_scene_free(ctx, out_scene);
            return false;
        }
        AnimClip *clip = &out_scene->anim_clips[0];

        f32 max_time = 0;
        for (u32 ci = 0; ci < anim->channels_count; ci++) {
            cgltf_animation_channel *ch = &anim->channels[ci];
            if (!ch->sampler || !ch->sampler->input) continue;
            /* R415: times are read as raw f32 below. The spec mandates float
             * scalar sampler input, but cgltf_validate does not enforce it —
             * skip non-float inputs instead of reinterpreting them. */
            if (ch->sampler->input->component_type != cgltf_component_type_r_32f ||
                ch->sampler->input->type != cgltf_type_scalar) continue;
            usize time_count = (usize)ch->sampler->input->count;
            /* R426: sparse input times — the raw f32 read below only sees the
             * base data, so read the last key through cgltf (sparse-aware).
             * A non-compact stride takes the same path: times_data[count-1]
             * assumes 4-byte elements, so with byteStride > 4 it reads the
             * wrong key and with an undersized byteStride it over-reads. */
            if (ch->sampler->input->is_sparse ||
                cgltf_accessor_stride(ch->sampler->input) != sizeof(f32)) {
                f32 last = 0.0f;
                if (time_count > 0 &&
                    cgltf_accessor_read_float(ch->sampler->input, time_count - 1, &last, 1) &&
                    last > max_time) max_time = last;
                continue;
            }
            f32 *times_data = (f32 *)cgltf_buffer_data(ch->sampler->input);
            if (time_count > 0 && times_data) {
                f32 last = times_data[time_count - 1];
                if (last > max_time) max_time = last;
            }
        }
        anim_clip_init(clip, max_time > 0 ? max_time : 1.0f, true);

        for (u32 ci = 0; ci < anim->channels_count; ci++) {
            cgltf_animation_channel *ch = &anim->channels[ci];
            if (!ch->target_node || !ch->sampler) continue;

            /* R415: O(1) lookup via the node→joint map (kept alive from the
             * skin block) instead of a linear scan over skin->joints for every
             * channel — was O(channels × joints). */
            u32 joint_idx = UINT32_MAX;
            if (node_to_joint) {
                joint_idx = node_to_joint[(u32)(ch->target_node - data->nodes)];
            }
            if (joint_idx == UINT32_MAX) continue;

            AnimPathType anim_path;
            if (ch->target_path == cgltf_animation_path_type_translation) anim_path = ANIM_PATH_TRANSLATION;
            else if (ch->target_path == cgltf_animation_path_type_rotation) anim_path = ANIM_PATH_ROTATION;
            else if (ch->target_path == cgltf_animation_path_type_scale) anim_path = ANIM_PATH_SCALE;
            else continue;

            cgltf_animation_sampler *samp = ch->sampler;
            /* R415: times are read as raw f32 below — require the spec-mandated
             * float scalar input (cgltf_validate does not check this). */
            if (!samp->input || !samp->output ||
                samp->input->component_type != cgltf_component_type_r_32f ||
                samp->input->type != cgltf_type_scalar) continue;
            f32 *times = (f32 *)cgltf_buffer_data(samp->input);
            f32 *values = (f32 *)cgltf_buffer_data(samp->output);
            usize kf_count = (usize)samp->input->count;
            /* R426: a sparse accessor may have no base bufferView (all data in
             * the sparse views), so a NULL base pointer is only fatal for
             * non-sparse accessors. */
            if ((!times && !samp->input->is_sparse) ||
                (!values && !samp->output->is_sparse) || kf_count == 0) continue;

            u32 n = (u32)kf_count;
            if (n > SKELETON_MAX_KEYFRAMES) n = SKELETON_MAX_KEYFRAMES;

            /* R426: sparse input times are read key-by-key through cgltf
             * (sparse-aware) into a local array; non-sparse keeps the raw f32
             * base pointer above. A non-compact stride takes the same path —
             * the raw times[k] index assumes 4-byte elements. */
            f32 sparse_times[SKELETON_MAX_KEYFRAMES];
            if (samp->input->is_sparse ||
                cgltf_accessor_stride(samp->input) != sizeof(f32)) {
                for (u32 k = 0; k < n; k++) {
                    if (!cgltf_accessor_read_float(samp->input, k, &sparse_times[k], 1))
                        sparse_times[k] = 0.0f;
                }
                times = sparse_times;
            }

            f32 packed_values[SKELETON_MAX_KEYFRAMES][4];
            usize comp = cgltf_num_components(samp->output->type);
            memset(packed_values, 0, sizeof(packed_values));
            /* R415: sampler output may legally be normalized BYTE/SHORT
             * (quantized animation) — reading it as raw f32 reinterpreted and
             * over-read the data. Convert per-key through cgltf unless the
             * accessor is actually float.
             * R426: also convert when the accessor is sparse — the raw
             * values[k*comp+c] reads skip the override views. */
            /* The fast path additionally requires compact float elements:
             * cgltf adopts bufferView.byteStride verbatim into acc->stride
             * with no lower bound, so byteStride 4 on a VEC3/float accessor
             * passes cgltf_validate (stride*(count-1)+element fits the view)
             * and values[k*comp+c] then over-reads the span (ASan:
             * heap-buffer-overflow READ of size 4). */
            bool output_float = samp->output->component_type == cgltf_component_type_r_32f &&
                                !samp->output->is_sparse &&
                                cgltf_accessor_stride(samp->output) == comp * sizeof(f32);
            for (u32 k = 0; k < n; k++) {
                if (output_float) {
                    for (usize c = 0; c < comp && c < 4; c++) {
                        packed_values[k][c] = values[k * comp + c];
                    }
                } else {
                    cgltf_accessor_read_float(samp->output, k, packed_values[k],
                                              comp < 4 ? comp : 4);
                }
                if (anim_path == ANIM_PATH_ROTATION && comp == 4) {
                    f32 len = 0;
                    for (usize c = 0; c < 4; c++) len += packed_values[k][c] * packed_values[k][c];
                    if (len > 0) { f32 inv = 1.0f / sqrtf(len); for (usize c = 0; c < 4; c++) packed_values[k][c] *= inv; }
                }
            }

            anim_clip_add_channel(clip, joint_idx, anim_path, n, times, &packed_values[0][0]);
            /* R251 (CORRECTNESS): honor the sampler interpolation mode. cgltf exposes
             * samp->interpolation; the loader previously ignored it, so STEP samplers
             * (stepped/hard-cut animations, a common export default for mechanical
             * motion) were interpolated linearly — producing in-between poses that
             * never exist in the source. clip_sample holds the keyframe for STEP.
             * (CUBICSPLINE would need 3x-tangent output parsing; treated as LINEAR
             * here, matching the prior behavior.) */
            if (samp->interpolation == cgltf_interpolation_type_step &&
                clip->channel_count > 0) {
                clip->channels[clip->channel_count - 1].interp = ANIM_INTERP_STEP;
            }
        }
    }

    /* Constant channels for the synthetic ancestor joints (identity parts
     * are left out: an unanimated joint already evaluates to identity). */
    if (out_scene->anim_clip_count > 0 && data->skins_count > 0) {
        AnimClip *clip = &out_scene->anim_clips[0];
        u32 first = (u32)data->skins[0].joints_count;
        for (u32 a = 0; a < skin_anc_count; a++) {
            f32 wm[16], t[3], q[4], sc[3];
            cgltf_node_transform_world(skin_anc[a], wm);
            gltf_decompose(wm, t, q, sc);
            const f32 zero = 0.0f;
            f32 tv[4] = { t[0], t[1], t[2], 0.0f };
            f32 sv[4] = { sc[0], sc[1], sc[2], 0.0f };
            bool need_t = fabsf(t[0]) + fabsf(t[1]) + fabsf(t[2]) > 0.0f;
            bool need_r = fabsf(q[0]) + fabsf(q[1]) + fabsf(q[2]) > 0.0f;
            bool need_s = fabsf(sc[0] - 1.0f) + fabsf(sc[1] - 1.0f) + fabsf(sc[2] - 1.0f) > 0.0f;
            u32 need = (need_t ? 1u : 0u) + (need_r ? 1u : 0u) + (need_s ? 1u : 0u);
            if (clip->channel_count + need > SKELETON_MAX_CHANNELS) {
                LOG_WARN("glTF skin: no channel room for ancestor transform %u; "
                         "rig keeps the joint-only hierarchy", a);
                continue;
            }
            if (need_t) anim_clip_add_channel(clip, first + a, ANIM_PATH_TRANSLATION, 1u, &zero, tv);
            if (need_r) anim_clip_add_channel(clip, first + a, ANIM_PATH_ROTATION, 1u, &zero, q);
            if (need_s) anim_clip_add_channel(clip, first + a, ANIM_PATH_SCALE, 1u, &zero, sv);
        }
        if (skin_anc_count > 0)
            LOG_INFO("glTF skin: %u non-joint ancestor transform(s) kept as root joint(s)",
                     skin_anc_count);
    }

    free(node_to_joint); /* R415: kept alive through animation parsing */
    cgltf_free(data);
    LOG_INFO("Loaded glTF: %s (%u meshes, %u skinned, %u nodes, %u joints, %u anims)", path,
        out_scene->mesh_count, out_scene->skinned_mesh_count,
        out_scene->node_count, out_scene->joint_count, out_scene->anim_clip_count);
    return true;
}

void asset_scene_free(AssetCtx *ctx, Scene *scene) {
    for (u32 i = 0; i < scene->mesh_count; i++) {
        Mesh *m = &scene->meshes[i];
        if (rhi_handle_valid(m->vertex_buf)) rhi_buffer_destroy(ctx->device, m->vertex_buf);
        if (rhi_handle_valid(m->index_buf))  rhi_buffer_destroy(ctx->device, m->index_buf);
    }
    free(scene->meshes);
    for (u32 i = 0; i < scene->skinned_mesh_count; i++) {
        SkinnedMesh *sm = &scene->skinned_meshes[i];
        if (rhi_handle_valid(sm->vertex_buf)) rhi_buffer_destroy(ctx->device, sm->vertex_buf);
        if (rhi_handle_valid(sm->index_buf))  rhi_buffer_destroy(ctx->device, sm->index_buf);
    }
    free(scene->skinned_meshes);
    for (u32 i = 0; i < scene->material_count; i++) {
        Material *mat = &scene->materials[i];
        if (rhi_handle_valid(mat->albedo))             asset_texture_free(ctx, mat->albedo);
        if (rhi_handle_valid(mat->metallic_roughness))  asset_texture_free(ctx, mat->metallic_roughness);
        if (rhi_handle_valid(mat->normal_map))          asset_texture_free(ctx, mat->normal_map);
        if (rhi_handle_valid(mat->emissive))            asset_texture_free(ctx, mat->emissive);
        if (rhi_handle_valid(mat->occlusion))           asset_texture_free(ctx, mat->occlusion); /* R583 */
    }
    free(scene->materials);
    free(scene->nodes);
    free(scene->joint_parents); /* single alloc: joint_parents + inverse_bind */
    free(scene->anim_clips);
    free(scene->resources);
    free(scene->texture_sources); /* R604 */
    /* R612: CPU geometry store from a BSCN MESH_DATA chunk. */
    for (u32 i = 0; i < scene->mesh_geometry_count; i++) {
        free(scene->mesh_geometry[i].vertices);
        free(scene->mesh_geometry[i].indices);
    }
    free(scene->mesh_geometry);
    /* R613: CPU geometry store from a BSCN SKIN_MESH_DATA chunk. */
    for (u32 i = 0; i < scene->skinned_mesh_geometry_count; i++) {
        free(scene->skinned_mesh_geometry[i].vertices);
        free(scene->skinned_mesh_geometry[i].indices);
    }
    free(scene->skinned_mesh_geometry);
    memset(scene, 0, sizeof(*scene));
}

void scene_compute_world_transforms(Scene *scene) {
    /* R415: memoized DFS over parent_index — O(n) instead of the previous
     * iterate-until-stable loop (O(n × depth), O(n²) worst case). Results are
     * identical for valid scenes (the R256 order-independence is preserved:
     * a child at a lower index than its parent still resolves through the
     * parent's world transform). The visited-state array also breaks parent
     * cycles deterministically. R151's guards for malformed/self parent_index
     * are kept. */
    u32 n = scene->node_count;
    if (n == 0 || !scene->nodes) return;

    u8 *state = (u8 *)calloc(n, 1); /* 0 = unseen, 1 = on current chain, 2 = done */
    u32 *stack = (u32 *)malloc(n * sizeof(u32));
    if (!state || !stack) {
        free(state);
        free(stack);
        /* OOM fallback: at least leave valid (root) transforms behind. */
        for (u32 i = 0; i < n; i++) {
            scene->nodes[i].world_transform = scene->nodes[i].local_transform;
        }
        return;
    }

    for (u32 i = 0; i < n; i++) {
        if (state[i] != 0) continue;

        /* Walk up the parent chain, pushing unresolved nodes, until a root,
         * an already-resolved node, or a cycle is reached. */
        u32 top = 0;
        u32 cur = i;
        while (state[cur] == 0) {
            SceneNode *node = &scene->nodes[cur];
            u32 p = node->parent_index;
            /* R151: guard malformed/self parent_index (out-of-bounds read). */
            if (p == UINT32_MAX || p >= n || p == cur) {
                node->world_transform = node->local_transform;
                state[cur] = 2;
                break;
            }
            stack[top++] = cur;
            state[cur] = 1;
            cur = p;
        }
        if (state[cur] == 1) {
            /* Parent cycle: treat the re-entered node as its own root so the
             * chain below it resolves deterministically. */
            scene->nodes[cur].world_transform = scene->nodes[cur].local_transform;
            state[cur] = 2;
        }
        /* Resolve the pushed chain deepest-first; every parent is done. The
         * cycle entry point `cur` is on the stack too — it was already
         * resolved as a root above, so skip it to avoid double composition. */
        while (top > 0) {
            u32 idx = stack[--top];
            if (idx == cur) continue;
            SceneNode *node = &scene->nodes[idx];
            node->world_transform = mat4_mul(scene->nodes[node->parent_index].world_transform,
                                             node->local_transform);
            state[idx] = 2;
        }
    }

    free(state);
    free(stack);
}

/* ---- Async loading wrappers ---- */

typedef struct {
    AssetCtx *ctx;
    AssetAsyncCallback user_cb;
    void *user;
} AssetTextureAsyncCtx;

static void asset_texture_async_done(void *user_data, void *data, u32 size) {
    AssetTextureAsyncCtx *actx = (AssetTextureAsyncCtx *)user_data;

    if (actx && actx->user_cb) {
        actx->user_cb(actx->user, data, size);
    } else if (data) {
        free(data);
    }

    free(actx);
}

u64 asset_load_texture_async(AssetCtx *ctx, const char *path,
                             AssetAsyncCallback cb, void *user) {
    if (!ctx || !path || !cb) return 0;

    AssetTextureAsyncCtx *actx = calloc(1, sizeof(*actx));
    if (!actx) return 0;
    actx->ctx = ctx;
    actx->user_cb = cb;
    actx->user = user;

    u64 id = async_loader_request_texture(path, asset_texture_async_done, actx,
                                          ASYNC_PRIORITY_HIGH);
    if (id == 0) free(actx);
    return id;
}

u64 asset_load_file_async(AssetCtx *ctx, const char *path,
                          AssetAsyncCallback cb, void *user) {
    (void)ctx;
    return async_loader_request(path, cb, user);
}
