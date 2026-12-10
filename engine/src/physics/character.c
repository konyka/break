#include <physics/character.h>
#include <physics/bvh.h>
#include <core/log.h>
#include <math.h>

CharacterController character_create(Vec3 pos, f32 radius, f32 height) {
    CharacterController cc = {0};
    cc.position = pos;
    cc.velocity = vec3(0, 0, 0);
    cc.radius = radius;
    cc.height = height;
    cc.slope_limit = 0.7f;
    cc.step_height = 0.3f;
    cc.grounded = false;
    cc.jump_requested = false;
    cc.ground_body = PHYSICS_BODY_HANDLE_INVALID;
    cc.collision_layer = 1u;
    cc.collision_mask = ~0u;
    return cc;
}

/* Build a capsule RigidBody (centre-origin) for a character whose `position`
 * is its feet. Returns false for degenerate dimensions (treated as a sphere). */
static RigidBody char_capsule(const CharacterController *cc, Vec3 feet) {
    f32 r = cc->radius;
    f32 cy0 = feet.e[1] + r;             /* bottom sphere centre */
    f32 cy1 = feet.e[1] + cc->height - r;/* top sphere centre */
    if (cy1 < cy0) {                     /* height < 2r: collapse to sphere */
        f32 mid = feet.e[1] + cc->height * 0.5f;
        cy0 = cy1 = mid;
    }
    RigidBody cap = {0};
    cap.shape       = SHAPE_CAPSULE;
    cap.position    = vec3(feet.e[0], (cy0 + cy1) * 0.5f, feet.e[2]);
    cap.radius      = r;
    cap.half_height = (cy1 - cy0) * 0.5f;
    cap.is_static   = false;
    cap.collision_layer = cc->collision_layer;
    cap.collision_mask  = cc->collision_mask;
    return cap;
}

/* Push the capsule (feet at `pos`) out of all static geometry. Reports whether
 * a walkable (slope_limit-passing) surface was contacted. Does not touch
 * velocity.
 * R437: `out_ground_body` (nullable) receives the id of the body whose
 * walkable contact last supported the capsule, UINT32_MAX when unsupported.
 * Static supports are recorded too — callers distinguish via
 * pw->bodies[id].is_static (simpler than a second out-flag).
 * CORRECTNESS: grounded/ground_body reflect the FINAL contact-producing
 * iteration only — the old sticky-or let an up-flavored contact from a
 * mid-oscillation iteration leave a stale supported state after a later
 * iteration had ejected the capsule off the support. Iterations that find no
 * contact (clean separation) keep the last contact's verdict. */
