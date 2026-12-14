/* ==========================================================================
 *  test_physics.c — Unit tests for the physics + BVH module.
 * ========================================================================== */

#include "test_framework.h"
#include <physics/physics.h>
#include <math.h>
#include <float.h>
#include <stdint.h>

/* ----------------------------------------------------------------------- */
/*  AABB utilities                                                          */
/* ----------------------------------------------------------------------- */

TEST(aabb_from_body_basic)
{
    RigidBody b = {0};
    b.position     = vec3(5, 10, 15);
    b.half_extent  = vec3(1, 2, 3);
    AABB a = aabb_from_body(&b);
    ASSERT_TRUE(fabsf(a.min.e[0] - 4.0f) < 0.001f);
    ASSERT_TRUE(fabsf(a.min.e[1] - 8.0f) < 0.001f);
    ASSERT_TRUE(fabsf(a.min.e[2] - 12.0f) < 0.001f);
    ASSERT_TRUE(fabsf(a.max.e[0] - 6.0f) < 0.001f);
    ASSERT_TRUE(fabsf(a.max.e[1] - 12.0f) < 0.001f);
    ASSERT_TRUE(fabsf(a.max.e[2] - 18.0f) < 0.001f);
}

TEST(aabb_overlap_true)
{
    AABB a = { .min = vec3(0,0,0), .max = vec3(2,2,2) };
    AABB b = { .min = vec3(1,1,1), .max = vec3(3,3,3) };
    ASSERT_TRUE(aabb_overlap(a, b));
}

TEST(aabb_overlap_false)
{
    AABB a = { .min = vec3(0,0,0), .max = vec3(1,1,1) };
    AABB b = { .min = vec3(2,2,2), .max = vec3(3,3,3) };
    ASSERT_TRUE(!aabb_overlap(a, b));
}

TEST(aabb_overlap_touching)
{
    AABB a = { .min = vec3(0,0,0), .max = vec3(1,1,1) };
    AABB b = { .min = vec3(1,0,0), .max = vec3(2,1,1) };
    /* Touching edges count as overlapping (>=) */
    ASSERT_TRUE(aabb_overlap(a, b));
}

/* ----------------------------------------------------------------------- */
/*  PhysicsWorld                                                             */
/* ----------------------------------------------------------------------- */

TEST(world_create_destroy)
{
    PhysicsWorld *pw = physics_world_create(64);
    ASSERT_NOT_NULL(pw);
    ASSERT_EQ(pw->count, 0u);
    ASSERT_EQ(pw->capacity, 64u);
    physics_world_destroy(pw);
}

TEST(body_create)
{
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0,5,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    ASSERT_EQ(id.index, 0u);
    ASSERT_EQ(pw->count, 1u);
    ASSERT_TRUE(fabsf(pw->bodies[0].position.e[1] - 5.0f) < 0.001f);
    ASSERT_TRUE(!pw->bodies[0].is_static);
    physics_world_destroy(pw);
}

TEST(body_create_full_returns_invalid)
{
    PhysicsWorld *pw = physics_world_create(2);
    PhysicsBodyHandle first = physics_body_create(pw, vec3(0,0,0), vec3(1,1,1), 1.0f, false, 0);
    PhysicsBodyHandle second = physics_body_create(pw, vec3(1,0,0), vec3(1,1,1), 1.0f, false, 0);
    ASSERT_EQ(first.index, 0u);
    ASSERT_EQ(second.index, 1u);
    ASSERT_FALSE(physics_body_handle_is_valid(
        physics_body_create(pw, vec3(2,0,0), vec3(1,1,1), 1.0f, false, 0)));
    ASSERT_EQ(pw->count, 2u);
    physics_world_destroy(pw);
}

TEST(body_create_reuses_del_parked_slot)
{
    /* R376/R377: Del parks with spawn_frame=UINT32_MAX; create must reuse. */
    PhysicsWorld *pw = physics_world_create(2);
    PhysicsBodyHandle ground = physics_body_create(pw, vec3(0,-2,0), vec3(20,0.5f,20), 0.0f, true, 0);
    PhysicsBodyHandle dynamic = physics_body_create(pw, vec3(1,5,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    ASSERT_EQ(ground.index, 0u);
    ASSERT_EQ(dynamic.index, 1u);
    RigidBody *park = &pw->bodies[1];
    park->is_static = true;
    park->mass = 0.0f;
    park->inv_mass = 0.0f;
    park->position = vec3(0, -1000.0f, 0);
    park->spawn_frame = UINT32_MAX;
    ASSERT_TRUE(physics_body_is_parked(park));
    PhysicsBodyHandle id = physics_body_create(pw, vec3(2, 8, 0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 1);
    ASSERT_EQ(id.index, 1u);
    ASSERT_EQ(pw->count, 2u);
    ASSERT_TRUE(!pw->bodies[1].is_static);
    ASSERT_TRUE(pw->bodies[1].mass == 1.0f);
    ASSERT_TRUE(pw->bodies[1].position.e[1] == 8.0f);
    ASSERT_TRUE(!physics_body_is_parked(&pw->bodies[1]));
    physics_world_destroy(pw);
}

TEST(body_static)
{
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0,0,0), vec3(10,0.1f,10), 0.0f, true, 0);
    ASSERT_EQ(id.index, 0u);
    ASSERT_TRUE(pw->bodies[0].is_static);
    ASSERT_TRUE(pw->bodies[0].mass == 0.0f);
    physics_world_destroy(pw);
}

TEST(gravity_fall)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(0,10,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);

    f32 y0 = pw->bodies[0].position.e[1];
    /* Step 60 times at 1/60s = 1 second */
    for (int i = 0; i < 60; i++) physics_step(pw, 1.0f/60.0f);
    f32 y1 = pw->bodies[0].position.e[1];
    /* After 1s of gravity, body should have fallen */
    ASSERT_TRUE(y1 < y0);
    physics_world_destroy(pw);
}

TEST(impulse)
{
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0,0,0), vec3(0.5f,0.5f,0.5f), 2.0f, false, 0);
    /* Apply upward impulse: F=20N, mass=2kg -> dv=10 m/s */
    physics_body_apply_impulse(pw, id, vec3(0, 20.0f, 0));
    ASSERT_TRUE(pw->bodies[id.index].velocity.e[1] > 9.0f);
    physics_world_destroy(pw);
}

TEST(impulse_static_ignored)
{
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0,0,0), vec3(1,1,1), 0.0f, true, 0);
    physics_body_apply_impulse(pw, id, vec3(100, 100, 100));
    ASSERT_TRUE(fabsf(pw->bodies[id.index].velocity.e[0]) < 0.001f);
    physics_world_destroy(pw);
}

