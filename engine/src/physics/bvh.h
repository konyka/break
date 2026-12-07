#ifndef BVH_H
#define BVH_H

#include "../core/types.h"
#include "../math/math.h"

#define BVH_NULL 0xFFFFFFFF

typedef struct {
    Vec3 min, max;
} BVHAABB;

typedef struct {
    BVHAABB bounds;
    u32 left;           /* left child index (BVH_NULL = leaf) */
    u32 right;          /* right child index */
    u32 object_index;   /* leaf: object index; internal: BVH_NULL */
    u32 parent;         /* parent node index (for refit) */
} BVHNode;

typedef struct {
    BVHNode *nodes;
    u32 node_count;
    u32 capacity;
    u32 root;
    u32 *leaf_map;      /* object_index -> node_index mapping */
    u32 object_count;
    /* Persistent build buffer (avoids per-build malloc/free) */
    u32 *_build_indices;
    u32  _build_indices_cap;
} BVH;

/* Lifecycle */
void bvh_init(BVH *bvh, u32 initial_capacity);
void bvh_destroy(BVH *bvh);

/* Build (SAH) */
void bvh_build(BVH *bvh, const BVHAABB *aabbs, u32 count);

/* Incremental update */
void bvh_refit(BVH *bvh, u32 object_index, BVHAABB new_bounds);
/* Batched refit: bvh_set_leaf_bounds writes leaves without walking up, then
 * bvh_refit_internal recomputes every internal node once, children before
 * parents (bvh_build allocates nodes in preorder, so a parent's index is
 * below its children's). Each internal node becomes union(left, right) of
 * its final children, which is exactly what bvh_refit per changed leaf
 * gives for every node above a changed leaf; subtrees with no change since
 * the build can differ from their build-time fold only where min/max
 * depends on operand order (signed zeros, NaN bounds). O(nodes) instead of
 * O(changed leaves * depth). */
void bvh_set_leaf_bounds(BVH *bvh, u32 object_index, BVHAABB new_bounds);
void bvh_refit_internal(BVH *bvh);

/* Query */
typedef void (*BVHPairCallback)(u32 a, u32 b, void *ctx);
void bvh_query_pairs(const BVH *bvh, BVHPairCallback callback, void *ctx);

/* Splits bvh_query_pairs into independent subtree pairs. Running
 * bvh_query_pairs_from on every task in order reports exactly the pairs of
 * bvh_query_pairs in the same order, so the tasks can run on different
 * threads and their results be concatenated. Expands the traversal to
 * max_depth; returns the number of tasks, which may exceed cap (only the
 * first cap are written). */
typedef struct {
    u32 node_a;
    u32 node_b;
} BVHPairTask;
u32 bvh_pair_tasks(const BVH *bvh, u32 max_depth, BVHPairTask *out, u32 cap);
void bvh_query_pairs_from(const BVH *bvh, BVHPairTask task, BVHPairCallback callback, void *ctx);

typedef struct {
    u32 object_index;
    f32 t;         /* hit distance */
} BVHRayHit;

/* `hit` is optional when the caller only needs to know whether any object
 * intersects the ray. */
bool bvh_raycast(const BVH *bvh, Vec3 origin, Vec3 dir, f32 max_dist, BVHRayHit *hit);
/* Same query with an optional leaf predicate: an object counts only when
 * accept(object_index, user) is true. NULL accept accepts every object, which
 * makes this identical to bvh_raycast. Traversal stays pruned by the best
 * accepted hit, so a rejected leaf never widens the search. */
typedef bool (*BVHRayAcceptFn)(u32 object_index, void *user);
bool bvh_raycast_filtered(const BVH *bvh, Vec3 origin, Vec3 dir, f32 max_dist,
                          BVHRayAcceptFn accept, void *user, BVHRayHit *hit);

/* Single-object query: find all objects overlapping a given AABB */
u32 bvh_query_aabb(const BVH *bvh, BVHAABB query, u32 *results, u32 max_results);

#endif