static Vec3 char_slide_resolve(const CharacterController *cc, PhysicsWorld *pw,
                               Vec3 pos, bool *out_grounded,
                               u32 *out_ground_body) {
    bool grounded = false;
    u32 ground_body = UINT32_MAX;
    const int MAX_ITERS = 6;

    f32 r = cc->radius;
    f32 hh = cc->height * 0.5f;
    f32 margin = r * 2.0f;

    /* Query BVH for nearby candidates; fall back to all bodies if BVH not built */
    /* R418: stack buffer, not static — a function-local static made this
     * non-reentrant (same pattern as physics_sweep_test below). */
    u32 candidates[64];
    u32 nc = 0;
    bool use_bvh = (pw->bvh.node_count > 0);
    if (use_bvh) {
        BVHAABB query_box;
        query_box.min = vec3(pos.e[0] - r - margin, pos.e[1] - margin, pos.e[2] - r - margin);
        query_box.max = vec3(pos.e[0] + r + margin, pos.e[1] + hh + cc->height + margin, pos.e[2] + r + margin);
        nc = bvh_query_aabb(&pw->bvh, query_box, candidates, 64);
        /* R239 (CORRECTNESS): bvh_query_aabb stops writing once it fills the 64
         * candidate slots, silently dropping any further overlapping static
         * bodies. If the query saturated, fall back to the full linear scan
         * below so the capsule cannot tunnel through the dropped geometry. */
        if (nc >= 64u) use_bvh = false;
    }

    for (int iter = 0; iter < MAX_ITERS; iter++) {
        RigidBody cap = char_capsule(cc, pos);
        f32 best_depth = 0.0f;
        Vec3 best_n = vec3(0, 0, 0);
        u32 best_id = UINT32_MAX;  /* R437: body behind the best contact */
        bool any = false;
        if (use_bvh) {
            for (u32 ci = 0; ci < nc; ci++) {
                u32 i = candidates[ci];
                RigidBody *b = &pw->bodies[i];
                if (!physics_pair_passes_filter(&cap, b)) continue;
                if (!b->is_static) {
                    /* R436: see the identical branch in the full-scan loop below. */
                    if (b->inv_mass <= 0.0f || physics_body_is_parked(b)) continue;
                    Contact ct;
                    if (!physics_collide(&cap, b, &ct)) continue;
                    if (-ct.normal.e[1] > cc->slope_limit) {
                        /* Walkable top face: support the character exactly
                         * like static geometry (stand on dynamic bodies). */
                        if (ct.depth > best_depth) {
                            best_depth = ct.depth;
                            best_n = ct.normal;
                            best_id = i;  /* R437 */
                            any = true;
                        }
                    } else {
                        /* Side/bottom contact: the character is an
                         * infinite-mass KCC and never yields — shove the
                         * body out instead. The push fully separates the
                         * pair, so the body does not feed this iteration
                         * loop (no re-detection, no jitter). */
                        physics_push_body(pw, (PhysicsBodyHandle){i, pw->bodies[i].generation}, ct.normal, ct.depth);
                    }
                    continue;
                }
                Contact ct;
                if (!physics_collide(&cap, b, &ct)) continue;
                if (ct.depth > best_depth) {
                    best_depth = ct.depth;
                    best_n = ct.normal;
                    best_id = i;  /* R437 */
                    any = true;
                }
            }
        } else {
            for (u32 i = 0; i < pw->count; i++) {
                RigidBody *b = &pw->bodies[i];
                if (!physics_pair_passes_filter(&cap, b)) continue;
                if (!b->is_static) {
                    /* R436: dynamic body. Parked tombstones sit at
                     * (0,-1000,0) with inv_mass 0 — never touch them. */
                    if (b->inv_mass <= 0.0f || physics_body_is_parked(b)) continue;
                    Contact ct;
                    if (!physics_collide(&cap, b, &ct)) continue;
                    if (-ct.normal.e[1] > cc->slope_limit) {
                        if (ct.depth > best_depth) {
                            best_depth = ct.depth;
                            best_n = ct.normal;
                            best_id = i;  /* R437 */
                            any = true;
                        }
                    } else {
                        physics_push_body(pw, (PhysicsBodyHandle){i, pw->bodies[i].generation}, ct.normal, ct.depth);
                    }
                    continue;
                }
                Contact ct;
                if (!physics_collide(&cap, b, &ct)) continue;
                if (ct.depth > best_depth) {
                    best_depth = ct.depth;
                    best_n = ct.normal;
                    best_id = i;  /* R437 */
                    any = true;
                }
            }
        }
        if (!any) break;
        Vec3 sep = vec3_scale(best_n, -1.0f);
        pos = vec3_add(pos, vec3_scale(sep, best_depth));
        /* Grounded state is decided by THIS iteration's contact alone (see the
         * function comment): a later down/side ejection must clear the support
         * an earlier up-flavored iteration set. */
        grounded = (sep.e[1] > cc->slope_limit);
        ground_body = grounded ? best_id : UINT32_MAX;
        /* The candidate list was queried at the entry position; a correction
         * larger than the query margin can move the capsule next to bodies
         * the initial box never covered — re-query at the new position. */
        if (use_bvh && best_depth > margin) {
            BVHAABB query_box;
            query_box.min = vec3(pos.e[0] - r - margin, pos.e[1] - margin, pos.e[2] - r - margin);
            query_box.max = vec3(pos.e[0] + r + margin, pos.e[1] + hh + cc->height + margin, pos.e[2] + r + margin);
            nc = bvh_query_aabb(&pw->bvh, query_box, candidates, 64);
            if (nc >= 64u) use_bvh = false; /* R239 saturation fallback */
        }
    }
    if (out_grounded) *out_grounded = grounded;
    if (out_ground_body) *out_ground_body = ground_body;
    return pos;
}