TEST(collision_detection)
{
    PhysicsWorld *pw = physics_world_create(64);
    /* Two overlapping dynamic bodies */
    physics_body_create(pw, vec3(0, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    physics_body_create(pw, vec3(0.5f, 0, 0), vec3(1,1,1), 1.0f, false, 0);

    physics_step(pw, 1.0f/60.0f);
    /* Should detect at least one collision */
    ASSERT_TRUE(pw->collision_count > 0);
    physics_world_destroy(pw);
}

TEST(collision_resolves_approach_velocity)
{
    /* R262: two equal-mass dynamic boxes overlapping and moving toward each other
     * must have their approach velocity resolved (stopped/reversed) by the normal
     * impulse. Before the fix the inverted guard skipped the impulse whenever the
     * bodies were approaching, leaving the closing velocity untouched. */
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(-0.9f, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3( 0.9f, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    pw->bodies[a.index].velocity = vec3( 5, 0, 0);  /* A moving +X toward B */
    pw->bodies[b.index].velocity = vec3(-5, 0, 0);  /* B moving -X toward A */

    physics_step(pw, 1.0f/60.0f);

    ASSERT_TRUE(pw->collision_count > 0);
    /* A was closing at +4.9 (post-damping). Resolved it must no longer race
     * toward B; with restitution 0.3 it reverses to ~-1.5. Buggy code left ~+4.9. */
    ASSERT_TRUE(pw->bodies[a.index].velocity.e[0] < 1.0f);
    ASSERT_TRUE(pw->bodies[b.index].velocity.e[0] > -1.0f);
    physics_world_destroy(pw);
}

TEST(same_frame_contact_no_tunnel)
{
    /* R418: the broadphase pair query must run against post-integration AABBs.
     * Two boxes closing at moderate (non-CCD) speed first overlap during this
     * frame's motion; pre-fix the pair query used the pre-integration tree and
     * registered the contact a frame late. */
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(-1.0f, 0, 0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3( 1.0f, 0, 0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    pw->bodies[a.index].velocity = vec3( 12, 0, 0);  /* A moving +X toward B */
    pw->bodies[b.index].velocity = vec3(-12, 0, 0);  /* B moving -X toward A */

    /* ~0.19 m/frame each: frames 1-2 still leave a gap, frame 3 carries the
     * boxes into overlap and must register the contact in that same step. */
    physics_step(pw, 1.0f/60.0f);
    ASSERT_EQ(pw->collision_count, 0u);
    physics_step(pw, 1.0f/60.0f);
    ASSERT_EQ(pw->collision_count, 0u);
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->collision_count > 0);
    /* Contact resolved same-frame — the boxes did not pass through each other. */
    ASSERT_TRUE(pw->bodies[a.index].position.e[0] < pw->bodies[b.index].position.e[0]);
    physics_world_destroy(pw);
}

TEST(low_speed_landing_does_not_bounce)
{
    /* R696: a box landing on a static floor below RESTITUTION_VEL_THRESHOLD
     * (3 m/s) is perfectly inelastic: the closing velocity is removed, with no
     * rebound left over. Before, restitution 0.3 gave a 0.3x rebound on every
     * contact, so slow landings re-bounced several times. */
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle floor_id = physics_body_create(pw, vec3(0, -1.5f, 0), vec3(5, 0.5f, 5), 0.0f, true, 0);
    PhysicsBodyHandle box = physics_body_create(pw, vec3(0, -0.48f, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    (void)floor_id;
    pw->bodies[box.index].acceleration = vec3(0, 0, 0);
    pw->bodies[box.index].velocity = vec3(0, -2.0f, 0);
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->collision_count > 0);
    ASSERT_TRUE(pw->bodies[box.index].velocity.e[1] <= 0.0f);
    ASSERT_TRUE(pw->bodies[box.index].velocity.e[1] > -0.5f);
    physics_world_destroy(pw);
}

TEST(high_speed_landing_still_bounces)
{
    /* R696: above the threshold the contact keeps its restitution. */
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(0, -1.5f, 0), vec3(5, 0.5f, 5), 0.0f, true, 0);
    PhysicsBodyHandle box = physics_body_create(pw, vec3(0, -0.46f, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[box.index].acceleration = vec3(0, 0, 0);
    pw->bodies[box.index].velocity = vec3(0, -8.0f, 0);
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->collision_count > 0);
    ASSERT_TRUE(pw->bodies[box.index].velocity.e[1] > 1.0f);
    physics_world_destroy(pw);
}

TEST(ground_respawn)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(0,-20,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);

    /* The body is already below -10, step should trigger respawn */
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->respawn_count > 0);
    physics_world_destroy(pw);
}

TEST(raycast_hit)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(5, 0, 0), vec3(1,1,1), 1.0f, false, 0);

    /* Force BVH rebuild */
    physics_step(pw, 0.001f);

    PhysicsBodyHandle hit_body = {0};
    f32 hit_t = 0;
    bool hit = physics_raycast(pw, vec3(0,0,0), vec3(1,0,0), 100.0f, &hit_body, &hit_t);
    ASSERT_TRUE(hit);
    ASSERT_EQ(hit_body.index, 0u);
    ASSERT_TRUE(hit_t > 0.0f);
    physics_world_destroy(pw);
}

TEST(raycast_miss)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(5, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    physics_step(pw, 0.001f);

    /* Shoot in opposite direction */
    bool hit = physics_raycast(pw, vec3(0,0,0), vec3(-1,0,0), 100.0f, NULL, NULL);
    ASSERT_TRUE(!hit);
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */
/*  BVH standalone                                                          */
/* ----------------------------------------------------------------------- */

TEST(bvh_build_query)
{
    BVH bvh;
    bvh_init(&bvh, 4);

    BVHAABB aabbs[4];
    aabbs[0] = (BVHAABB){ .min = vec3(0,0,0),  .max = vec3(1,1,1) };
    aabbs[1] = (BVHAABB){ .min = vec3(5,5,5),  .max = vec3(6,6,6) };
    aabbs[2] = (BVHAABB){ .min = vec3(0.5f,0,0), .max = vec3(1.5f,1,1) }; /* overlaps with 0 */
    aabbs[3] = (BVHAABB){ .min = vec3(20,20,20), .max = vec3(21,21,21) };

    bvh_build(&bvh, aabbs, 4);
    ASSERT_TRUE(bvh.node_count > 0);

    /* Query AABB overlapping with box 0 and 2 */
    u32 results[8];
    u32 found = bvh_query_aabb(&bvh, (BVHAABB){ .min = vec3(0.2f,0.2f,0.2f), .max = vec3(0.8f,0.8f,0.8f) }, results, 8);
    ASSERT_TRUE(found >= 1);

    bvh_destroy(&bvh);
}

/* R288: bvh_query_pairs must report EVERY overlapping pair regardless of how
 * the tree places the two bodies (left vs right child) relative to their
 * object indices. The old `if (a < b)` guard dropped any pair whose nodeA leaf
 * had the larger index. */
typedef struct { u32 count; u32 a[64], b[64]; } PairRec;
static void pairrec_cb(u32 a, u32 b, void *ctx) {
    PairRec *r = (PairRec *)ctx;
    if (r->count < 64) { r->a[r->count] = a; r->b[r->count] = b; r->count++; }
}
static bool test_aabb_overlap(BVHAABB a, BVHAABB b) {
    for (int k = 0; k < 3; k++)
        if (a.max.e[k] < b.min.e[k] || b.max.e[k] < a.min.e[k]) return false;
    return true;
}

TEST(bvh_query_pairs_reports_all_overlaps)
{
    enum { N = 6 };
    BVH bvh;
    bvh_init(&bvh, N);

    /* Reversed position/index correlation: higher index sits at LOWER x, so a
     * centroid-split BVH tends to place higher-index bodies in the left child.
     * All six boxes share the region x in [0,1], so every pair overlaps. */
    BVHAABB aabbs[N];
    for (u32 i = 0; i < N; i++) {
        f32 cx = (f32)(N - 1 - i) * 0.2f; /* i=0 -> 1.0, i=5 -> 0.0 */
        aabbs[i] = (BVHAABB){ .min = vec3(cx - 1.0f, 0.0f, 0.0f),
                              .max = vec3(cx + 1.0f, 1.0f, 1.0f) };
    }
    bvh_build(&bvh, aabbs, N);

    /* Ground truth via brute-force AABB overlap. */
    u32 expected = 0;
    for (u32 i = 0; i < N; i++)
        for (u32 j = i + 1; j < N; j++)
            if (test_aabb_overlap(aabbs[i], aabbs[j])) expected++;
    ASSERT_EQ(expected, (u32)(N * (N - 1) / 2)); /* all 15 overlap */

    PairRec rec = {0};
    bvh_query_pairs(&bvh, pairrec_cb, &rec);

    /* No dropped pairs, no duplicates. */
    ASSERT_EQ(rec.count, expected);

    /* Every reported pair is canonical (a < b) and each unordered pair unique. */
    bool seen[N][N];
    for (u32 i = 0; i < N; i++) for (u32 j = 0; j < N; j++) seen[i][j] = false;
    for (u32 k = 0; k < rec.count; k++) {
        ASSERT_TRUE(rec.a[k] < rec.b[k]);
        ASSERT_TRUE(rec.b[k] < N);
        ASSERT_TRUE(!seen[rec.a[k]][rec.b[k]]);
        seen[rec.a[k]][rec.b[k]] = true;
    }

    bvh_destroy(&bvh);
}

TEST(bvh_coincident_objects_not_dropped)
{
    /* R302: when all centroids coincide (duplicate / tightly-clustered bodies),
     * SAH finds no valid split (every candidate leaves one side empty) and the
     * partition used to collapse to a (1, count-1) split, driving tree depth to
     * O(N). Once depth passed BVH_MAX_DEPTH the forced single-object leaf
     * SILENTLY DROPPED the remaining objects (their leaf_map stayed 0), so they
     * vanished from every query → missed collisions. A median split keeps depth
     * O(log N), so every object remains reachable. N=40 > BVH_MAX_DEPTH(32) so
     * the pre-fix chain would drop ~7 objects; the fix keeps all 40. */
    enum { N = 40 };
    BVH bvh;
    bvh_init(&bvh, N);

    BVHAABB aabbs[N];
    for (u32 i = 0; i < N; i++)
        aabbs[i] = (BVHAABB){ .min = vec3(0,0,0), .max = vec3(1,1,1) }; /* all coincident */
    bvh_build(&bvh, aabbs, N);

    u32 results[64];
    u32 found = bvh_query_aabb(&bvh,
        (BVHAABB){ .min = vec3(0.2f,0.2f,0.2f), .max = vec3(0.8f,0.8f,0.8f) }, results, 64);
    ASSERT_EQ(found, (u32)N); /* every coincident object must stay reachable */

    /* Each object maps to a distinct valid leaf — none dropped, none duplicated. */
    bool seen[N];
    for (u32 i = 0; i < N; i++) seen[i] = false;
    for (u32 k = 0; k < found; k++) {
        ASSERT_TRUE(results[k] < (u32)N);
        ASSERT_TRUE(!seen[results[k]]);
        seen[results[k]] = true;
    }

    bvh_destroy(&bvh);
}

TEST(bvh_raycast_test)
{
    BVH bvh;
    bvh_init(&bvh, 2);

    BVHAABB aabbs[2];
    aabbs[0] = (BVHAABB){ .min = vec3(4,-1,-1), .max = vec3(6,1,1) };
    aabbs[1] = (BVHAABB){ .min = vec3(10,10,10), .max = vec3(11,11,11) };
    bvh_build(&bvh, aabbs, 2);

    BVHRayHit hit;
    bool ok = bvh_raycast(&bvh, vec3(0,0,0), vec3(1,0,0), 100.0f, &hit);
    ASSERT_TRUE(ok);
    ASSERT_EQ(hit.object_index, 0u);

    bvh_destroy(&bvh);
}

TEST(bvh_raycast_allows_null_hit_output)
{
    /* R463: callers may only need the boolean query result. The PhysicsWorld
     * wrapper already permits NULL output pointers, so direct BVH queries
     * must not dereference a missing hit record after finding an object. */
    BVH bvh;
    bvh_init(&bvh, 1);
    BVHAABB aabb = { .min = vec3(4, -1, -1), .max = vec3(6, 1, 1) };
    bvh_build(&bvh, &aabb, 1);

    ASSERT_TRUE(bvh_raycast(&bvh, vec3(0, 0, 0), vec3(1, 0, 0),
                            10.0f, NULL));
    bvh_destroy(&bvh);
}

TEST(bvh_raycast_rejects_negative_max_dist_on_parallel_ray)
{
    /* Contract pin (repo-review wave): a negative or NaN max_dist can never
     * contain a hit — including the all-parallel (zero-direction) ray, whose
     * slab loop has no tmin/tmax comparison and relies on the leaf's
     * t < best_t filter to stay silent. The entry guard pins it explicitly. */
    BVH bvh;
    bvh_init(&bvh, 1);
    BVHAABB aabb = { .min = vec3(4, -1, -1), .max = vec3(6, 1, 1) };
    bvh_build(&bvh, &aabb, 1);

    /* Zero direction, origin inside the slab, negative cap. */
    ASSERT_FALSE(bvh_raycast(&bvh, vec3(5, 0, 0), vec3(0, 0, 0), -1.0f, NULL));
    /* Same rejection for a normal ray under a negative cap. */
    ASSERT_FALSE(bvh_raycast(&bvh, vec3(0, 0, 0), vec3(1, 0, 0), -1.0f, NULL));
    ASSERT_FALSE(bvh_raycast(&bvh, vec3(0, 0, 0), vec3(1, 0, 0),
                             (f32)NAN, NULL));
    /* Control: the same parallel ray with a valid cap still hits at t=0. */
    ASSERT_TRUE(bvh_raycast(&bvh, vec3(5, 0, 0), vec3(0, 0, 0), 100.0f, NULL));

    bvh_destroy(&bvh);
}

TEST(bvh_raycast_nonparallel_ray_z_slab_miss)
{
    /* simd.h SSE2 regression pin (found by Stage 4 scene editor Phase 2
     * Task 1 viewport picking): the SIMD slab reduction splatted lanes into
     * t_min/t_max IN PLACE, so the lane-1 splat overwrote lane 2 before it
     * was extracted and the z slab never constrained the result — a ray
     * with all three direction components non-zero whose x/y slabs overlap
     * but whose z slab is disjoint false-positive HIT (typically at t=0).
     * Only rays with NO near-parallel axis take the SIMD path, which is why
     * every axis-aligned ray test above never saw it. */
    BVH bvh;
    bvh_init(&bvh, 1);
    BVHAABB aabb = { .min = vec3(-0.5f, -0.5f, -5.5f),
                     .max = vec3( 0.5f,  0.5f, -4.5f) };
    bvh_build(&bvh, &aabb, 1);

    /* From (0,0,5): x/y slabs overlap at t in [-1.21, 0.91] but the z slab
     * is [13.18, 14.57] — a geometric miss. */
    Vec3 dir = vec3(-0.5547f, 0.416025f, -0.720577f);
    ASSERT_FALSE(bvh_raycast(&bvh, vec3(0, 0, 5), dir, 1000.0f, NULL));

    /* Control: a box placed on the same ray's path (its z=-5 crossing is
     * (-7.698, 5.775, -5)) DOES hit. */
    BVHAABB on_path = { .min = vec3(-8.2f, 5.3f, -5.5f),
                        .max = vec3(-7.2f, 6.3f, -4.5f) };
    bvh_build(&bvh, &on_path, 1);
    BVHRayHit hit;
    ASSERT_TRUE(bvh_raycast(&bvh, vec3(0, 0, 5), dir, 1000.0f, &hit));
    ASSERT_EQ(hit.object_index, 0u);
    ASSERT_TRUE(hit.t > 12.0f && hit.t < 16.0f);

    bvh_destroy(&bvh);
}

/* ----------------------------------------------------------------------- */
/*  Edge Cases                                                              */
/* ----------------------------------------------------------------------- */

TEST(physics_empty_world_raycast)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_step(pw, 0.001f);

    /* Raycast in empty world should not crash and return false */
    bool hit = physics_raycast(pw, vec3(0,0,0), vec3(1,0,0), 100.0f, NULL, NULL);
    ASSERT_TRUE(!hit);
    physics_world_destroy(pw);
}

TEST(physics_zero_velocity_body)
{
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0,0,0), vec3(1,1,1), 1.0f, false, 0);

    /* Body with zero velocity should not move without forces */
    Vec3 pos0 = pw->bodies[id.index].position;
    physics_step(pw, 1.0f/60.0f);
    Vec3 pos1 = pw->bodies[id.index].position;

    /* Position should change due to gravity */
    ASSERT_TRUE(pos1.e[1] < pos0.e[1]);
    physics_world_destroy(pw);
}

TEST(bvh_single_object)
{
    BVH bvh;
    bvh_init(&bvh, 1);

    BVHAABB aabbs[1];
    aabbs[0] = (BVHAABB){ .min = vec3(0,0,0), .max = vec3(1,1,1) };
    bvh_build(&bvh, aabbs, 1);
    ASSERT_TRUE(bvh.node_count > 0);

    /* Query should find the single object */
    u32 results[8];
    u32 found = bvh_query_aabb(&bvh, (BVHAABB){ .min = vec3(-1,-1,-1), .max = vec3(2,2,2) }, results, 8);
    ASSERT_EQ(found, 1u);

    bvh_destroy(&bvh);
}

TEST(physics_body_at_origin_raycast)
{
    PhysicsWorld *pw = physics_world_create(64);
    /* Body at exact origin */
    physics_body_create(pw, vec3(0,0,0), vec3(1,1,1), 1.0f, false, 0);
    physics_step(pw, 0.001f);

    PhysicsBodyHandle hit_body = {999, 1};
    f32 hit_t = -1.0f;
    bool hit = physics_raycast(pw, vec3(-5,0,0), vec3(1,0,0), 100.0f, &hit_body, &hit_t);
    ASSERT_TRUE(hit);
    ASSERT_EQ(hit_body.index, 0u);
    physics_world_destroy(pw);
}

