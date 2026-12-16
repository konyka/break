#pragma once
#include <core/types.h>
#include <rhi/rhi.h>
#include <math/math.h>
#include <animation/skeleton.h>

typedef struct VFS VFS;

typedef struct {
    RHIDevice *device;
    VFS       *vfs;
} AssetCtx;

void     asset_ctx_init(AssetCtx *ctx, RHIDevice *dev);
RHITexture asset_load_texture(AssetCtx *ctx, const char *path);
void     asset_texture_free(AssetCtx *ctx, RHITexture tex);

typedef enum {
    ALPHA_OPAQUE = 0,
    ALPHA_MASK   = 1,
    ALPHA_BLEND  = 2,
} AlphaMode;

typedef struct {
    RHITexture albedo;
    RHITexture metallic_roughness;
    RHITexture normal_map;
    RHITexture emissive;
    /* R583: glTF occlusionTexture (R channel = occlusion). Consumed by the
     * deferred G-Buffer as ao = mix(1.0, tex.r, occlusion_strength); the
     * white 1x1 fallback preserves the textureless behavior (ao = 1). */
    RHITexture occlusion;
    float      base_color[4];
    float      metallic_factor;
    float      roughness_factor;
    float      emissive_strength;
    /* R582: glTF emissiveFactor (spec default [0,0,0] — an emissive texture
     * alone emits nothing). Composed with the emissive texture and
     * emissive_strength into the deferred G-Buffer emissive target. */
    float      emissive_factor[3];
    /* Runtime-only Track View material state; not serialized or inferred to
     * have a different renderer's Blinn-Phong semantics. */
    float      specular_factor[3];
    float      shininess;
    float      shader_params[9];
    /* R581: glTF occlusionTexture.strength (1.0 when the material has no
     * occlusion texture). R583: consumed by the deferred G-Buffer as the
     * strength of the per-pixel occlusion mix(1.0, tex.r, strength). */
    float      occlusion_strength;
    AlphaMode  alpha_mode;
    float      alpha_cutoff;
    void      *_material_ptr;
} Material;

typedef struct {
    RHIBuffer vertex_buf;
    RHIBuffer index_buf;
    u32       index_count;
    u32       vertex_count;
    u32       material_idx;
    Vec3      aabb_min;
    Vec3      aabb_max;
    /* R705: mesh slots of up to two authored lower-detail alternatives.
     * These are references, not owned resources; zero count = auto-generate. */
    u32       authored_lod[2];
    u8        authored_lod_count;
} Mesh;

/* R612: CPU-side mesh geometry recovered from a BSCN MESH_DATA chunk (or, as
 * of R613, a SKIN_MESH_DATA chunk — the same record shape serves both stores;
 * the stride is implied by which store holds the record: 32 for
 * Scene.mesh_geometry, 64 for Scene.skinned_mesh_geometry).
 * The GPU halves (asset_scene_rebuild_meshes /
 * asset_scene_rebuild_skinned_meshes) upload these bytes into fresh buffers.
 * `vertices` is vertex_count * stride bytes in the engine's Vertex layout
 * (pos3 + normal3 + uv2, 32 bytes) or SkinnedVertex layout (+ joints u32x4 +
 * weights f32x4, 64 bytes); `indices` holds index_count u32 entries (the
 * loader widens all glTF index widths to u32, so that is the on-disk width
 * too). Owned by Scene. */
typedef struct {
    u32  mesh_index;   /* scene mesh slot == manifest mesh entry ref_index */
    u32  vertex_count;
    u32  index_count;  /* 0 = non-indexed */
    u8  *vertices;
    u32 *indices;
} SceneMeshGeometry;

typedef struct {
    RHIBuffer vertex_buf;
    RHIBuffer index_buf;
    u32       index_count;
    /* R613: vertex count — recorded so the BSCN skinned-geometry save path
     * can size its staging without a GPU query (SkinnedMesh carries no
     * AABB; skinned meshes are not culled by one). */
    u32       vertex_count;
    u32       material_idx;
    bool      skinned;
} SkinnedMesh;

typedef struct {
    Mat4    local_transform;
    Mat4    world_transform;
    u32     parent_index;
    u32     mesh_index;
    u32     material_idx;
    u32     skin_mesh_index;
    bool    has_mesh;
    bool    skinned;
} SceneNode;

/* A serialized resource reference (mesh/material/texture) recovered from the
 * BSCN RESOURCES chunk. `guid` is a deterministic content hash so the same
 * resource keeps a stable identity across save/load. `type` holds a
 * BscnResourceType value; `ref_index` is the scene-local mesh/material index it
 * identifies (or the RHI handle index for textures). When `flags & 1` the
 * inline descriptor (`u0..u2`, `f[]`) is valid (controlled by
 * SerializeOptions.include_resources). */