/* Signed horizontal progress of `p` from `start` along direction `dir`. */
static f32 horiz_progress(Vec3 start, Vec3 p, Vec3 dir) {
    Vec3 d = vec3_sub(p, start);
    d.e[1] = 0.0f;
    return vec3_dot(d, dir);
}

void character_update(CharacterController *cc, PhysicsWorld *pw, f32 dt,
                       Vec3 move_input, bool jump) {
    f32 gravity     = -20.0f;
    f32 move_speed  = 6.0f;
    f32 jump_speed  = 8.0f;
    f32 damping     = 0.85f;

    cc->velocity.e[0] = move_input.e[0] * move_speed * damping;
    cc->velocity.e[2] = move_input.e[2] * move_speed * damping;

    /* R280 (CORRECTNESS): also require the character to not already be moving
     * upward. `cc->grounded` is recomputed each frame as grounded_v||grounded_h,
     * and for the first few frames after takeoff the capsule still overlaps the
     * floor AABB (feet below the top face), so grounded stays true. Without the
     * vy<=0 guard, a held jump button re-applied jump_speed every one of those
     * frames — re-launching from a higher position and boosting apex height
     * (effectively a multi-jump). At rest vy is 0 (landing clamp), so the normal
     * jump is unaffected. */
    if (jump && cc->grounded && cc->velocity.e[1] <= 0.0f) {
        cc->velocity.e[1] = jump_speed;
        cc->grounded = false;
    }
    cc->velocity.e[1] += gravity * dt;

    Vec3 start = cc->position;

    /* R437: platform velocity inheritance. If a dynamic body supported the
     * character last frame, move with it (all 3 components: horizontal carry
     * + vertical lift/descent) before integrating this frame's motion; the
     * resolves below still run afterwards, so a platform shoving the
     * character into a wall is handled by the horizontal resolve as before.
     * Gated on the PREVIOUS frame's support on purpose: a descending
     * platform loses capsule contact within the frame it moves (the
     * character is left behind in free-fall), so this-frame grounding could
     * never track it — and a downward carry applied after the vertical
     * resolve would be undone by the horizontal resolve pushing the capsule
     * back out of the platform top. Parked tombstones are doubly excluded:
     * char_slide_resolve never records them as support, and parking sets
     * is_static, which this check rejects. */
    Vec3 pos = start;
    RigidBody *support = physics_body_resolve(pw, cc->ground_body);
    if (cc->grounded && support && !support->is_static) {
        pos = vec3_add(pos, vec3_scale(support->velocity, dt));
    }

    /* 1) Vertical move (gravity / jump) + landing resolve. */
    pos.e[1] += cc->velocity.e[1] * dt;
    bool grounded_v = false;
    u32 ground_body = UINT32_MAX;
    pos = char_slide_resolve(cc, pw, pos, &grounded_v, &ground_body);
    if (grounded_v && cc->velocity.e[1] < 0.0f) cc->velocity.e[1] = 0.0f;
    /* R437: record this frame's support for next frame's inheritance.
     * Static supports are recorded too; the inheritance check above
     * excludes them via is_static. */
    cc->ground_body = grounded_v
        ? (PhysicsBodyHandle){ground_body, pw->bodies[ground_body].generation}
        : PHYSICS_BODY_HANDLE_INVALID;

    /* 2) Horizontal move + wall slide.
     * Compute horiz_len and inv_len together: avoids redundant fast_rsqrt call.
     * Skip the rsqrt when idle: fast_rsqrt(0) = +inf and 0*inf = NaN. */
    Vec3 horiz = vec3(cc->velocity.e[0] * dt, 0.0f, cc->velocity.e[2] * dt);
    f32  horiz_l2 = horiz.e[0] * horiz.e[0] + horiz.e[2] * horiz.e[2];
    f32  horiz_inv = (horiz_l2 > 0.0f) ? fast_rsqrt(horiz_l2) : 0.0f;
    f32  horiz_len = horiz_l2 * horiz_inv;
    Vec3 flat_target = vec3_add(pos, horiz);
    bool grounded_h = false;
    Vec3 flat = char_slide_resolve(cc, pw, flat_target, &grounded_h, NULL);

    bool grounded = grounded_v || grounded_h;

    /* 3) Step-up: if grounded and horizontally obstructed, try up->forward->down. */
    if (horiz_len > 1e-5f && grounded) {
        Vec3 dir = vec3_scale(horiz, horiz_inv);

        Vec3 up = vec3_add(pos, vec3(0.0f, cc->step_height, 0.0f));
        bool gtmp;
        up = char_slide_resolve(cc, pw, up, &gtmp, NULL);
        Vec3 stepped = char_slide_resolve(cc, pw, vec3_add(up, horiz), &gtmp, NULL);
        bool grounded_d = false;
        Vec3 down = char_slide_resolve(cc, pw,
            vec3_add(stepped, vec3(0.0f, -cc->step_height, 0.0f)), &grounded_d, NULL);

        if (grounded_d &&
            horiz_progress(start, down, dir) > horiz_progress(start, flat, dir) + 1e-4f) {
            pos = down;
            grounded = true;
        } else {
            pos = flat;
        }
    } else {
        pos = flat;
    }

    cc->grounded = grounded;
    cc->position = pos;
}