TEST(physics_zero_length_raycast)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(5,0,0), vec3(1,1,1), 1.0f, false, 0);
    physics_step(pw, 0.001f);

    /* Zero-length raycast should not hit anything */
    bool hit = physics_raycast(pw, vec3(0,0,0), vec3(1,0,0), 0.0f, NULL, NULL);
    ASSERT_TRUE(!hit);
    physics_world_destroy(pw);
}

TEST(physics_very_large_mass)
{
    PhysicsWorld *pw = physics_world_create(64);
    /* Very large mass body */
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0,0,0), vec3(1,1,1), 1e10f, false, 0);
    ASSERT_EQ(id.index, 0u);

    /* Apply small impulse to very heavy body - should barely move */
    physics_body_apply_impulse(pw, id, vec3(1.0f, 0.0f, 0.0f));
    ASSERT_TRUE(fabsf(pw->bodies[id.index].velocity.e[0]) < 1e-6f);
    physics_world_destroy(pw);
}

TEST(bvh_empty_build)
{
    BVH bvh;
    bvh_init(&bvh, 0);

    /* Build with zero objects should not crash */
    bvh_build(&bvh, NULL, 0);
    /* node_count may be 0 or undefined - just verify no crash */
    ASSERT_TRUE(true);

    bvh_destroy(&bvh);
}

TEST(bvh_rejects_oversized_capacity)
{
    BVH bvh;
    bvh_init(&bvh, UINT32_MAX);

    ASSERT_TRUE(bvh.nodes == NULL);
    ASSERT_EQ(bvh.capacity, 0u);
    ASSERT_EQ(bvh.root, BVH_NULL);

    bvh_destroy(&bvh);
}

TEST(aabb_contained)
{
    /* One AABB fully contained within another */
    AABB outer = { .min = vec3(0,0,0), .max = vec3(10,10,10) };
    AABB inner = { .min = vec3(2,2,2), .max = vec3(8,8,8) };
    ASSERT_TRUE(aabb_overlap(outer, inner));
    ASSERT_TRUE(aabb_overlap(inner, outer));
}

/* ----------------------------------------------------------------------- */
/*  Round 6: shapes, narrowphase, CCD, contact callbacks                    */
/* ----------------------------------------------------------------------- */

TEST(aabb_from_sphere)
{
    RigidBody b = {0};
    b.shape = SHAPE_SPHERE;
    b.position = vec3(1, 2, 3);
    b.radius = 0.5f;
    AABB a = aabb_from_body(&b);
    ASSERT_FLOAT_EQ(a.min.e[0], 0.5f, 1e-4f);
    ASSERT_FLOAT_EQ(a.max.e[1], 2.5f, 1e-4f);
}

TEST(aabb_from_capsule)
{
    RigidBody b = {0};
    b.shape = SHAPE_CAPSULE;
    b.position = vec3(0, 0, 0);
    b.radius = 0.5f;
    b.half_height = 1.0f;
    AABB a = aabb_from_body(&b);
    /* Y extent = half_height + radius = 1.5 */
    ASSERT_FLOAT_EQ(a.min.e[1], -1.5f, 1e-4f);
    ASSERT_FLOAT_EQ(a.max.e[1],  1.5f, 1e-4f);
    ASSERT_FLOAT_EQ(a.max.e[0],  0.5f, 1e-4f);
}

TEST(collide_sphere_sphere_hit)
{
    RigidBody a = {0}, b = {0};
    a.shape = SHAPE_SPHERE; a.position = vec3(0,0,0); a.radius = 1.0f;
    b.shape = SHAPE_SPHERE; b.position = vec3(1.5f,0,0); b.radius = 1.0f;
    Contact c;
    ASSERT_TRUE(physics_collide(&a, &b, &c));
    ASSERT_FLOAT_EQ(c.depth, 0.5f, 1e-4f);
    ASSERT_TRUE(c.normal.e[0] > 0.9f);  /* normal from a -> b points +x */
}

TEST(collide_sphere_sphere_miss)
{
    RigidBody a = {0}, b = {0};
    a.shape = SHAPE_SPHERE; a.position = vec3(0,0,0); a.radius = 1.0f;
    b.shape = SHAPE_SPHERE; b.position = vec3(3.0f,0,0); b.radius = 1.0f;
    Contact c;
    ASSERT_FALSE(physics_collide(&a, &b, &c));
}

TEST(collide_capsule_capsule)
{
    /* Two parallel upright capsules side by side, overlapping. */
    RigidBody a = {0}, b = {0};
    a.shape = SHAPE_CAPSULE; a.position = vec3(0,0,0);  a.radius = 0.5f; a.half_height = 1.0f;
    b.shape = SHAPE_CAPSULE; b.position = vec3(0.6f,0,0); b.radius = 0.5f; b.half_height = 1.0f;
    Contact c;
    ASSERT_TRUE(physics_collide(&a, &b, &c));
    ASSERT_TRUE(c.depth > 0.0f);
    ASSERT_TRUE(c.normal.e[0] > 0.9f);
}

TEST(collide_capsule_on_box_floor)
{
    /* Capsule resting just above a box top: outside-face contact, normal down. */
    RigidBody cap = {0};
    cap.shape = SHAPE_CAPSULE; cap.position = vec3(0, 0.8f, 0); cap.radius = 0.5f; cap.half_height = 0.5f;
    /* segment bottom centre = 0.8 - 0.5 = 0.3; box top at 0 -> dist 0.3 < r */
    RigidBody box = {0};
    box.shape = SHAPE_BOX; box.position = vec3(0, -0.5f, 0); box.half_extent = vec3(5, 0.5f, 5);
    Contact c;
    ASSERT_TRUE(physics_collide(&cap, &box, &c));
    ASSERT_TRUE(c.normal.e[1] < -0.5f);  /* capsule(above) -> box(below) = down */
    ASSERT_FLOAT_EQ(c.depth, 0.2f, 1e-3f);
}

TEST(collide_sphere_box_swapped_normal)
{
    /* Verify normal sign is correct regardless of argument order. */
    RigidBody sph = {0};
    sph.shape = SHAPE_SPHERE; sph.position = vec3(0, 0.3f, 0); sph.radius = 0.5f;
    RigidBody box = {0};
    box.shape = SHAPE_BOX; box.position = vec3(0, -0.5f, 0); box.half_extent = vec3(5, 0.5f, 5);

    Contact c1, c2;
    ASSERT_TRUE(physics_collide(&sph, &box, &c1));  /* sphere -> box: down */
    ASSERT_TRUE(c1.normal.e[1] < -0.5f);
    ASSERT_TRUE(physics_collide(&box, &sph, &c2));  /* box -> sphere: up */
    ASSERT_TRUE(c2.normal.e[1] > 0.5f);
}

static int  g_contact_hits = 0;
static void test_on_contact(const Contact *c, void *user) {
    (void)c; (void)user;
    g_contact_hits++;
}