typedef struct {
    u64  guid;
    u32  type;        /* BscnResourceType */
    u32  ref_index;
    u32  flags;       /* bit0: descriptor inlined */
    u32  u0, u1, u2;  /* mesh: index_count, vertex_count, material_idx
                         material: alpha_mode, has_albedo, texture-presence
                         bits (R585, BSCN v2: bit0 mr, bit1 normal,
                         bit2 emissive, bit3 occlusion; 0 in v1 files) */
    /* R605 (BSCN v3): material per-slot texture links — the manifest's
     * material->texture wiring, which presence bits alone cannot express.
     * tex_slots[0..4] = albedo, metallic_roughness, normal, emissive,
     * occlusion; the value is the linked texture entry's ref_index (RHI
     * handle index at save time), or ~0u when the slot is empty / unknown
     * (v1/v2 files back-fill ~0u; non-material entries write ~0u). Kept
     * between u0..u2 and f[] so the guid hash domain stays one contiguous
     * run (8 u32 + 12 f32). */
    u32  tex_slots[5];
    f32  f[12];       /* mesh: aabb_min(3)+aabb_max(3)
                         material: base_color(4)+metallic+roughness+
                         emissive_strength+cutoff (f[0..7], v1 layout) +
                         occlusion_strength (f[8], R585; v1 loads default
                         1.0) + emissive_factor rgb (f[9..11], R585; v1
                         loads default 0) */
    char path[64];    /* optional source path; empty when unknown. R604: for
                         BSCN_RES_TEXTURE entries the serializer fills this
                         from Scene.texture_sources (the glTF image uri as
                         authored, relative to the glTF file) — a content-
                         stable identity, unlike the cross-process-meaningless
                         handle index in ref_index. */
} SceneResource;

/* R604: texture source-path manifest entry — maps a texture handle index to
 * the glTF image uri it was loaded from (as authored, relative to the glTF
 * file; truncated to 63 chars at record time). Populated by asset_load_gltf
 * only; programmatic scenes leave the table empty and their texture resource
 * paths stay empty (= "unknown"). */
typedef struct {
    u32  handle_index; /* RHITexture.index */
    char uri[64];
} SceneTextureSource;

typedef struct {
    Material     *materials;
    u32           material_count;
    Mesh         *meshes;
    u32           mesh_count;
    SkinnedMesh  *skinned_meshes;
    u32           skinned_mesh_count;
    SceneNode    *nodes;
    u32           node_count;
    u32           joint_count;
    u32          *joint_parents;
    Mat4         *inverse_bind;
    u32           anim_clip_count;
    AnimClip     *anim_clips;
    /* Resource manifest (RESOURCES chunk); populated on load, owned by Scene. */
    SceneResource *resources;
    u32            resource_count;
    /* R604: texture handle -> source uri table (glTF loads only); consumed by
     * the BSCN serializer to fill SceneResource.path for texture entries.
     * Owned by Scene, freed by asset_scene_free. */
    SceneTextureSource *texture_sources;
    u32                 texture_source_count;
    /* R612: static-mesh geometry recovered from a BSCN MESH_DATA chunk
     * (scene_load_binary). Populated only by BSCN load; glTF loads leave it
     * empty (their geometry goes straight to GPU buffers). Freed by
     * scene_serial_free / asset_scene_free. */
    SceneMeshGeometry  *mesh_geometry;
    u32                 mesh_geometry_count;
    /* R613: skinned-mesh geometry recovered from a BSCN SKIN_MESH_DATA chunk
     * (scene_load_binary) — the skinned counterpart of mesh_geometry.
     * Populated only by BSCN load; glTF loads leave it empty (their geometry
     * goes straight to GPU buffers). Freed by scene_serial_free /
     * asset_scene_free. */
    SceneMeshGeometry  *skinned_mesh_geometry;
    u32                 skinned_mesh_geometry_count;
} Scene;

/* R607: rebind manifest-wired textures into a scene's materials — the GPU
 * half of the BSCN material roundtrip. Precondition: the manifest
 * (scene->resources) is loaded and scene->materials is populated (call
 * scene_rebuild_materials_from_manifest first for BSCN-loaded scenes).
 * For every material resource entry, each tex_slots[k] naming a texture
 * entry with a non-empty path is loaded from base_dir + '/' + path
 * (path as-is when base_dir is NULL/empty) and assigned to the material's
 * k-th slot (albedo/mr/normal/emissive/occlusion). Best-effort: missing
 * files / unknown refs keep the slot's current handle; slots already
 * holding a valid handle are never touched. Repeated references share one
 * load (generational handles make the duplicate destroy in
 * asset_scene_free a no-op, same as R426). Returns the number of slots
 * rebound. */
u32      asset_scene_rebind_textures(AssetCtx *ctx, Scene *scene,
                                     const char *base_dir);

/* R612: production geometry source for SerializeOptions.read_mesh_geometry.
 * `user` is the RHIDevice *; fills dst_vertices (vertex_count * 32 bytes) and
 * dst_indices (index_count * 4 bytes) by host readback of the mesh's GPU
 * buffers (rhi_buffer_read — the R186 MegaBuffer bake path proves this works
 * for DEVICE_LOCAL mesh buffers on both backends). Returns false for invalid
 * buffer handles or a failed readback; index_count == 0 meshes read no
 * indices (dst_indices may be NULL). */
