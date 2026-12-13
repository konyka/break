#ifndef SCENE_SERIAL_H
#define SCENE_SERIAL_H

#include <ecs/ecs.h>
#include <asset/asset.h>
#include <core/types.h>

/* ---- Binary scene format ----
 * File layout:
 *   [BscnHeader]
 *   [BscnChunkEntry * chunk_count]
 *   [Chunk 1 data ...]
 *   [Chunk 2 data ...]
 *   ...
 *
 * Little-endian assumption (all modern x86/ARM targets).
 */

#define BSCN_MAGIC   0x4E534342u   /* "BSCN" little-endian */
/* R585: v2 — the RESOURCES material descriptor grows from f[8] to f[12]
 * (+occlusion_strength, +emissive_factor rgb) and u2 gains texture-presence
 * bits; v1 files (f[8] descriptors) remain loadable and get glTF defaults
 * (occlusion_strength 1.0, emissive_factor 0).
 * R605: v3 — the inline descriptor gains tex_slots[5] between u0..u2 and
 * f[12]: material per-slot texture links (albedo/mr/normal/emissive/
 * occlusion -> linked texture entry's ref_index, ~0u = empty/unknown).
 * v1/v2 files remain loadable with tex_slots back-filled to ~0u. */
#define BSCN_VERSION    3u
#define BSCN_VERSION_V2 2u
#define BSCN_VERSION_V1 1u
/* R398: load paths read the whole file into memory; cap before malloc. */
#define BSCN_MAX_FILE_BYTES (64u << 20)  /* 64 MiB */

bool scene_serial_test_bytebuf_rejects_wrap(void);
bool scene_serial_test_prefab_block_rejects_wrap(void);

typedef enum {
    BSCN_CHUNK_ENTITIES    = 1,
    BSCN_CHUNK_COMPONENTS  = 2,
    BSCN_CHUNK_HIERARCHY   = 3,
    BSCN_CHUNK_RESOURCES   = 4,
    BSCN_CHUNK_SCENE_NODES = 5,
    /* R612: optional static-mesh geometry payload. The chunk is emitted only
     * when the save is given a geometry source (SerializeOptions
     * .read_mesh_geometry) and the scene has meshes; readers that predate it
     * skip unknown chunk types (the load switch's default), so it stays
     * compatible with BSCN v3 without a version bump.
     * Layout: u32 record_count, then per record:
     *   u32 mesh_index    — scene mesh slot == manifest mesh ref_index
     *   u32 vertex_count  — > 0
     *   u32 index_count   — 0 = non-indexed mesh (no index payload)
     *   u32 vertex_stride — must be BSCN_MESH_VERTEX_STRIDE
     *   u8  vertices[vertex_count * vertex_stride]
     *   u32 indices[index_count]
     */
    BSCN_CHUNK_MESH_DATA   = 6,
    /* R613: optional skinned-mesh geometry payload — the skinned counterpart
     * of MESH_DATA. Emitted only when the save is given a skinned geometry
     * source (SerializeOptions.read_skinned_mesh_geometry) and the scene has
     * skinned meshes; readers that predate it skip unknown chunk types (the
     * load switch's default), so it stays compatible with BSCN v3 without a
     * version bump. Same record layout as MESH_DATA, except vertex_stride
     * must be BSCN_SKINNED_MESH_VERTEX_STRIDE and mesh_index names a slot in
     * Scene.skinned_meshes (== the manifest's BSCN_RES_SKINNED_MESH
     * ref_index), an index space separate from the static MESH_DATA one. */
    BSCN_CHUNK_SKIN_MESH_DATA = 7,
    /* R614: optional rig payload — the scene's joint hierarchy + inverse
     * bind matrices. Emitted whenever the saved scene has a rig
     * (joint_count > 0 with both arrays present; CPU-resident data, so no
     * reader callback is needed — presence signals the rig existed).
     * Readers that predate it skip unknown chunk types (the load switch's
     * default), so it stays compatible with BSCN v3 without a version bump.
     * Layout:
     *   u32 joint_count              — 1..SKELETON_MAX_JOINTS
     *   u32 joint_parents[count]     — < joint_count, or ~0u for a root (and
     *                                  for joints whose glTF parent is not a
     *                                  joint, mirroring the loader)
     *   f32 inverse_bind[count][16]  — column-major Mat4, all finite
     */
    BSCN_CHUNK_SKELETON = 8,
    /* R614: optional animation-clip payload. Emitted only when the scene has
     * clips AND a rig (channels index joints — clips without the SKELETON
     * chunk are meaningless, and the loader rejects such files). Same
     * v3-compat skip rule as the other optional chunks.
     * Layout: u32 clip_count (1..64), then per clip:
     *   f32 duration (finite), u32 loop (0/1)
     *   u32 channel_count (0..SKELETON_MAX_CHANNELS), then per channel:
     *     u32 joint_index (< joint_count), u32 path (0..2), u32 interp (0..1),
     *     u32 keyframe_count (1..SKELETON_MAX_KEYFRAMES),
     *     f32 times[count], f32 values[count][4] (all finite)
     *   u32 event_count (0..SKELETON_MAX_EVENTS), then per event:
     *     f32 time (finite), u32 name_len (< SKELETON_MAX_EVENT_NAME),
     *     u8 name[name_len] (no NUL on disk)
     * Runtime state (clip time/playing) is not serialized: loaded clips are
     * re-initialized like fresh glTF loads (time 0, playing). */
    BSCN_CHUNK_ANIMS = 9
} BscnChunkType;