TEST(contact_callback_fires)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_set_contact_callback(pw, test_on_contact, NULL);
    physics_body_create(pw, vec3(0, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    physics_body_create(pw, vec3(0.5f, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    g_contact_hits = 0;
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(g_contact_hits > 0);
    physics_world_destroy(pw);
}

TEST(static_static_pair_no_contact)
{
    /* R427: static-static pairs must be skipped entirely — parked (deleted)
     * bodies all overlap at the park position, so k parked bodies otherwise
     * cost O(k^2) narrowphase per step and fire spurious contacts. */
    PhysicsWorld *pw = physics_world_create(64);
    physics_set_contact_callback(pw, test_on_contact, NULL);
    /* Two overlapping static boxes — would collide if not skipped. */
    physics_body_create(pw, vec3(0, 0, 0), vec3(1,1,1), 0.0f, true, 0);
    physics_body_create(pw, vec3(0.5f, 0, 0), vec3(1,1,1), 0.0f, true, 0);
    g_contact_hits = 0;
    physics_step(pw, 1.0f/60.0f);
    ASSERT_EQ(g_contact_hits, 0);
    ASSERT_EQ(pw->collision_count, 0u);
    /* A dynamic body overlapping a static one still produces a contact. */
    physics_body_create(pw, vec3(0.25f, 0, 0), vec3(1,1,1), 1.0f, false, 0);
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(g_contact_hits > 0);
    physics_world_destroy(pw);
}

static u32 g_pair_a = 0, g_pair_b = 0, g_pair_hits = 0;
static void test_on_contact_pair(const Contact *c, void *user) {
    (void)user;
    if ((c->body_a == g_pair_a && c->body_b == g_pair_b) ||
        (c->body_a == g_pair_b && c->body_b == g_pair_a))
        g_pair_hits++;
}

TEST(contact_shove_resets_rest_frames)
{
    /* R432: resolve_contact moved a resting body's position without clearing
     * rest_frames, and both BVH-refit passes skip rest_frames > 2 — a resting
     * body shoved below the 0.0025 rest threshold kept its stale BVH AABB
     * indefinitely, so broadphase missed pairs at the new position. The shove
     * must reset rest_frames so the refit tracks the new spot. */
    PhysicsWorld *pw = physics_world_create(8);
    physics_set_contact_callback(pw, test_on_contact_pair, NULL);

    /* A: dynamic, no gravity, starts at rest away from everything. */
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    /* B: static shover, parked far away until the shove. */
    PhysicsBodyHandle b = physics_body_create(pw, vec3(50, 0, 0), vec3(0.5f, 0.5f, 0.5f), 0.0f, true, 0);
    /* C: dynamic probe, no gravity, parked far away. */
    PhysicsBodyHandle c = physics_body_create(pw, vec3(60, 0, 0), vec3(0.25f, 0.25f, 0.25f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[c.index].acceleration = vec3(0, 0, 0);

    /* Let A (and C) settle into deep rest: rest_frames > 2. */
    for (int i = 0; i < 4; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[a.index].rest_frames > 2);

    /* Shove: teleport static B into A (overlap depth 0.4) and rebuild so B's
     * own AABB is current. The contact position-corrects A out of the way. */
    pw->bodies[b.index].position = vec3(0.6f, 0, 0);
    pw->bvh_dirty = true;
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[a.index].position.e[0] < -0.1f);  /* actually moved */
    ASSERT_EQ(pw->bodies[a.index].rest_frames, 0u);           /* the R432 fix */

    /* Probe at A's NEW position: C's box [-1.05,-0.55] overlaps A's new box
     * [-0.9,0.1] but not A's stale box [-0.5,0.5] — the pair is only detected
     * if the refit pass tracked A to its new spot. */
    pw->bodies[c.index].position = vec3(-0.8f, 0, 0);
    pw->bodies[c.index].velocity = vec3(0, 0, 0);
    pw->bodies[c.index].rest_frames = 0; /* teleported: let the refit track C */
    g_pair_a = a.index; g_pair_b = c.index; g_pair_hits = 0;
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(g_pair_hits > 0);

    physics_world_destroy(pw);
}

TEST(ccd_prevents_tunnel)
{
    PhysicsWorld *pw = physics_world_create(64);
    /* Thin static wall at x=5 (left face x=4.9). */
    physics_body_create(pw, vec3(5, 0, 0), vec3(0.1f, 5, 5), 0.0f, true, 0);
    /* Fast sphere headed straight at it with CCD on. */
    PhysicsBodyHandle id = physics_body_create_sphere(pw, vec3(0, 0, 0), 0.5f, 1.0f, false, 0);
    physics_body_set_ccd(pw, id, true);
    pw->bodies[id.index].velocity = vec3(1000, 0, 0);

    physics_step(pw, 0.1f); /* would advance ~98 units without CCD */
    /* CCD must stop the body before passing through the wall. */
    ASSERT_TRUE(pw->bodies[id.index].position.e[0] < 5.0f);
    physics_world_destroy(pw);
}

TEST(no_ccd_tunnels)
{
    PhysicsWorld *pw = physics_world_create(64);
    physics_body_create(pw, vec3(5, 0, 0), vec3(0.1f, 5, 5), 0.0f, true, 0);
    PhysicsBodyHandle id = physics_body_create_sphere(pw, vec3(0, 0, 0), 0.5f, 1.0f, false, 0);
    /* CCD disabled (default): single big step tunnels through the thin wall. */
    pw->bodies[id.index].velocity = vec3(1000, 0, 0);
    physics_step(pw, 0.1f);
    ASSERT_TRUE(pw->bodies[id.index].position.e[0] > 5.0f);
    physics_world_destroy(pw);
}

TEST(ccd_capsule_axis_no_tunnel)
{
    /* R277: CCD sweeps the body as a sphere of body_bound_radius. A capsule's
     * farthest point from its center is the cap tip at half_height + radius, so
     * the pre-R277 bound (radius only) under-expanded the swept volume and let a
     * fast capsule tunnel along its own axis. */
    PhysicsWorld *pw = physics_world_create(64);
    /* Thin horizontal static ceiling spanning y in [9.9, 10.1]. */
    physics_body_create(pw, vec3(0, 10, 0), vec3(5, 0.1f, 5), 0.0f, true, 0);
    /* Upright capsule: half_height 1.0, radius 0.5 -> cap tip 1.5 above center. */
    PhysicsBodyHandle id = physics_body_create_capsule(pw, vec3(0, 0, 0), 0.5f, 1.0f, 1.0f, false, 0);
    physics_body_set_ccd(pw, id, true);
    pw->bodies[id.index].velocity = vec3(0, 1000, 0); /* ~100 units up in one step */

    physics_step(pw, 0.1f);

    /* Cap tip must stay below the ceiling. With the old radius-only bound the
     * center stopped at ~9.3 and the tip reached ~10.8 (through the ceiling);
     * with half_height+radius it stops at ~8.3 and the tip rests near 9.8. */
    f32 tip = pw->bodies[id.index].position.e[1] + 1.0f + 0.5f;
    ASSERT_TRUE(tip < 10.0f);
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */
/*  R435: dynamic-vs-dynamic CCD + distance constraints                     */
/* ----------------------------------------------------------------------- */

TEST(ccd_dynamic_no_tunnel)
{
    /* R435: CCD must also protect against DYNAMIC bodies. Mirrors
     * ccd_prevents_tunnel with the static wall replaced by a free (currently
     * stationary) dynamic thin box. */
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle wall = physics_body_create(pw, vec3(5, 0, 0), vec3(0.1f, 5, 5), 1.0f, false, 0);
    pw->bodies[wall.index].acceleration = vec3(0, 0, 0);
    PhysicsBodyHandle id = physics_body_create_sphere(pw, vec3(0, 0, 0), 0.5f, 1.0f, false, 0);
    pw->bodies[id.index].acceleration = vec3(0, 0, 0);
    physics_body_set_ccd(pw, id, true);
    pw->bodies[id.index].velocity = vec3(1000, 0, 0);

    physics_step(pw, 0.1f); /* would advance ~98 units without CCD */
    ASSERT_TRUE(pw->bodies[id.index].position.e[0] < 5.0f);
    physics_world_destroy(pw);
}

TEST(ccd_dynamic_head_on_no_tunnel)
{
    /* R435: two fast dynamics that would swap positions (tunnel) in one step.
     * The conservative swept-volume expansion of the opponent must catch the
     * crossing even though the mover starts INSIDE the opponent's swept AABB
     * (handled as a t=0 touch: the mover holds position this frame). */
    PhysicsWorld *pw = physics_world_create(64);
    PhysicsBodyHandle a = physics_body_create_sphere(pw, vec3(-10, 0, 0), 0.5f, 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create_sphere(pw, vec3(10, 0, 0), 0.5f, 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    physics_body_set_ccd(pw, a, true);
    pw->bodies[a.index].velocity = vec3(200, 0, 0);
    pw->bodies[b.index].velocity = vec3(-200, 0, 0);

    physics_step(pw, 0.1f); /* without CCD they swap: a -> ~9.6, b -> ~-9.6 */
    ASSERT_TRUE(pw->bodies[a.index].position.e[0] < 5.0f);
    physics_world_destroy(pw);
}

TEST(constraint_distance_pulls_to_rest)
{
    /* R435: two free bodies pulled apart are position-projected back to the
     * constraint's rest length (split by inverse mass). */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));
    ASSERT_EQ(physics_constraint_count(pw), 1u);

    /* Pull apart to distance 10. */
    pw->bodies[b.index].position = vec3(10, 0, 0);
    physics_step(pw, 1.0f / 60.0f);

    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    ASSERT_FLOAT_EQ(vec3_len(d), 2.0f, 0.05f);
    physics_world_destroy(pw);
}

TEST(constraint_static_end_stays_put)
{
    /* R435: with one static end (inv_mass 0) only the free end moves. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 0.0f, true, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));

    pw->bodies[b.index].position = vec3(10, 0, 0);
    physics_step(pw, 1.0f / 60.0f);

    ASSERT_FLOAT_EQ(pw->bodies[a.index].position.e[0], 0.0f, 1e-6f);
    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    ASSERT_FLOAT_EQ(vec3_len(d), 2.0f, 0.05f);
    physics_world_destroy(pw);
}

TEST(constraint_remove_disables)
{
    /* R435: a removed constraint no longer projects. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));
    ASSERT_EQ(physics_constraint_count(pw), 1u);
    physics_constraint_remove(pw, c);
    ASSERT_EQ(physics_constraint_count(pw), 0u);

    pw->bodies[b.index].position = vec3(10, 0, 0);
    physics_step(pw, 1.0f / 60.0f);

    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    ASSERT_TRUE(vec3_len(d) > 9.5f);
    physics_world_destroy(pw);
}

TEST(constraint_full_returns_invalid)
{
    /* R435/R352: the fixed array holds PHYSICS_MAX_CONSTRAINTS; the next add
     * must fail with UINT32_MAX (not a plausible-looking valid id). */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    for (int i = 0; i < PHYSICS_MAX_CONSTRAINTS; i++) {
        ASSERT_TRUE(physics_constraint_handle_is_valid(physics_constraint_add_distance(pw, a, b, 1.0f)));
    }
    ASSERT_FALSE(physics_constraint_handle_is_valid(physics_constraint_add_distance(pw, a, b, 1.0f)));
    ASSERT_EQ(physics_constraint_count(pw), (u32)PHYSICS_MAX_CONSTRAINTS);
    physics_world_destroy(pw);
}

TEST(constraint_invalid_body_rejected)
{
    /* R435: out-of-range body ids are rejected with UINT32_MAX and consume
     * no slot. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_distance(pw, a, (PhysicsBodyHandle){999u, 1u}, 1.0f)));
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_distance(pw, (PhysicsBodyHandle){999u, 1u}, a, 1.0f)));
    ASSERT_EQ(physics_constraint_count(pw), 0u);
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */
/*  R440: distance-constraint velocity-level solve                          */
/* ----------------------------------------------------------------------- */

TEST(constraint_velocity_removes_separating_speed)
{
    /* R440: after the constraint pulls two bodies taut, their relative
     * velocity ALONG the constraint axis must be eliminated — position
     * projection alone leaves it intact (R435 leftover drift/jitter). */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));

    /* Separating along the axis (a -> -x, b -> +x). */
    pw->bodies[a.index].velocity = vec3(-5, 0, 0);
    pw->bodies[b.index].velocity = vec3(5, 0, 0);
    physics_step(pw, 1.0f / 60.0f);

    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    f32 len = vec3_len(d);
    ASSERT_TRUE(len > 1e-6f);
    Vec3 n = vec3_scale(d, 1.0f / len);
    Vec3 dv = vec3_sub(pw->bodies[b.index].velocity, pw->bodies[a.index].velocity);
    ASSERT_FLOAT_EQ(vec3_dot(dv, n), 0.0f, 1e-3f);
    physics_world_destroy(pw);
}

TEST(constraint_velocity_allows_perp_motion)
{
    /* R440: velocity PERPENDICULAR to the constraint axis is unconstrained —
     * the solve must not damp swinging/tangential motion. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));

    /* Purely perpendicular velocity on b; the pair starts exactly at rest
     * length so no axial impulse is needed at t=0. */
    pw->bodies[b.index].velocity = vec3(0, 3, 0);
    physics_step(pw, 1.0f / 60.0f);

    /* Integration applies the global 0.98 damping; the constraint solve must
     * leave the tangential component alone (any coupling through the axis
     * tilted by this step's swing is second-order, < 1e-3 here). */
    ASSERT_FLOAT_EQ(pw->bodies[b.index].velocity.e[1], 3.0f * 0.98f, 2e-3f);
    /* The swing stretches the rod slightly during integration; the velocity
     * pass removes exactly the axial relative velocity that creates — and
     * must not remove more. */
    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    f32 len = vec3_len(d);
    ASSERT_TRUE(len > 1e-6f);
    Vec3 n = vec3_scale(d, 1.0f / len);
    Vec3 dv = vec3_sub(pw->bodies[b.index].velocity, pw->bodies[a.index].velocity);
    ASSERT_FLOAT_EQ(vec3_dot(dv, n), 0.0f, 1e-3f);
    physics_world_destroy(pw);
}

TEST(constraint_velocity_static_anchor)
{
    /* R440: with a static anchor (inv_mass 0) the free end's axial velocity
     * is zeroed while its tangential velocity survives. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 0.0f, true, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));

    pw->bodies[b.index].velocity = vec3(4, 2, 0); /* axial + tangential */
    physics_step(pw, 1.0f / 60.0f);

    /* Axis stays ~+x (position projection pulls b back to rest length). */
    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    f32 len = vec3_len(d);
    ASSERT_TRUE(len > 1e-6f);
    Vec3 n = vec3_scale(d, 1.0f / len);
    /* Free end's axial velocity is fully absorbed (anchor has inv_mass 0). */
    ASSERT_FLOAT_EQ(vec3_dot(pw->bodies[b.index].velocity, n), 0.0f, 1e-3f);
    /* Tangential velocity survives. The impulse acts along the axis tilted
     * by this step's motion, so a second-order fraction
     * (~v_axial * v_tan * dt / len ~= 0.067) of vy is legitimately removed;
     * the bound below is loose on purpose, the point is "not damped out". */
    ASSERT_FLOAT_EQ(pw->bodies[b.index].velocity.e[1], 2.0f * 0.98f, 0.1f);
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */
/*  R443: ball (point-to-point) joints — offset anchors + 3-axis solve      */
/* ----------------------------------------------------------------------- */

TEST(constraint_ball_anchors_coincide)
{
    /* R443: a ball joint pulls the two ANCHORS (centroid + offset) to
     * coincidence — the centroids themselves stay apart by the offset
     * difference, which is what distinguishes a ball joint from a
     * rest_length=0 distance constraint. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(5, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_ball(pw, a, b, vec3(1, 0, 0), vec3(-1, 0, 0));
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));
    ASSERT_EQ(physics_constraint_count(pw), 1u);

    physics_step(pw, 1.0f / 60.0f);

    Vec3 pa = vec3_add(pw->bodies[a.index].position, vec3(1, 0, 0));
    Vec3 pb = vec3_add(pw->bodies[b.index].position, vec3(-1, 0, 0));
    ASSERT_FLOAT_EQ(vec3_len(vec3_sub(pb, pa)), 0.0f, 1e-3f);
    /* Centroids are NOT coincident: the offset difference (2 along x) is
     * preserved exactly. A centroid-to-centroid projection would fail this. */
    Vec3 d = vec3_sub(pw->bodies[b.index].position, pw->bodies[a.index].position);
    ASSERT_FLOAT_EQ(d.e[0], 2.0f, 0.05f);
    ASSERT_FLOAT_EQ(d.e[1], 0.0f, 1e-3f);
    ASSERT_FLOAT_EQ(d.e[2], 0.0f, 1e-3f);
    physics_world_destroy(pw);
}

TEST(constraint_ball_static_end_stays_put)
{
    /* R443: with one static end (inv_mass 0) only the free body's centroid
     * moves, until its anchor coincides with the static anchor. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 0.0f, true, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(5, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_ball(pw, a, b, vec3(1, 0, 0), vec3(-1, 0, 0));
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));

    physics_step(pw, 1.0f / 60.0f);

    ASSERT_FLOAT_EQ(pw->bodies[a.index].position.e[0], 0.0f, 1e-6f);
    /* Free centroid ends at (2,0,0) so both anchors sit at world (1,0,0). */
    Vec3 pa = vec3_add(pw->bodies[a.index].position, vec3(1, 0, 0));
    Vec3 pb = vec3_add(pw->bodies[b.index].position, vec3(-1, 0, 0));
    ASSERT_FLOAT_EQ(vec3_len(vec3_sub(pb, pa)), 0.0f, 1e-3f);
    ASSERT_FLOAT_EQ(pw->bodies[b.index].position.e[0], 2.0f, 0.05f);
    physics_world_destroy(pw);
}

TEST(constraint_ball_velocity_full_vector)
{
    /* R443: a ball joint constrains ALL 3 axes (point coincidence), unlike
     * the 1-axis distance constraint — a velocity PERPENDICULAR to the body
     * axis (which constraint_velocity_allows_perp_motion proves a distance
     * constraint leaves untouched) must be fully eliminated here. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_ball(pw, a, b, vec3(0, 0, 0), vec3(0, 0, 0));
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));

    pw->bodies[b.index].velocity = vec3(0, 3, 0); /* perpendicular to the +x axis */
    physics_step(pw, 1.0f / 60.0f);

    Vec3 dv = vec3_sub(pw->bodies[b.index].velocity, pw->bodies[a.index].velocity);
    ASSERT_FLOAT_EQ(vec3_len(dv), 0.0f, 1e-3f);
    physics_world_destroy(pw);
}

TEST(constraint_ball_invalid_rejected)
{
    /* R443: same R435/R352 conventions — out-of-range ids, self-constraint
     * and NaN anchor components are rejected with UINT32_MAX and consume no
     * slot. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 0, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_ball(pw, a, (PhysicsBodyHandle){999u, 1u}, vec3(0, 0, 0), vec3(0, 0, 0))));
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_ball(pw, (PhysicsBodyHandle){999u, 1u}, a, vec3(0, 0, 0), vec3(0, 0, 0))));
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_ball(pw, a, a, vec3(0, 0, 0), vec3(0, 0, 0))));
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_ball(pw, a, b, vec3(NAN, 0, 0), vec3(0, 0, 0))));
    ASSERT_FALSE(physics_constraint_handle_is_valid(
        physics_constraint_add_ball(pw, a, b, vec3(0, 0, 0), vec3(0, NAN, 0))));
    ASSERT_EQ(physics_constraint_count(pw), 0u);
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */
/*  Repo-review: capsule-vs-box skewer MTV (whole-capsule SAT)              */
/* ----------------------------------------------------------------------- */

/* Capsule axis pierces a thin slab with the capsule centre ABOVE the slab
 * mid-plane: the MTV must eject the capsule UP onto the slab (nearest side)
 * with the exact whole-capsule depth, and applying it must fully separate.
 * The old single-point sphere_vs_box exit faced the wrong side (tie -> down)
 * and under-separated (depth = point-exit + r). */
TEST(collide_capsule_box_skewer_ejects_up_full_separation)
{
    RigidBody cap = {0};
    cap.shape = SHAPE_CAPSULE; cap.position = vec3(0, 0.35f, 0);
    cap.radius = 0.3f; cap.half_height = 0.6f;   /* spans y in [-0.55, 1.25] */
    RigidBody box = {0};
    box.shape = SHAPE_BOX; box.position = vec3(0, 0, 0);
    box.half_extent = vec3(5, 0.5f, 5);          /* slab y in [-0.5, 0.5] */

    Contact c;
    ASSERT_TRUE(physics_collide(&cap, &box, &c));
    /* Capsule ejected UP: the capsule->box normal points DOWN. */
    ASSERT_TRUE(c.normal.e[1] < -0.9f);
    /* Exact depth: slab top (0.5) - capsule bottom (-0.55) = 1.05. */
    ASSERT_FLOAT_EQ(c.depth, 1.05f, 1e-3f);

    /* Full separation: after the MTV (plus slack), no contact remains. */
    cap.position = vec3_sub(cap.position, vec3_scale(c.normal, c.depth + 1e-4f));
    ASSERT_FALSE(physics_collide(&cap, &box, &c));
}

/* Same skewer with the capsule centre BELOW the mid-plane: the geometric MTV
 * ejects DOWN through the nearer face and still fully separates — the old
 * code left up to a full radius of residual overlap (worst 0.99997 at r=1.0). */
TEST(collide_capsule_box_skewer_below_midplane_full_separation)
{
    RigidBody cap = {0};
    cap.shape = SHAPE_CAPSULE; cap.position = vec3(0, -0.1f, 0);
    cap.radius = 0.3f; cap.half_height = 0.6f;   /* spans y in [-1.0, 0.8] */
    RigidBody box = {0};
    box.shape = SHAPE_BOX; box.position = vec3(0, 0, 0);
    box.half_extent = vec3(5, 0.5f, 5);

    Contact c;
    ASSERT_TRUE(physics_collide(&cap, &box, &c));
    /* Down exit (1.3) beats up exit (1.5): capsule->box normal points UP. */
    ASSERT_TRUE(c.normal.e[1] > 0.9f);
    /* Exact depth: capsule top (0.8) - slab bottom (-0.5) = 1.3. */
    ASSERT_FLOAT_EQ(c.depth, 1.3f, 1e-3f);

    cap.position = vec3_sub(cap.position, vec3_scale(c.normal, c.depth + 1e-4f));
    ASSERT_FALSE(physics_collide(&cap, &box, &c));
}

/* ----------------------------------------------------------------------- */
/*  Repo-review: rest_frames = slow AND stationary (frozen-BVH creep)       */
/* ----------------------------------------------------------------------- */

TEST(slow_creep_body_keeps_bvh_refit)
{
    /* A body creeping at 0.04 m/s (below the 0.05 m/s rest threshold) kept
     * accumulating rest_frames while still moving every frame; both refit
     * passes skip rest_frames > 2, so its BVH leaf froze at the spawn spot
     * and the body ghosted through the wall (verified 2.35 m drift in 60 s).
     * Rest must require a bit-unchanged position, so the leaf tracks. */
    PhysicsWorld *pw = physics_world_create(8);
    physics_set_contact_callback(pw, test_on_contact_pair, NULL);

    /* Static wall ahead: spans x in [0.6, 0.8]. */
    PhysicsBodyHandle w = physics_body_create(pw, vec3(0.7f, 0, 0), vec3(0.1f, 5, 5), 0.0f, true, 0);
    /* Slow-creeping dynamic body: speed 0.04 m/s < 0.05 rest threshold. */
    PhysicsBodyHandle b = physics_body_create(pw, vec3(0, 0, 0), vec3(0.25f, 0.25f, 0.25f), 1.0f, false, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    g_pair_a = w.index; g_pair_b = b.index; g_pair_hits = 0;

    const f32 dt = 1.0f / 60.0f;
    u32 max_rest = 0;
    for (int i = 0; i < 1500; i++) {
        pw->bodies[b.index].velocity = vec3(0.04f, 0, 0); /* sustained creep */
        physics_step(pw, dt);
        if (pw->bodies[b.index].rest_frames > max_rest) max_rest = pw->bodies[b.index].rest_frames;
    }

    /* The body moved every frame, so it must never reach deep rest. */
    ASSERT_TRUE(max_rest <= 2);
    /* ... so the wall contact still fires and the body does not ghost through
     * (old code: leaf frozen near x=0, no pair, body sailed to x ~ 1.0). */
    ASSERT_TRUE(g_pair_hits > 0);
    ASSERT_TRUE(pw->bodies[b.index].position.e[0] < 0.6f);
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */
/*  Repo-review: raycast robustness (parallel slabs, NaN, lazy BVH, NULL)   */
/* ----------------------------------------------------------------------- */

TEST(bvh_raycast_parallel_origin_outside_slab_misses)
{
    BVH bvh;
    bvh_init(&bvh, 1);
    BVHAABB aabb = { .min = vec3(200, 0, -1), .max = vec3(300, 1, 1) };
    bvh_build(&bvh, &aabb, 1);

    /* Ray parallel to Y/Z with the origin 1e-9 BELOW the y slab: a true miss,
     * but the old ±1e8 fake inv_dir stretched the y slab to t in [0.1, 1e8],
     * admitting a phantom hit at t=200 (origin within ~max_t*1e-8 outside). */
    ASSERT_TRUE(!bvh_raycast(&bvh, vec3(0, -1e-9f, 0), vec3(1, 0, 0), 1000.0f, NULL));

    /* Control: origin inside the y/z slabs hits at t=200. */
    BVHRayHit hit;
    ASSERT_TRUE(bvh_raycast(&bvh, vec3(0, 0.5f, 0), vec3(1, 0, 0), 1000.0f, &hit));
    ASSERT_FLOAT_EQ(hit.t, 200.0f, 0.01f);
    bvh_destroy(&bvh);
}

TEST(raycast_rejects_nan_inputs)
{
    PhysicsWorld *pw = physics_world_create(4);
    physics_body_create(pw, vec3(5, 0, 0), vec3(1, 1, 1), 1.0f, false, 0);
    physics_step(pw, 0.001f);

    /* NaN origin/dir used to pass every slab comparison -> phantom hit t=0. */
    ASSERT_TRUE(!physics_raycast(pw, vec3(NAN, 0, 0), vec3(1, 0, 0), 100.0f, NULL, NULL));
    ASSERT_TRUE(!physics_raycast(pw, vec3(0, 0, 0), vec3(1, NAN, 0), 100.0f, NULL, NULL));
    ASSERT_TRUE(!bvh_raycast(&pw->bvh, vec3(0, NAN, 0), vec3(1, 0, 0), 100.0f, NULL));
    /* Sane query still hits. */
    ASSERT_TRUE(physics_raycast(pw, vec3(0, 0, 0), vec3(1, 0, 0), 100.0f, NULL, NULL));
    physics_world_destroy(pw);
}

TEST(raycast_hit_before_first_step)
{
    /* The BVH only built on physics_step, so a query issued before the first
     * step silently missed every body. physics_raycast builds it lazily. */
    PhysicsWorld *pw = physics_world_create(4);
    physics_body_create(pw, vec3(5, 0, 0), vec3(1, 1, 1), 0.0f, true, 0);

    PhysicsBodyHandle hit_body = {999, 1};
    f32 hit_t = -1.0f;
    ASSERT_TRUE(physics_raycast(pw, vec3(0, 0, 0), vec3(1, 0, 0), 100.0f, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, 0u);
    ASSERT_FLOAT_EQ(hit_t, 4.0f, 0.01f);
    physics_world_destroy(pw);
}

TEST(null_world_api_guards)
{
    /* Older APIs crashed on a NULL world; newer ones already guarded. */
    physics_world_destroy(NULL);
    physics_step(NULL, 1.0f / 60.0f);
    ASSERT_TRUE(!physics_raycast(NULL, vec3(0, 0, 0), vec3(1, 0, 0), 1.0f, NULL, NULL));
    physics_body_apply_impulse(NULL, PHYSICS_BODY_HANDLE_INVALID, vec3(1, 0, 0));
    physics_body_set_ccd(NULL, PHYSICS_BODY_HANDLE_INVALID, true);
    ASSERT_FALSE(physics_body_handle_is_valid(
        physics_body_create(NULL, vec3(0, 0, 0), vec3(1, 1, 1), 1.0f, false, 0)));
    ASSERT_FALSE(physics_body_handle_is_valid(
        physics_body_create_sphere(NULL, vec3(0, 0, 0), 1.0f, 1.0f, false, 0)));
    ASSERT_FALSE(physics_body_handle_is_valid(
        physics_body_create_capsule(NULL, vec3(0, 0, 0), 0.5f, 1.0f, 1.0f, false, 0)));
}

/* ----------------------------------------------------------------------- */
/*  Repo-review: shape parameter validation at creation                     */
/* ----------------------------------------------------------------------- */

TEST(body_create_clamps_nonpositive_extents)
{
    /* Negative finite extents are clamped to avoid inverted AABBs. */
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(0, 0, 0), vec3(-2, 1, -3), 1.0f, false, 0);
    ASSERT_TRUE(physics_body_handle_is_valid(b));
    ASSERT_TRUE(pw->bodies[b.index].half_extent.e[0] == 0.0f);
    ASSERT_TRUE(pw->bodies[b.index].half_extent.e[2] == 0.0f);
    AABB a = aabb_from_body(&pw->bodies[b.index]);
    for (int i = 0; i < 3; i++) ASSERT_TRUE(a.min.e[i] <= a.max.e[i]);

    PhysicsBodyHandle s = physics_body_create_sphere(pw, vec3(0, 0, 0), -1.0f, 1.0f, false, 0);
    ASSERT_TRUE(physics_body_handle_is_valid(s));
    ASSERT_TRUE(pw->bodies[s.index].radius == 0.0f);
    ASSERT_TRUE(pw->bodies[s.index].shape == SHAPE_SPHERE);

    PhysicsBodyHandle c = physics_body_create_capsule(pw, vec3(0, 0, 0), -0.5f, -2.0f, 1.0f, false, 0);
    ASSERT_TRUE(physics_body_handle_is_valid(c));
    ASSERT_TRUE(pw->bodies[c.index].radius == 0.0f);
    ASSERT_TRUE(pw->bodies[c.index].half_height == 0.0f);
    physics_world_destroy(pw);
}

TEST(body_sleeps_and_impulse_wakes) {
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(0, 2, 0), vec3(0, 0, 0), 1, false, 0);
    pw->bodies[id.index].acceleration = vec3(0, 0, 0);
    PhysicsPose pose;
    pose.orientation = QUAT_IDENTITY;
    pose.angular_velocity = vec3(0, 0, 0);
    pose.inertia_diag = vec3(1, 1, 1);
    physics_body_set_pose(pw, id, &pose);
    for (int i = 0; i < 60; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[id.index].sleeping);
    Vec3 asleep = pw->bodies[id.index].position;
    for (int i = 0; i < 4; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_FLOAT_EQ(pw->bodies[id.index].position.e[1], asleep.e[1], 1e-6f);

    physics_body_apply_impulse(pw, id, vec3(1, 0, 0));
    ASSERT_FALSE(pw->bodies[id.index].sleeping);
    ASSERT_FLOAT_EQ(pw->bodies[id.index].velocity.e[0], 1.0f, 1e-6f);
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[id.index].position.e[0] > asleep.e[0]);
    physics_world_destroy(pw);
}

TEST(body_wake_entry_points_clear_sleep) {
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle explicit_id = physics_body_create(pw, vec3(0, 2, 0), vec3(0, 0, 0), 1, false, 0);
    PhysicsBodyHandle posed = physics_body_create(pw, vec3(4, 2, 0), vec3(0, 0, 0), 1, false, 0);
    PhysicsBodyHandle pushed = physics_body_create(pw, vec3(8, 2, 0), vec3(0, 0, 0), 1, false, 0);
    PhysicsBodyHandle support = physics_body_create(pw, vec3(12, 2, 0), vec3(1, 1, 1), 0, true, 0);
    PhysicsBodyHandle ids[3] = { explicit_id, posed, pushed };
    for (int i = 0; i < 3; i++) pw->bodies[ids[i].index].acceleration = vec3(0, 0, 0);
    for (int frame = 0; frame < 60; frame++) physics_step(pw, 1.0f / 60.0f);
    for (int i = 0; i < 3; i++) ASSERT_TRUE(pw->bodies[ids[i].index].sleeping);

    pw->bodies[explicit_id.index].velocity = vec3(1, 0, 0);
    physics_body_wake(pw, explicit_id);
    ASSERT_FALSE(pw->bodies[explicit_id.index].sleeping);
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[explicit_id.index].position.e[0] > 0.0f);

    PhysicsPose pose;
    pose.orientation = QUAT_IDENTITY;
    pose.angular_velocity = vec3(0, 0, 0);
    pose.inertia_diag = vec3(1, 1, 1);
    physics_body_set_pose(pw, posed, &pose);
    ASSERT_FALSE(pw->bodies[posed.index].sleeping);
    physics_push_body(pw, pushed, vec3(1, 0, 0), 0.5f);
    ASSERT_FALSE(pw->bodies[pushed.index].sleeping);
    ASSERT_FLOAT_EQ(pw->bodies[pushed.index].position.e[0], 8.5f, 1e-6f);

    pw->bodies[pushed.index].velocity = vec3(0, 0, 0);
    for (int frame = 0; frame < 60; frame++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[pushed.index].sleeping);
    physics_body_park(pw, support);
    ASSERT_FALSE(pw->bodies[pushed.index].sleeping);
    physics_world_destroy(pw);
}

TEST(constraint_remove_wakes_supported_body) {
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 3, 0), vec3(0, 0, 0), 0, true, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 3, 0), vec3(0, 0, 0), 1, false, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    PhysicsConstraintHandle c = physics_constraint_add_distance(pw, a, b, 2.0f);
    ASSERT_TRUE(physics_constraint_handle_is_valid(c));
    for (int i = 0; i < 60; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[b.index].sleeping);
    pw->bodies[b.index].acceleration = vec3(0, -9.81f, 0);
    f32 before = pw->bodies[b.index].position.e[1];
    physics_constraint_remove(pw, c);
    ASSERT_FALSE(pw->bodies[b.index].sleeping);
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[b.index].position.e[1] < before);
    physics_world_destroy(pw);
}

TEST(ground_contact_allows_sleep_and_moving_contact_wakes) {
    PhysicsWorld *pw = physics_world_create(8);
    physics_body_create(pw, vec3(0, -0.5f, 0), vec3(20, 0.5f, 20), 0, true, 0);
    PhysicsBodyHandle box = physics_body_create(pw, vec3(0, 0.5f, 0), vec3(0.5f, 0.5f, 0.5f), 1, false, 0);
    pw->bodies[box.index].restitution = 0.0f;
    for (int i = 0; i < 120; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[box.index].sleeping);
    ASSERT_TRUE(fabsf(pw->bodies[box.index].position.e[1] - 0.5f) < 0.02f);
    ASSERT_TRUE(fabsf(pw->bodies[box.index].velocity.e[1]) < 0.01f);

    PhysicsBodyHandle mover = physics_body_create(pw, vec3(0.75f, 0.5f, 0), vec3(0.5f, 0.5f, 0.5f), 1, false, 0);
    pw->bodies[mover.index].acceleration = vec3(0, 0, 0);
    pw->bodies[mover.index].velocity = vec3(-5, 0, 0);
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_FALSE(pw->bodies[box.index].sleeping);
    physics_world_destroy(pw);
}

static PhysicsWorld *snapshot_scene(PhysicsBodyHandle *out_a, PhysicsBodyHandle *out_b)
{
    PhysicsWorld *pw = physics_world_create(8);
    (void)physics_body_create(pw, vec3(0, -1, 0), vec3(10, 1, 10), 0.0f, true, 0);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 3, 0), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(1.5f, 5, 0), vec3(0.5f, 0.5f, 0.5f), 2.0f, false, 0);
    (void)physics_body_create_sphere(pw, vec3(-1, 7, 0.3f), 0.5f, 1.0f, false, 0);
    physics_body_apply_impulse(pw, b, vec3(-0.5f, 0, 0.25f));
    *out_a = a;
    *out_b = b;
    return pw;
}

TEST(physics_snapshot_replay_is_bit_identical)
{
    PhysicsBodyHandle a, b;
    PhysicsWorld *pw = snapshot_scene(&a, &b);
    ASSERT_TRUE(physics_constraint_handle_is_valid(physics_constraint_add_distance(pw, a, b, 1.6f)));
    for (int i = 0; i < 90; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->collision_center_count > 0u);
    ASSERT_TRUE(pw->hot_pair_count > 0u);
    ASSERT_TRUE(pw->total_collision_speed > 0.0f);
    usize size = physics_snapshot_size(pw);
    usize written = 0u;
    void *snap = malloc(size);
    ASSERT_NOT_NULL(snap);
    ASSERT_FALSE(pw->bvh_dirty);
    ASSERT_TRUE(physics_snapshot_save(pw, snap, size, &written));
    ASSERT_EQ(written, size);
    ASSERT_TRUE(pw->bvh_dirty);
    u64 saved_hash = physics_state_hash(pw);
    u32 saved_hot_count = pw->hot_pair_count;
    u32 saved_hot_a = pw->hot_pair_a;
    u32 saved_hot_b = pw->hot_pair_b;
    u32 saved_center_count = pw->collision_center_count;
    for (int i = 0; i < 30; i++) physics_step(pw, 1.0f / 60.0f);
    u64 first_run = physics_state_hash(pw);
    u32 first_collisions = pw->collision_count;
    f32 first_impulse = pw->total_impulse_applied;
    f32 first_speed = pw->total_collision_speed;
    u32 first_center_count = pw->collision_center_count;
    u32 first_hot_count = pw->hot_pair_count;
    RigidBody first_bodies[8];
    memcpy(first_bodies, pw->bodies, pw->count * sizeof(RigidBody));
    ASSERT_TRUE(first_run != saved_hash);

    physics_constraint_remove(pw, (PhysicsConstraintHandle){0u, pw->constraints[0].generation});
    ASSERT_EQ(physics_constraint_count(pw), 0u);
    (void)physics_body_create(pw, vec3(4, 4, 4), vec3(0.5f, 0.5f, 0.5f), 1.0f, false, 0);
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_FALSE(pw->bvh_dirty);
    ASSERT_TRUE(physics_snapshot_restore(pw, snap, size));
    ASSERT_TRUE(pw->bvh_dirty);
    ASSERT_EQ(physics_state_hash(pw), saved_hash);
    ASSERT_EQ(pw->hot_pair_count, saved_hot_count);
    ASSERT_EQ(pw->hot_pair_a, saved_hot_a);
    ASSERT_EQ(pw->hot_pair_b, saved_hot_b);
    ASSERT_EQ(pw->collision_center_count, saved_center_count);
    ASSERT_EQ(pw->count, 4u);
    ASSERT_EQ(physics_constraint_count(pw), 1u);
    for (int i = 0; i < 30; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_EQ(physics_state_hash(pw), first_run);
    ASSERT_EQ(pw->collision_count, first_collisions);
    ASSERT_TRUE(pw->total_impulse_applied == first_impulse);
    ASSERT_TRUE(pw->total_collision_speed == first_speed);
    ASSERT_EQ(pw->collision_center_count, first_center_count);
    ASSERT_EQ(pw->hot_pair_count, first_hot_count);
    ASSERT_TRUE(memcmp(first_bodies, pw->bodies, pw->count * sizeof(RigidBody)) == 0);
    free(snap);
    physics_world_destroy(pw);
}

TEST(physics_snapshot_rejects_bad_input)
{
    PhysicsBodyHandle a, b;
    PhysicsWorld *pw = snapshot_scene(&a, &b);
    usize size = physics_snapshot_size(pw);
    usize needed = 0u;
    u8 small[16];
    memset(small, 0xab, sizeof(small));
    ASSERT_FALSE(physics_snapshot_save(pw, small, sizeof(small), &needed));
    ASSERT_EQ(needed, size);
    for (usize i = 0; i < sizeof(small); i++) ASSERT_EQ(small[i], 0xabu);

    u8 *snap = (u8 *)malloc(size);
    ASSERT_NOT_NULL(snap);
    ASSERT_TRUE(physics_snapshot_save(pw, snap, size, &needed));
    physics_step(pw, 1.0f / 60.0f);
    u64 before = physics_state_hash(pw);
    ASSERT_FALSE(physics_snapshot_restore(pw, snap, size - 1u));
    ASSERT_FALSE(physics_snapshot_restore(pw, NULL, size));
    snap[0] ^= 0x01u;
    ASSERT_FALSE(physics_snapshot_restore(pw, snap, size));
    snap[0] ^= 0x01u;
    snap[4] ^= 0x01u;
    ASSERT_FALSE(physics_snapshot_restore(pw, snap, size));
    snap[4] ^= 0x01u;
    ASSERT_EQ(physics_state_hash(pw), before);

    PhysicsWorld *tiny = physics_world_create(2);
    ASSERT_FALSE(physics_snapshot_restore(tiny, snap, size));
    ASSERT_EQ(tiny->count, 0u);
    ASSERT_TRUE(physics_snapshot_restore(pw, snap, size));
    ASSERT_TRUE(physics_state_hash(pw) != before);
    physics_world_destroy(tiny);
    free(snap);
    physics_world_destroy(pw);
}

TEST(physics_state_hash_tracks_motion)
{
    PhysicsBodyHandle a1, b1, a2, b2;
    PhysicsWorld *one = snapshot_scene(&a1, &b1);
    PhysicsWorld *two = snapshot_scene(&a2, &b2);
    ASSERT_EQ(physics_state_hash(one), physics_state_hash(two));
    u64 base = physics_state_hash(two);
    two->bodies[a2.index].velocity.e[0] += 0.25f;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[a2.index].velocity = one->bodies[a1.index].velocity;
    two->bodies[b2.index].angular_velocity.e[1] += 0.25f;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[b2.index].angular_velocity = one->bodies[b1.index].angular_velocity;
    two->bodies[a2.index].position.e[2] += 0.25f;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[a2.index].position = one->bodies[a1.index].position;
    two->bodies[a2.index].orientation.e[0] += 0.25f;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[a2.index].orientation = one->bodies[a1.index].orientation;
    two->bodies[a2.index].sleeping = !two->bodies[a2.index].sleeping;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[a2.index].sleeping = one->bodies[a1.index].sleeping;
    two->bodies[a2.index].collision_layer = 2u;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[a2.index].collision_layer = one->bodies[a1.index].collision_layer;
    two->bodies[b2.index].collision_mask = 1u;
    ASSERT_TRUE(physics_state_hash(two) != base);
    two->bodies[b2.index].collision_mask = one->bodies[b1.index].collision_mask;
    ASSERT_EQ(physics_state_hash(two), base);
    ASSERT_EQ(physics_state_hash(NULL), 0u);
    physics_world_destroy(one);
    physics_world_destroy(two);
}

TEST(constraint_velocity_wake_does_not_require_position_error) {
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0, 3, 0), vec3(0, 0, 0), 1, false, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(2, 3, 0), vec3(0, 0, 0), 1, false, 0);
    pw->bodies[a.index].acceleration = vec3(0, 0, 0);
    pw->bodies[b.index].acceleration = vec3(0, 0, 0);
    ASSERT_TRUE(physics_constraint_handle_is_valid(physics_constraint_add_distance(pw, a, b, 2.0f)));
    for (int i = 0; i < 60; i++) physics_step(pw, 1.0f / 60.0f);
    ASSERT_TRUE(pw->bodies[a.index].sleeping && pw->bodies[b.index].sleeping);
    pw->bodies[a.index].velocity = vec3(5, 0, 0);
    physics_step(pw, 1.0f / 60.0f);
    ASSERT_FALSE(pw->bodies[a.index].sleeping);
    ASSERT_FALSE(pw->bodies[b.index].sleeping);
    physics_world_destroy(pw);
}