bool     asset_mesh_geometry_reader(void *user, const Mesh *mesh, u32 mesh_index,
                                    void *dst_vertices, usize vertex_bytes,
                                    void *dst_indices, usize index_bytes);

/* R612: rebuild scene->meshes from the loaded manifest (mesh entries carry
 * the slot wiring) + mesh_geometry store (the bytes) — the GPU half of the
 * BSCN static-mesh geometry roundtrip. The manifest's BSCN_RES_MESH entries
 * are the slot-count authority (mesh_count = max ref_index + 1, mirroring
 * scene_rebuild_materials_from_manifest): a geometry record naming a slot
 * with no manifest entry is corrupt and fails the whole call, as is a
 * descriptor (flags & 1) whose u0/u1 disagree with the record's
 * index/vertex counts. Slots without a geometry record keep zeroed Mesh
 * structs (invalid handles — old v1-v3 files without a MESH_DATA chunk
 * degrade to empty meshes). material_idx comes from the descriptor's u2
 * when inlined, else 0; the AABB is recomputed from the vertex positions
 * (geometry is the source of truth). REPLACES scene->meshes: existing GPU
 * buffers are destroyed first. Returns false on corrupt data or GPU buffer
 * creation failure; on false scene->meshes is left empty. */
bool     asset_scene_rebuild_meshes(AssetCtx *ctx, Scene *scene);

/* R613: production geometry source for
 * SerializeOptions.read_skinned_mesh_geometry — the skinned counterpart of
 * asset_mesh_geometry_reader (host readback of the skinned mesh's GPU
 * buffers; user is the RHIDevice *). */
bool     asset_skinned_mesh_geometry_reader(void *user,
                                            const SkinnedMesh *mesh,
                                            u32 mesh_index,
                                            void *dst_vertices,
                                            usize vertex_bytes,
                                            void *dst_indices,
                                            usize index_bytes);

/* R613: rebuild scene->skinned_meshes from the loaded manifest
 * (BSCN_RES_SKINNED_MESH entries are the slot-count authority,
 * skinned_mesh_count = max ref_index + 1) + skinned_mesh_geometry store (the
 * bytes) — the GPU half of the BSCN skinned-mesh geometry roundtrip,
 * mirroring asset_scene_rebuild_meshes. A geometry record naming a slot with
 * no manifest entry is corrupt and fails the whole call, as is an inline
 * descriptor whose u0/u1 disagree with the record's index/vertex counts.
 * Slots without a geometry record keep zeroed SkinnedMesh structs (invalid
 * handles — old v1-v3 files without a SKIN_MESH_DATA chunk degrade to empty
 * meshes). material_idx comes from the descriptor's u2 when inlined, else 0;
 * every rebuilt mesh is flagged skinned. REPLACES scene->skinned_meshes:
 * existing GPU buffers are destroyed first. Returns false on corrupt data or
 * GPU buffer creation failure; on false scene->skinned_meshes is left
 * empty. */
bool     asset_scene_rebuild_skinned_meshes(AssetCtx *ctx, Scene *scene);

/* R615: full GPU-facing restore of a BSCN-loaded Scene — the consumption
 * half of the R612-R614 roundtrips, composing the four rebuild steps in
 * dependency order: materials from the manifest (CPU, R606), static mesh
 * buffers from the geometry store (R612), skinned mesh buffers (R613),
 * texture rebind from the manifest paths (R607, best-effort — never fails
 * the call). The rig (joint_parents/inverse_bind/anim_clips) is CPU data
 * already live in the Scene: nothing to rebuild; the caller passes it to
 * skeleton_set_joints. Returns false when a rebuild step reports corrupt
 * data; on false the scene is left valid but possibly partially rebuilt
 * (earlier steps stay applied) — discard it (asset_scene_free) rather than
 * render it. A manifest-less scene (old v1-v3 files) restores vacuously to
 * an honestly empty scene. */
bool     asset_scene_restore(AssetCtx *ctx, Scene *scene,
                             const char *texture_base_dir);

/* out_scene must be zero-initialized before the call (memset or {}): failure
 * paths unwind via asset_scene_free(ctx, out_scene), which frees whatever the
 * pointer fields hold. All in-tree callers zero it first. */
bool   asset_load_gltf(AssetCtx *ctx, const char *path, Scene *out_scene);
void   asset_scene_free(AssetCtx *ctx, Scene *scene);
void   scene_compute_world_transforms(Scene *scene);

/* ---- Async loading interface ---- */
typedef void (*AssetAsyncCallback)(void *user_data, void *data, u32 size);

u64  asset_load_texture_async(AssetCtx *ctx, const char *path,
                              AssetAsyncCallback cb, void *user);
u64  asset_load_file_async(AssetCtx *ctx, const char *path,
                           AssetAsyncCallback cb, void *user);