/* R612: byte stride of the engine's static mesh vertex contract
 * (pos3 + normal3 + uv2, all f32). The loader rejects records with any other
 * stride — a future layout change is a new format, not a silent reinterpret. */
#define BSCN_MESH_VERTEX_STRIDE 32u

/* R613: byte stride of the engine's skinned mesh vertex contract (pos3 +
 * normal3 + uv2 f32 = 32, then joints u32x4 = 16 and weights f32x4 = 16).
 * SKIN_MESH_DATA records must carry exactly this stride. */
#define BSCN_SKINNED_MESH_VERTEX_STRIDE 64u

typedef struct {
    u32 type;
    u32 offset;
    u32 size;
} BscnChunkEntry;

typedef struct {
    u32 magic;
    u32 version;
    u32 chunk_count;
    /* followed by chunk_count * BscnChunkEntry */
} BscnHeader;

/* Resource reference type ids (stored in RESOURCES chunk). */
typedef enum {
    BSCN_RES_MESH     = 1,
    BSCN_RES_TEXTURE  = 2,
    BSCN_RES_MATERIAL = 3,
    BSCN_RES_SCENE    = 4,
    /* R613: skinned-mesh manifest entry — one per Scene.skinned_meshes slot.
     * ref_index is the skinned-mesh slot (an index space separate from
     * BSCN_RES_MESH); the inline descriptor carries u0 = index_count,
     * u1 = vertex_count, u2 = material_idx (f[] stays zero — skinned meshes
     * carry no AABB). Loaders that predate R613 keep the entry in the
     * manifest and never act on it (load_resources_chunk is type-agnostic). */
    BSCN_RES_SKINNED_MESH = 5
} BscnResourceType;

/* Serialization options. */
typedef struct {
    bool include_resources; /* inline resource bytes (false = path-only refs) */
    bool pretty_json;       /* pretty-printed JSON output */
    /* R612: optional static-mesh geometry source. When set (and the scene has
     * meshes), scene_save_binary emits a MESH_DATA chunk: for each mesh the
     * serializer stages vertex_count * BSCN_MESH_VERTEX_STRIDE vertex bytes
     * and index_count * 4 index bytes and calls this to fill them. The
     * callback is the validity/authority layer — the serializer itself makes
     * no RHI calls, so tests can drive it with a fake. A false return skips
     * that mesh's record with a warning (best-effort, mirrors the R607
     * texture rebind policy); the save still succeeds. Meshes with
     * vertex_count == 0 are skipped without calling the reader.
     * Production wiring: asset_mesh_geometry_reader with user = RHIDevice. */
    bool (*read_mesh_geometry)(void *user, const Mesh *mesh, u32 mesh_index,
                               void *dst_vertices, usize vertex_bytes,
                               void *dst_indices, usize index_bytes);
    void *read_mesh_geometry_user;
    /* R613: optional skinned-mesh geometry source — the skinned counterpart
     * of read_mesh_geometry. When set (and the scene has skinned meshes),
     * scene_save_binary emits a SKIN_MESH_DATA chunk: for each skinned mesh
     * the serializer stages vertex_count * BSCN_SKINNED_MESH_VERTEX_STRIDE
     * vertex bytes and index_count * 4 index bytes and calls this to fill
     * them. A false return skips that mesh's record with a warning
     * (best-effort); meshes with vertex_count == 0 are skipped without
     * calling the reader.
     * Production wiring: asset_skinned_mesh_geometry_reader with
     * user = RHIDevice. */
    bool (*read_skinned_mesh_geometry)(void *user, const SkinnedMesh *mesh,
                                       u32 mesh_index, void *dst_vertices,
                                       usize vertex_bytes, void *dst_indices,
                                       usize index_bytes);
    void *read_skinned_mesh_geometry_user;
} SerializeOptions;