TEST(nonfinite_step_is_atomic) {
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(1, 2, 3), vec3(0.5f, 0.5f, 0.5f), 2, false, 0);
    pw->bodies[id.index].velocity = vec3(0.25f, 0.5f, 0.75f);
    PhysicsWorld before = *pw;
    RigidBody body_before = pw->bodies[id.index];
    f32 invalid[] = { NAN, INFINITY, -INFINITY };
    for (u32 i = 0; i < 3; i++) {
        physics_step(pw, invalid[i]);
        ASSERT_EQ(memcmp(pw, &before, sizeof(before)), 0);
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &body_before, sizeof(body_before)), 0);
    }
    physics_world_destroy(pw);
}

TEST(nonfinite_body_create_is_atomic) {
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(1, 2, 3), vec3(0.5f, 0.5f, 0.5f), 2, false, 0);
    (void)id;
    PhysicsWorld before = *pw;
    RigidBody bodies_before[8];
    memcpy(bodies_before, pw->bodies, sizeof(bodies_before));
    f32 invalid[] = { NAN, INFINITY, -INFINITY };
    for (u32 i = 0; i < 3; i++) {
        ASSERT_FALSE(physics_body_handle_is_valid(
            physics_body_create(pw, vec3(invalid[i], 0, 0), vec3(1, 1, 1), 1, false, 0)));
        ASSERT_FALSE(physics_body_handle_is_valid(
            physics_body_create(pw, vec3(0, 0, 0), vec3(1, 1, 1), invalid[i], false, 0)));
        ASSERT_FALSE(physics_body_handle_is_valid(
            physics_body_create(pw, vec3(0, 0, 0), vec3(1, invalid[i], 1), 1, false, 0)));
        ASSERT_FALSE(physics_body_handle_is_valid(
            physics_body_create_sphere(pw, vec3(0, 0, 0), invalid[i], 1, false, 0)));
        ASSERT_FALSE(physics_body_handle_is_valid(
            physics_body_create_capsule(pw, vec3(0, 0, 0), 0.5f, invalid[i], 1, false, 0)));
        ASSERT_EQ(memcmp(pw, &before, sizeof(before)), 0);
        ASSERT_EQ(memcmp(pw->bodies, bodies_before, sizeof(bodies_before)), 0);
    }
    physics_world_destroy(pw);
}