Vec3 character_get_position(const CharacterController *cc) {
    return cc->position;
}

bool character_is_grounded(const CharacterController *cc) {
    return cc->grounded;
}

static bool sweep_test(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                       PhysicsBodyHandle ignore_body, bool filtered, u32 mask,
                       const RigidBody *pair_body, Vec3 *out_hit_pos, f32 *out_t,
                       PhysicsBodyHandle *out_body, Vec3 *out_normal) {
    if (!pw || (filtered && mask == 0u)) return false;
    /* Reject non-finite queries (NaN/Inf): NaN comparisons pass every slab
     * test and report a phantom hit at t=0. Same policy as physics_raycast. */
    for (int a = 0; a < 3; a++) {
        if (!isfinite(origin.e[a]) || !isfinite(delta.e[a])) return false;
    }

    f32 best_t = 1.0f;
    u32 best_body = UINT32_MAX;
    bool hit = false;

    /* Compute swept AABB for BVH broadphase; fall back if BVH not built */
    bool use_bvh = (pw->bvh.node_count > 0);
    u32 candidates[64];
    u32 nc = 0;
    if (use_bvh) {
        Vec3 end = vec3_add(origin, delta);
        BVHAABB sweep_box;
        sweep_box.min = vec3(
            origin.e[0] < end.e[0] ? origin.e[0] : end.e[0],
            origin.e[1] < end.e[1] ? origin.e[1] : end.e[1],
            origin.e[2] < end.e[2] ? origin.e[2] : end.e[2]);
        sweep_box.max = vec3(
            origin.e[0] > end.e[0] ? origin.e[0] : end.e[0],
            origin.e[1] > end.e[1] ? origin.e[1] : end.e[1],
            origin.e[2] > end.e[2] ? origin.e[2] : end.e[2]);
        nc = bvh_query_aabb(&pw->bvh, sweep_box, candidates, 64);
        /* R251 (CORRECTNESS): a saturated query (nc == 64) silently drops further
         * overlapping bodies, so physics_sweep_test could miss the nearest hit and
         * report a clear path through dropped geometry. Mirror R239: full-scan when
         * the BVH candidate list saturated. */
        if (nc >= 64u) use_bvh = false;
    }

    u32 total = use_bvh ? nc : pw->count;

    /* Precompute inverse delta and parallel flags (saves 3 div per candidate). */
    f32 inv_delta[3];
    bool axis_parallel[3];
    for (int a = 0; a < 3; a++) {
        axis_parallel[a] = fabsf(delta.e[a]) < 0.0001f;
        inv_delta[a] = axis_parallel[a] ? 0.0f : 1.0f / delta.e[a];
    }

    for (u32 ci = 0; ci < total; ci++) {
        u32 i = use_bvh ? candidates[ci] : ci;
        if (i == ignore_body.index) continue;
        if (filtered && (pw->bodies[i].collision_layer & mask) == 0u) continue;
        if (pair_body && !physics_pair_passes_filter(pair_body, &pw->bodies[i])) continue;
        AABB box = aabb_from_body(&pw->bodies[i]);

        f32 tmin = 0.0f, tmax = best_t;
        bool valid = true;

        for (int axis = 0; axis < 3; axis++) {
            if (axis_parallel[axis]) {
                if (origin.e[axis] < box.min.e[axis] || origin.e[axis] > box.max.e[axis]) {
                    valid = false;
                    break;
                }
            } else {
                f32 t1 = (box.min.e[axis] - origin.e[axis]) * inv_delta[axis];
                f32 t2 = (box.max.e[axis] - origin.e[axis]) * inv_delta[axis];
                if (t1 > t2) { f32 tmp = t1; t1 = t2; t2 = tmp; }
                if (t1 > tmin) tmin = t1;
                if (t2 < tmax) tmax = t2;
                if (tmin > tmax) { valid = false; break; }
            }
        }

        /* R254: require tmin >= 0, matching ccd_sweep_static (physics.c). Without
         * it, a sweep starting inside a static AABB yields tmin < 0 (the box's
         * entry plane is behind the origin) yet was reported as a hit with a
         * negative t and an out_hit_pos = origin + delta*tmin lying opposite the
         * sweep direction — not the first forward contact in [0,1]. */
        if (valid && tmin >= 0.0f && tmin < best_t) {
            best_t = tmin;
            best_body = i;
            hit = true;
        }
    }

    if (hit) {
        Vec3 point = vec3_add(origin, vec3_scale(delta, best_t));
        if (out_t) *out_t = best_t;
        if (out_hit_pos) *out_hit_pos = point;
        if (out_body) *out_body = (PhysicsBodyHandle){best_body, pw->bodies[best_body].generation};
        if (out_normal) {
            AABB box = aabb_from_body(&pw->bodies[best_body]);
            f32 nearest = 1e30f;
            *out_normal = vec3(0, 0, 0);
            for (int axis = 0; axis < 3; axis++) {
                f32 low = fabsf(point.e[axis] - box.min.e[axis]);
                f32 high = fabsf(box.max.e[axis] - point.e[axis]);
                if (low < nearest) {
                    nearest = low;
                    *out_normal = vec3(0, 0, 0);
                    out_normal->e[axis] = -1.0f;
                }
                if (high < nearest) {
                    nearest = high;
                    *out_normal = vec3(0, 0, 0);
                    out_normal->e[axis] = 1.0f;
                }
            }
        }
    }
    return hit;
}