/* ---- Binary format ---- */
bool scene_save_binary(const World *w, const Scene *s,
                       const char *path, const SerializeOptions *opts);
bool scene_load_binary(World *w, Scene *s, const char *path);
/* Memory form of the BSCN reader. The bytes are borrowed for the call and
 * need no particular alignment; parsing and the fresh-world/Scene commit
 * rules are identical to the file API. */
bool scene_load_binary_memory(World *w, Scene *s, const void *data, usize size);
/* R380: validate BSCN without mutating World — use before clear-on-load. */
bool scene_probe_binary(const char *path);

/* Free the RESOURCES manifest owned by a Scene (safe on NULL / empty). */
void scene_resources_free(Scene *s);

/* Decode a RESOURCES chunk payload (the bytes a chunk table entry points
 * at, e.g. an editor document's kept chunk) with the loader's own rules:
 * the whole payload must be consumed and `version` must be a BSCN file
 * version the reader knows (v1..BSCN_VERSION). On success the caller frees
 * *out_resources (NULL for an empty manifest). On failure both outputs are
 * cleared. */
bool scene_resources_parse_chunk(const void *bytes, usize size, u32 version,
                                 SceneResource **out_resources, u32 *out_count);

/* R383: teardown for a Scene populated by scene_load_binary / scene_load_json
 * outside the asset pipeline. Those loaders allocate both `nodes` and
 * `resources`, but asset_scene_free needs an AssetContext + RHI device, so a
 * standalone caller (BSCN reload, tests) had no way to release `nodes`.
 * Safe on NULL and on repeated calls. */
void scene_serial_free(Scene *s);

/* R606: rebuild scene->materials from the loaded RESOURCES manifest (the
 * CPU half of material roundtrip). Each BSCN_RES_MATERIAL entry's ref_index
 * is the material slot; descriptorless entries (refs-only saves) and sparse
 * holes get glTF defaults (base_color 1, metallic/roughness 1, cutoff 0.5,
 * occlusion_strength 1, emissive_factor 0, ALPHA_OPAQUE). Texture handles
 * stay invalid — rebinding needs a device + path base. Replaces any existing
 * materials array (freed by the scene's usual teardown). Returns false when
 * a material ref_index is out of range (>= resource_count, i.e. corrupt) or
 * on allocation failure; on false the materials array is left empty. */
bool scene_rebuild_materials_from_manifest(Scene *s);

/* ---- JSON text format (debug/editor) ---- */
bool scene_save_json(const World *w, const Scene *s,
                     const char *path, const SerializeOptions *opts);
bool scene_load_json(World *w, Scene *s, const char *path);

/* ---- Prefab: subgraph save + instantiate ---- */
bool scene_save_prefab(const World *w, const Entity *entities,
                       u32 count, const char *path);
/* R416: instantiate loads via scene_load_binary, which has REPLACE semantics —
 * the scene's existing nodes/resources are freed and swapped for the loaded
 * ones (it does not append). The position offset is applied to every loaded
 * node's local transform. */
bool scene_instantiate_prefab(World *w, Scene *s,
                              const char *path, Vec3 position);

#endif /* SCENE_SERIAL_H */