TEST(nonfinite_pose_impulse_and_push_are_atomic) {
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(1, 2, 3), vec3(0.5f, 0.5f, 0.5f), 2, false, 0);
    PhysicsPose pose;
    pose.orientation = QUAT_IDENTITY;
    pose.angular_velocity = vec3(0, 0, 0);
    pose.inertia_diag = vec3(1, 1, 1);
    physics_body_set_pose(pw, id, &pose);
    RigidBody before = pw->bodies[id.index];
    f32 total_impulse = pw->total_impulse_applied;
    f32 invalid[] = { NAN, INFINITY, -INFINITY };
    for (u32 i = 0; i < 3; i++) {
        pose.orientation.e[i] = invalid[i];
        physics_body_set_pose(pw, id, &pose);
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &before, sizeof(before)), 0);
        pose.orientation.e[i] = QUAT_IDENTITY.e[i];
        pose.angular_velocity.e[i] = invalid[i];
        physics_body_set_pose(pw, id, &pose);
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &before, sizeof(before)), 0);
        pose.angular_velocity.e[i] = 0.0f;
        pose.inertia_diag.e[i] = invalid[i];
        physics_body_set_pose(pw, id, &pose);
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &before, sizeof(before)), 0);
        pose.inertia_diag.e[i] = 1.0f;
        physics_body_apply_impulse(pw, id, vec3(invalid[i], 0, 0));
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &before, sizeof(before)), 0);
        ASSERT_FLOAT_EQ(pw->total_impulse_applied, total_impulse, 0.0f);
        physics_push_body(pw, id, vec3(invalid[i], 0, 0), 1.0f);
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &before, sizeof(before)), 0);
        physics_push_body(pw, id, vec3(1, 0, 0), invalid[i]);
        ASSERT_EQ(memcmp(&pw->bodies[id.index], &before, sizeof(before)), 0);
    }
    physics_world_destroy(pw);
}