bool physics_sweep_test_ex(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                            PhysicsBodyHandle ignore_body, Vec3 *out_hit_pos, f32 *out_t,
                            PhysicsBodyHandle *out_body, Vec3 *out_normal) {
    return sweep_test(pw, origin, delta, ignore_body, false, 0u, NULL, out_hit_pos, out_t,
                      out_body, out_normal);
}

bool physics_sweep_test_filtered(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                                 PhysicsBodyHandle ignore_body, u32 mask, Vec3 *out_hit_pos,
                                 f32 *out_t, PhysicsBodyHandle *out_body, Vec3 *out_normal) {
    return sweep_test(pw, origin, delta, ignore_body, true, mask, NULL, out_hit_pos, out_t,
                      out_body, out_normal);
}

bool physics_sweep_test_for_body(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                                 PhysicsBodyHandle body, Vec3 *out_hit_pos, f32 *out_t,
                                 PhysicsBodyHandle *out_body, Vec3 *out_normal) {
    if (!pw || !physics_body_handle_is_valid(body) || body.index >= pw->count) return false;
    const RigidBody *self = &pw->bodies[body.index];
    if (self->generation != body.generation || self->retired || physics_body_is_parked(self))
        return false;
    return sweep_test(pw, origin, delta, body, false, 0u, self, out_hit_pos, out_t, out_body,
                      out_normal);
}

bool physics_sweep_test(const PhysicsWorld *pw, Vec3 origin, Vec3 delta,
                         PhysicsBodyHandle ignore_body, Vec3 *out_hit_pos, f32 *out_t) {
    return physics_sweep_test_ex(pw, origin, delta, ignore_body,
                                  out_hit_pos, out_t, NULL, NULL);
}