TEST(finite_extreme_inputs_stay_finite) {
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle id = physics_body_create(pw, vec3(1, 2, 3), vec3(0.5f, 0.5f, 0.5f), FLT_MAX, false, 0);
    ASSERT_TRUE(physics_body_handle_is_valid(id));
    physics_step(pw, FLT_MIN);
    ASSERT_TRUE(isfinite(pw->bodies[id.index].position.e[0]));
    ASSERT_TRUE(isfinite(pw->bodies[id.index].velocity.e[1]));
    ASSERT_TRUE(isfinite(pw->bodies[id.index].inv_mass));
    physics_world_destroy(pw);
}

/* ----------------------------------------------------------------------- */

TEST(collision_filter_default_collides_like_before)
{
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle a = physics_body_create(pw, vec3(0,0,0), vec3(0.5f,0.5f,0.5f), 0.0f, true, 0);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(0,1.0f,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    ASSERT_EQ(physics_body_collision_layer(pw, a), 1u);
    ASSERT_EQ(physics_body_collision_mask(pw, a), ~0u);
    ASSERT_EQ(physics_body_collision_layer(pw, b), 1u);
    ASSERT_EQ(physics_body_collision_mask(pw, b), ~0u);
    ASSERT_EQ(pw->collision_count, 0u);
    pw->bodies[a.index].acceleration = vec3(0,0,0);
    pw->bodies[b.index].acceleration = vec3(0,-9.81f,0);
    for (int i = 0; i < 60; i++) physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->collision_count > 0u);
    physics_world_destroy(pw);
}

/* Layer/mask is a mutual test: the pair needs a->layer & b->mask and
 * b->layer & a->mask. A one-way match must not collide and a filtered pair
 * costs no narrowphase (collision_count stays 0). */
TEST(collision_filter_rejects_one_way)
{
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle ground = physics_body_create(pw, vec3(0,0,0), vec3(4,0.5f,4), 0.0f, true, 0);
    PhysicsBodyHandle falling = physics_body_create(pw, vec3(0,1.0f,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    pw->bodies[ground.index].acceleration = vec3(0,0,0);
    pw->bodies[falling.index].acceleration = vec3(0,-9.81f,0);
    physics_body_set_collision_filter(pw, ground, 1u, 1u);
    physics_body_set_collision_filter(pw, falling, 2u, 1u);
    ASSERT_EQ(physics_body_collision_layer(pw, falling), 2u);
    ASSERT_EQ(physics_body_collision_mask(pw, ground), 1u);
    for (int i = 0; i < 120; i++) physics_step(pw, 1.0f/60.0f);
    ASSERT_EQ(pw->collision_count, 0u);
    /* No contact resolved the fall: the body passed through the ground. */
    ASSERT_TRUE(pw->bodies[falling.index].position.e[1] < 0.0f);

    /* A mutual match collides again. */
    physics_body_set_collision_filter(pw, ground, 1u, ~0u);
    physics_body_set_collision_filter(pw, falling, 1u, ~0u);
    pw->bodies[falling.index].position = vec3(0, 0.9f, 0);
    pw->bodies[falling.index].velocity = vec3(0, 0, 0);
    physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->collision_count > 0u);
    physics_world_destroy(pw);
}

/* CCD honours the filter: a fast CCD body filtered against a thin wall (static
 * or dynamic) passes through instead of being clamped at it. */
TEST(collision_filter_applies_to_ccd)
{
    for (int dynamic_wall = 0; dynamic_wall < 2; dynamic_wall++) {
        PhysicsWorld *pw = physics_world_create(64);
        PhysicsBodyHandle wall = physics_body_create(pw, vec3(5, 0, 0), vec3(0.1f, 5, 5),
                                                     dynamic_wall ? 1.0f : 0.0f,
                                                     dynamic_wall == 0, 0);
        pw->bodies[wall.index].acceleration = vec3(0, 0, 0);
        PhysicsBodyHandle id = physics_body_create_sphere(pw, vec3(0, 0, 0), 0.5f, 1.0f, false, 0);
        pw->bodies[id.index].acceleration = vec3(0, 0, 0);
        physics_body_set_ccd(pw, id, true);
        physics_body_set_collision_filter(pw, id, 2u, 2u);
        pw->bodies[id.index].velocity = vec3(1000, 0, 0);
        physics_step(pw, 0.1f);
        ASSERT_TRUE(pw->bodies[id.index].position.e[0] > 5.0f);
        physics_world_destroy(pw);
    }
}

/* A body asleep on the ground only wakes on contact; once a filter change
 * excludes the ground there is no contact, so the setter must wake it. */
TEST(collision_filter_change_wakes_a_sleeper)
{
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle ground = physics_body_create(pw, vec3(0,0,0), vec3(4,0.5f,4), 0.0f, true, 0);
    PhysicsBodyHandle box = physics_body_create(pw, vec3(0,1.0f,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    pw->bodies[ground.index].acceleration = vec3(0,0,0);
    int frames = 0;
    while (!pw->bodies[box.index].sleeping && frames < 1200) {
        physics_step(pw, 1.0f/60.0f);
        frames++;
    }
    ASSERT_TRUE(pw->bodies[box.index].sleeping);
    f32 rest_y = pw->bodies[box.index].position.e[1];
    physics_body_set_collision_filter(pw, box, 2u, 2u);
    ASSERT_FALSE(pw->bodies[box.index].sleeping);
    for (int i = 0; i < 120; i++) physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->bodies[box.index].position.e[1] < rest_y - 1.0f);
    physics_world_destroy(pw);
}

/* Changing the supporting body's filter must also wake the sleeper resting on
 * it, or the sleeper hangs in the air with no contact left to wake it. */
TEST(collision_filter_change_on_support_wakes_the_resting_body)
{
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle ground = physics_body_create(pw, vec3(0,0,0), vec3(4,0.5f,4), 0.0f, true, 0);
    PhysicsBodyHandle box = physics_body_create(pw, vec3(0,1.0f,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    pw->bodies[ground.index].acceleration = vec3(0,0,0);
    int frames = 0;
    while (!pw->bodies[box.index].sleeping && frames < 1200) {
        physics_step(pw, 1.0f/60.0f);
        frames++;
    }
    ASSERT_TRUE(pw->bodies[box.index].sleeping);
    f32 rest_y = pw->bodies[box.index].position.e[1];
    physics_body_set_collision_filter(pw, ground, 1u, 2u);
    ASSERT_FALSE(pw->bodies[box.index].sleeping);
    for (int i = 0; i < 120; i++) physics_step(pw, 1.0f/60.0f);
    ASSERT_TRUE(pw->bodies[box.index].position.e[1] < rest_y - 1.0f);
    /* Setting the same filter again is not a change and wakes nothing. */
    PhysicsBodyHandle sleeper = physics_body_create(pw, vec3(10,1.0f,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    pw->bodies[sleeper.index].sleeping = true;
    physics_body_set_collision_filter(pw, ground, 1u, 2u);
    ASSERT_TRUE(pw->bodies[sleeper.index].sleeping);
    physics_world_destroy(pw);
}

TEST(collision_filter_survives_revive)
{
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(0,0,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    physics_body_set_collision_filter(pw, b, 4u, 8u);
    physics_body_park(pw, b);
    /* Park bumps the slot generation, so revive takes the slot's current
     * handle, exactly like a real respawn does. */
    PhysicsBodyHandle parked = b;
    parked.generation = pw->bodies[b.index].generation;
    PhysicsBodyHandle again = physics_body_revive(pw, parked, 1.0f, false, 1u);
    ASSERT_TRUE(physics_body_handle_is_valid(again));
    /* The filter is a property of the slot, like mass, so revive keeps it. */
    ASSERT_EQ(physics_body_collision_layer(pw, again), 4u);
    ASSERT_EQ(physics_body_collision_mask(pw, again), 8u);
    physics_world_destroy(pw);
}

TEST(raycast_filtered_skips_layers)
{
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle near_body = physics_body_create(pw, vec3(0,0,2), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    PhysicsBodyHandle far_body = physics_body_create(pw, vec3(0,0,6), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    physics_body_set_collision_filter(pw, near_body, 1u, ~0u);
    physics_body_set_collision_filter(pw, far_body, 2u, ~0u);

    PhysicsBodyHandle hit_body = PHYSICS_BODY_HANDLE_INVALID;
    f32 hit_t = -1.0f;
    ASSERT_TRUE(physics_raycast_filtered(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, 1u, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, near_body.index);
    ASSERT_TRUE(hit_t > 1.0f && hit_t < 1.6f);
    /* Mask 2 skips the near body and lands on the far one. */
    ASSERT_TRUE(physics_raycast_filtered(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, 2u, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, far_body.index);
    ASSERT_TRUE(hit_t > 5.0f && hit_t < 5.6f);
    ASSERT_FALSE(physics_raycast_filtered(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, 4u, &hit_body, &hit_t));
    /* ~0u hits the nearest body with any layer bit. */
    ASSERT_TRUE(physics_raycast_filtered(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, ~0u, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, near_body.index);
    /* A layer-0 body collides with nothing, so no filtered ray hits it, not
     * even ~0u; the unfiltered physics_raycast still does. mask 0 hits nothing. */
    physics_body_set_collision_filter(pw, near_body, 0u, ~0u);
    ASSERT_TRUE(physics_raycast_filtered(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, ~0u, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, far_body.index);
    ASSERT_TRUE(physics_raycast(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, near_body.index);
    hit_t = -1.0f;
    ASSERT_FALSE(physics_raycast_filtered(pw, vec3(0,0,0), vec3(0,0,1), 100.0f, 0u, &hit_body, &hit_t));
    ASSERT_TRUE(hit_t == -1.0f);
    physics_world_destroy(pw);
}

TEST(raycast_filtered_ignore_skips_only_the_live_shooter)
{
    PhysicsWorld *pw = physics_world_create(8);
    PhysicsBodyHandle shooter = physics_body_create(pw, vec3(0,0,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    PhysicsBodyHandle near_body = physics_body_create(pw, vec3(0,0,2), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    PhysicsBodyHandle far_body = physics_body_create(pw, vec3(0,0,6), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    physics_body_set_collision_filter(pw, near_body, 4u, ~0u);
    physics_body_set_collision_filter(pw, far_body, 2u, ~0u);

    PhysicsBodyHandle hit_body = PHYSICS_BODY_HANDLE_INVALID;
    f32 hit_t = -1.0f;
    ASSERT_TRUE(physics_raycast_filtered_ignore(pw, vec3(0,0,-4), vec3(0,0,1),
                                                100.0f, ~0u, shooter, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, near_body.index);
    ASSERT_TRUE(hit_t > 5.0f && hit_t < 6.0f);

    /* The layer mask still applies after ignoring the shooter. */
    ASSERT_TRUE(physics_raycast_filtered_ignore(pw, vec3(0,0,-4), vec3(0,0,1),
                                                100.0f, 2u, shooter, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, far_body.index);
    ASSERT_FALSE(physics_raycast_filtered_ignore(pw, vec3(0,0,-4), vec3(0,0,1),
                                                 100.0f, 0u, shooter, &hit_body, &hit_t));

    /* A stale ignore handle must not exclude a later occupant of the slot. */
    physics_body_park(pw, shooter);
    PhysicsBodyHandle tombstone = {shooter.index, pw->bodies[shooter.index].generation};
    PhysicsBodyHandle replacement = physics_body_revive(pw, tombstone, 1.0f, false, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(replacement));
    ASSERT_EQ(replacement.index, shooter.index);
    ASSERT_NEQ(replacement.generation, shooter.generation);
    pw->bodies[replacement.index].position = vec3(0,0,0);
    pw->bvh_dirty = true;
    ASSERT_TRUE(physics_raycast_filtered_ignore(pw, vec3(0,0,-4), vec3(0,0,1),
                                                100.0f, ~0u, shooter, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, replacement.index);

    /* The existing entry point retains its no-ignore behaviour. */
    ASSERT_TRUE(physics_raycast_filtered(pw, vec3(0,0,-4), vec3(0,0,1),
                                         100.0f, ~0u, &hit_body, &hit_t));
    ASSERT_EQ(hit_body.index, replacement.index);
    physics_world_destroy(pw);
}

/* The filter is part of the replay state: a restore that dropped it would
 * make a deterministic replay collide differently. */
TEST(collision_filter_round_trips_through_snapshot)
{
    PhysicsWorld *pw = physics_world_create(4);
    PhysicsBodyHandle b = physics_body_create(pw, vec3(0,0,0), vec3(0.5f,0.5f,0.5f), 1.0f, false, 0);
    physics_body_set_collision_filter(pw, b, 0x10u, 0x20u);
    usize size = physics_snapshot_size(pw);
    ASSERT_TRUE(size > 0u);
    u8 *buffer = (u8 *)malloc(size);
    ASSERT_NOT_NULL(buffer);
    usize written = 0u;
    ASSERT_TRUE(physics_snapshot_save(pw, buffer, size, &written));
    ASSERT_EQ(written, size);

    /* A fresh world restores the snapshot and must still filter as recorded. */
    PhysicsWorld *restored = physics_world_create(4);
    ASSERT_TRUE(physics_snapshot_restore(restored, buffer, size));
    ASSERT_EQ(physics_body_collision_layer(restored, b), 0x10u);
    ASSERT_EQ(physics_body_collision_mask(restored, b), 0x20u);
    free(buffer);
    physics_world_destroy(restored);
    physics_world_destroy(pw);
}

TEST_MAIN_BEGIN()
    RUN_TEST(aabb_from_body_basic);
    RUN_TEST(aabb_overlap_true);
    RUN_TEST(aabb_overlap_false);
    RUN_TEST(aabb_overlap_touching);
    RUN_TEST(world_create_destroy);
    RUN_TEST(body_create);
    RUN_TEST(body_create_full_returns_invalid);
    RUN_TEST(body_create_reuses_del_parked_slot);
    RUN_TEST(body_static);
    RUN_TEST(gravity_fall);
    RUN_TEST(impulse);
    RUN_TEST(impulse_static_ignored);
    RUN_TEST(collision_detection);
    RUN_TEST(collision_resolves_approach_velocity);
    RUN_TEST(same_frame_contact_no_tunnel);
    RUN_TEST(low_speed_landing_does_not_bounce);
    RUN_TEST(high_speed_landing_still_bounces);
    RUN_TEST(ground_respawn);
    RUN_TEST(raycast_hit);
    RUN_TEST(raycast_miss);
    RUN_TEST(bvh_build_query);
    RUN_TEST(bvh_query_pairs_reports_all_overlaps);
    RUN_TEST(bvh_coincident_objects_not_dropped);
    RUN_TEST(bvh_raycast_test);
    RUN_TEST(bvh_raycast_allows_null_hit_output);
    RUN_TEST(bvh_raycast_rejects_negative_max_dist_on_parallel_ray);
    RUN_TEST(bvh_raycast_nonparallel_ray_z_slab_miss);
    /* Edge cases */
    RUN_TEST(physics_empty_world_raycast);
    RUN_TEST(physics_zero_velocity_body);
    RUN_TEST(bvh_single_object);
    RUN_TEST(physics_body_at_origin_raycast);
    RUN_TEST(physics_zero_length_raycast);
    RUN_TEST(physics_very_large_mass);
    RUN_TEST(bvh_empty_build);
    RUN_TEST(bvh_rejects_oversized_capacity);
    RUN_TEST(aabb_contained);
    /* Round 6: shapes / narrowphase / CCD / contacts */
    RUN_TEST(aabb_from_sphere);
    RUN_TEST(aabb_from_capsule);
    RUN_TEST(collide_sphere_sphere_hit);
    RUN_TEST(collide_sphere_sphere_miss);
    RUN_TEST(collide_capsule_capsule);
    RUN_TEST(collide_capsule_on_box_floor);
    RUN_TEST(collide_sphere_box_swapped_normal);
    RUN_TEST(contact_callback_fires);
    RUN_TEST(static_static_pair_no_contact);
    RUN_TEST(contact_shove_resets_rest_frames);
    RUN_TEST(ccd_prevents_tunnel);
    RUN_TEST(no_ccd_tunnels);
    RUN_TEST(ccd_capsule_axis_no_tunnel);
    /* R435: dynamic CCD + distance constraints */
    RUN_TEST(ccd_dynamic_no_tunnel);
    RUN_TEST(ccd_dynamic_head_on_no_tunnel);
    RUN_TEST(constraint_distance_pulls_to_rest);
    RUN_TEST(constraint_static_end_stays_put);
    RUN_TEST(constraint_remove_disables);
    RUN_TEST(constraint_full_returns_invalid);
    RUN_TEST(constraint_invalid_body_rejected);
    /* R440: velocity-level constraint solve */
    RUN_TEST(constraint_velocity_removes_separating_speed);
    RUN_TEST(constraint_velocity_allows_perp_motion);
    RUN_TEST(constraint_velocity_static_anchor);
    /* R443: ball (point-to-point) joints */
    RUN_TEST(constraint_ball_anchors_coincide);
    RUN_TEST(constraint_ball_static_end_stays_put);
    RUN_TEST(constraint_ball_velocity_full_vector);
    RUN_TEST(constraint_ball_invalid_rejected);
    /* Repo-review: capsule-box skewer MTV, rest/BVH creep, query robustness */
    RUN_TEST(collide_capsule_box_skewer_ejects_up_full_separation);
    RUN_TEST(collide_capsule_box_skewer_below_midplane_full_separation);
    RUN_TEST(slow_creep_body_keeps_bvh_refit);
    RUN_TEST(bvh_raycast_parallel_origin_outside_slab_misses);
    RUN_TEST(raycast_rejects_nan_inputs);
    RUN_TEST(raycast_hit_before_first_step);
    RUN_TEST(null_world_api_guards);
    RUN_TEST(body_create_clamps_nonpositive_extents);
    RUN_TEST(body_sleeps_and_impulse_wakes);
    RUN_TEST(body_wake_entry_points_clear_sleep);
    RUN_TEST(nonfinite_step_is_atomic);
    RUN_TEST(nonfinite_body_create_is_atomic);
    RUN_TEST(nonfinite_pose_impulse_and_push_are_atomic);
    RUN_TEST(finite_extreme_inputs_stay_finite);
    RUN_TEST(constraint_remove_wakes_supported_body);
    RUN_TEST(ground_contact_allows_sleep_and_moving_contact_wakes);
    RUN_TEST(constraint_velocity_wake_does_not_require_position_error);
    RUN_TEST(physics_snapshot_replay_is_bit_identical);
    RUN_TEST(physics_snapshot_rejects_bad_input);
    RUN_TEST(physics_state_hash_tracks_motion);
    RUN_TEST(collision_filter_default_collides_like_before);
    RUN_TEST(collision_filter_rejects_one_way);
    RUN_TEST(collision_filter_applies_to_ccd);
    RUN_TEST(collision_filter_change_wakes_a_sleeper);
    RUN_TEST(collision_filter_change_on_support_wakes_the_resting_body);
    RUN_TEST(collision_filter_survives_revive);
    RUN_TEST(raycast_filtered_skips_layers);
    RUN_TEST(raycast_filtered_ignore_skips_only_the_live_shooter);
    RUN_TEST(collision_filter_round_trips_through_snapshot);
TEST_MAIN_END()
