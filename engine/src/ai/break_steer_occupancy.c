#include "break_ai.h"

#include <float.h>
#include <math.h>
#include <string.h>

#define OCC_PI 3.14159265358979323846f
#define OCC_PI2 (3.14159265358979323846f * 2.0f)

static bool finite3(Vec3 v) {
    return isfinite(v.e[0]) && isfinite(v.e[1]) && isfinite(v.e[2]);
}

static f32 occ_clamp(f32 x, f32 lo, f32 hi) {
    f32 m = x > lo ? x : lo;
    return m < hi ? m : hi;
}

/* Planar coordinates of a vector relative to the occupancy axes. */
static void occ_local(const BreakSteerOccupancy *o, Vec3 d, f32 *x, f32 *y) {
    *x = o->axis_x.e[0] * d.e[0] + o->axis_x.e[2] * d.e[2];
    *y = o->axis_y.e[0] * d.e[0] + o->axis_y.e[2] * d.e[2];
}

static bool occ_overlap(f32 min0, f32 max0, f32 min1, f32 max1, f32 eps) {
    if (min0 - eps >= max1) return false;
    if (max0 + eps <= min1) return false;
    return true;
}

/* CAIRadialOccypancy::AddAndMergeSpan on a copy, committed only if it fits. */
static BreakNavError occ_add_span(BreakSteerOccupancy *o, f32 a, f32 b) {
    BreakSteerOccupancySpan spans[BREAK_STEER_OCCUPANCY_MAX_SPANS];
    u32 count = o->span_count;
    memcpy(spans, o->spans, sizeof(spans));
    f32 range = b - a;
    a = fmodf(a, OCC_PI2);
    if (a < -OCC_PI) a += OCC_PI2;
    f32 smin[2];
    f32 smax[2];
    u32 ns = 1u;
    smin[0] = a;
    smax[0] = a + range;
    if (smax[0] > OCC_PI) {
        smin[1] = -OCC_PI;
        smax[1] = smax[0] - OCC_PI2;
        smax[0] = OCC_PI;
        ++ns;
    }
    for (u32 k = 0u; k < ns; ++k) {
        for (u32 i = 0u; i < count;) {
            if (occ_overlap(smin[k], smax[k], spans[i].smin, spans[i].smax, 0.0001f)) {
                smin[k] = smin[k] < spans[i].smin ? smin[k] : spans[i].smin;
                smax[k] = smax[k] > spans[i].smax ? smax[k] : spans[i].smax;
                for (u32 j = i; j + 1u < count; ++j) spans[j] = spans[j + 1u];
                count--;
            } else {
                ++i;
            }
        }
        u32 at = count;
        for (u32 i = 0u; i < count; ++i) {
            if (spans[i].smin > smax[k]) {
                at = i;
                break;
            }
        }
        if (count >= BREAK_STEER_OCCUPANCY_MAX_SPANS) return BREAK_NAV_OVERLOAD;
        for (u32 j = count; j > at; --j) spans[j] = spans[j - 1u];
        spans[at].smin = smin[k];
        spans[at].smax = smax[k];
        count++;
    }
    memcpy(o->spans, spans, sizeof(spans));
    o->span_count = count;
    return BREAK_NAV_OK;
}

BreakNavError break_steer_occupancy_reset(BreakSteerOccupancy *occupancy, Vec3 center,
                                          Vec3 forward, f32 radius) {
    if (!occupancy || !finite3(center) || !finite3(forward) || !isfinite(radius) ||
        !(radius > 0.0f)) {
        return BREAK_NAV_INVALID;
    }
    f32 len2 = forward.e[0] * forward.e[0] + forward.e[2] * forward.e[2];
    if (!(len2 > 0.0f) || !isfinite(len2)) return BREAK_NAV_INVALID;
    f32 inv = 1.0f / sqrtf(len2);
    memset(occupancy, 0, sizeof(*occupancy));
    occupancy->center = center;
    occupancy->axis_x = vec3(forward.e[0] * inv, 0.0f, forward.e[2] * inv);
    /* reference (fwd.y, -fwd.x) in Z-up, with Break (x, -z, y) */
    occupancy->axis_y = vec3(-occupancy->axis_x.e[2], 0.0f, occupancy->axis_x.e[0]);
    occupancy->radius = radius;
    return BREAK_NAV_OK;
}

BreakNavError break_steer_occupancy_nearest(const BreakSteerOccupancy *occupancy, Vec3 direction,
                                            f32 *bias, Vec3 *out_direction) {
    if (!occupancy || !bias || !out_direction || !finite3(direction) || !isfinite(*bias)) {
        return BREAK_NAV_INVALID;
    }
    f32 x, y;
    occ_local(occupancy, direction, &x, &y);
    f32 a = atan2f(y, x);
    for (u32 i = 0u; i < occupancy->span_count; ++i) {
        const BreakSteerOccupancySpan *span = &occupancy->spans[i];
        if (a >= span->smin && a <= span->smax) {
            f32 w0 = a - span->smin;
            f32 w1 = span->smax - a;
            if (*bias < -0.1f) w0 *= 0.4f;
            else if (*bias > 0.1f) w1 *= 0.4f;
            else w1 *= 0.75f;
            if (w0 < w1) {
                a = span->smin;
                *bias = -1.0f;
            } else {
                a = span->smax;
                *bias = 1.0f;
            }
            f32 c = cosf(a);
            f32 s = sinf(a);
            *out_direction = vec3(occupancy->axis_x.e[0] * c + occupancy->axis_y.e[0] * s,
                                  occupancy->axis_x.e[1] * c + occupancy->axis_y.e[1] * s,
                                  occupancy->axis_x.e[2] * c + occupancy->axis_y.e[2] * s);
            return BREAK_NAV_OK;
        }
    }
    *bias = 0.0f;
    *out_direction = direction;
    return BREAK_NAV_OK;
}

BreakNavError break_steer_occupancy_add_circle(BreakSteerOccupancy *occupancy, Vec3 position,
                                               f32 radius) {
    if (!occupancy || !finite3(position) || !isfinite(radius) || !(radius > 0.0f)) {
        return BREAK_NAV_INVALID;
    }
    f32 x, y;
    occ_local(occupancy, vec3_sub(position, occupancy->center), &x, &y);
    f32 dist = sqrtf(x * x + y * y);
    if (dist > occupancy->radius + radius) return BREAK_NAV_OK;
    f32 a = atan2f(y, x);
    if (dist < radius) return occ_add_span(occupancy, a - OCC_PI / 2.0f, a + OCC_PI / 2.0f);
    f32 ra = asinf(occ_clamp(radius / dist, -1.0f, 1.0f));
    if (dist > occupancy->radius) {
        f32 ss = (dist - occupancy->radius) / radius;
        ss = ss * ss * ss;
        ra *= 1.0f - ss;
    }
    return occ_add_span(occupancy, a - ra, a + ra);
}

BreakNavError break_steer_occupancy_add_direction(BreakSteerOccupancy *occupancy,
                                                  Vec3 direction) {
    if (!occupancy || !finite3(direction)) return BREAK_NAV_INVALID;
    f32 x, y;
    occ_local(occupancy, direction, &x, &y);
    f32 a = atan2f(y, x);
    return occ_add_span(occupancy, a - OCC_PI / 2.0f, a + OCC_PI / 2.0f);
}

BreakNavError break_steer_occupancy_add_line(BreakSteerOccupancy *occupancy, Vec3 p0, Vec3 p1) {
    if (!occupancy || !finite3(p0) || !finite3(p1)) return BREAK_NAV_INVALID;
    /* IntersectSegmentCircle in the plane, reference (x, y) = Break (x, -z) */
    f32 dx = p1.e[0] - p0.e[0];
    f32 dy = -(p1.e[2] - p0.e[2]);
    f32 qa = dx * dx + dy * dy;
    if (!(qa > 0.0f)) return BREAK_NAV_INVALID;
    f32 pdx = p0.e[0] - occupancy->center.e[0];
    f32 pdy = -(p0.e[2] - occupancy->center.e[2]);
    f32 qb = (dx * pdx + dy * pdy) * 2.0f;
    f32 qc = pdx * pdx + pdy * pdy - occupancy->radius * occupancy->radius;
    f32 desc = qb * qb - 4.0f * qa * qc;
    if (!(desc >= 0.0f)) return BREAK_NAV_OK;
    desc = sqrtf(desc);
    f32 t0 = (-qb - desc) / (2.0f * qa);
    f32 t1 = (-qb + desc) / (2.0f * qa);
    if ((t0 < 0.0f && t1 < 0.0f) || (t0 > 1.0f && t1 > 1.0f)) return BREAK_NAV_OK;
    if (t0 < 0.0f) t0 = 0.0f;
    if (t1 > 1.0f) t1 = 1.0f;
    Vec3 dir = vec3_sub(p1, p0);
    Vec3 q0 = vec3_add(p0, vec3_scale(dir, t0));
    Vec3 q1 = vec3_add(p0, vec3_scale(dir, t1));
    /* AddAndMergeSegment */
    f32 x, y;
    occ_local(occupancy, vec3_sub(q0, occupancy->center), &x, &y);
    f32 a = atan2f(y, x);
    occ_local(occupancy, vec3_sub(q1, occupancy->center), &x, &y);
    f32 b = atan2f(y, x);
    f32 range = b - a;
    if (range > OCC_PI) range -= OCC_PI2;
    if (range < -OCC_PI) range += OCC_PI2;
    b = a + range;
    if (a > b) {
        f32 t = a;
        a = b;
        b = t;
    }
    return occ_add_span(occupancy, a, b);
}

static f32 occ_len3(Vec3 v) {
    return sqrtf(v.e[0] * v.e[0] + v.e[1] * v.e[1] + v.e[2] * v.e[2]);
}

static bool occ_vehicle_valid(const BreakSteerOccupancyNeighbor *n) {
    if (!finite3(n->axis_right) || !finite3(n->axis_forward) || !finite3(n->axis_up) ||
        !finite3(n->local_min) || !finite3(n->local_max)) {
        return false;
    }
    for (u32 a = 0u; a < 3u; ++a) {
        if (n->local_min.e[a] > n->local_max.e[a]) return false;
    }
    f32 h = n->axis_forward.e[0] * n->axis_forward.e[0] +
            n->axis_forward.e[2] * n->axis_forward.e[2];
    return h > 0.0f && isfinite(h);
}

/* GetFloorRectangleFromOrientedBox, then the NavigateAroundObjects vehicle
 * branch: extend by velocity*0.25 along each axis, grow by self_rad, and
 * either block the half plane towards the centre (agent within 0.1 of the
 * rectangle) or block its four edges. */
static BreakNavError occ_add_vehicle(BreakSteerOccupancy *o, const BreakSteerOccupancyNeighbor *n,
                                     f32 self_rad) {
    f32 inv = 1.0f / sqrtf(n->axis_forward.e[0] * n->axis_forward.e[0] +
                           n->axis_forward.e[2] * n->axis_forward.e[2]);
    Vec3 u = vec3(n->axis_forward.e[0] * inv, 0.0f, n->axis_forward.e[2] * inv);
    /* reference axisv = (u.y, -u.x) with reference (x, y) = Break (x, -z) */
    Vec3 v = vec3(-u.e[2], 0.0f, u.e[0]);
    f32 umin = FLT_MAX, umax = -FLT_MAX, vmin = FLT_MAX, vmax = -FLT_MAX;
    for (u32 i = 0u; i < 8u; ++i) {
        f32 lx = (i & 1u) ? n->local_max.e[0] : n->local_min.e[0];
        f32 ly = (i & 2u) ? n->local_max.e[1] : n->local_min.e[1];
        f32 lz = (i & 4u) ? n->local_max.e[2] : n->local_min.e[2];
        Vec3 c = vec3_add(vec3_add(vec3_scale(n->axis_right, lx), vec3_scale(n->axis_forward, ly)),
                          vec3_scale(n->axis_up, lz));
        f32 du = u.e[0] * c.e[0] + u.e[2] * c.e[2];
        f32 dv = v.e[0] * c.e[0] + v.e[2] * c.e[2];
        umin = du < umin ? du : umin;
        umax = du > umax ? du : umax;
        vmin = dv < vmin ? dv : vmin;
        vmax = dv > vmax ? dv : vmax;
    }
    f32 speedu = (u.e[0] * n->velocity.e[0] + u.e[2] * n->velocity.e[2]) * 0.25f;
    f32 speedv = (v.e[0] * n->velocity.e[0] + v.e[2] * n->velocity.e[2]) * 0.25f;
    if (speedu > 0.0f) umax += speedu; else umin += speedu;
    if (speedv > 0.0f) vmax += speedv; else vmin += speedv;
    umin -= self_rad;
    vmin -= self_rad;
    umax += self_rad;
    vmax += self_rad;
    Vec3 rect[4];
    f32 us[4] = {umin, umax, umax, umin};
    f32 vs[4] = {vmin, vmin, vmax, vmax};
    for (u32 i = 0u; i < 4u; ++i) {
        rect[i] = vec3_add(vec3_add(n->position, vec3_scale(u, us[i])), vec3_scale(v, vs[i]));
        rect[i].e[1] = o->center.e[1];
    }
    Vec3 rel = vec3_sub(o->center, n->position);
    f32 x = u.e[0] * rel.e[0] + u.e[2] * rel.e[2];
    f32 y = v.e[0] * rel.e[0] + v.e[2] * rel.e[2];
    const f32 eps = 0.1f;
    if (x >= umin - eps && x <= umax + eps && y >= vmin - eps && y <= vmax + eps) {
        return break_steer_occupancy_add_direction(o, vec3_sub(n->position, o->center));
    }
    u32 last = 3u;
    for (u32 j = 0u; j < 4u; ++j) {
        if (rect[last].e[0] != rect[j].e[0] || rect[last].e[2] != rect[j].e[2]) {
            BreakNavError e = break_steer_occupancy_add_line(o, rect[last], rect[j]);
            if (e != BREAK_NAV_OK) return e;
        }
        last = j;
    }
    return BREAK_NAV_OK;
}

BreakNavError break_steer_occupancy_step(BreakSteerOccupancyState *state,
                                         const BreakSteerOccupancyAgent *agent,
                                         const BreakSteerOccupancyNeighbor *neighbors,
                                         u32 count, f32 dt, BreakSteerOccupancyResult *out) {
    if (!state || !agent || !out || (count > 0u && !neighbors) ||
        count > BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS || !isfinite(dt) || dt < 0.0f ||
        !isfinite(state->bias) || !isfinite(state->adjust_time) ||
        !finite3(agent->position) || !finite3(agent->body_dir) || !finite3(agent->move_dir) ||
        !isfinite(agent->desired_speed) || !isfinite(agent->min_speed) ||
        !isfinite(agent->path_radius) || agent->path_radius < 0.0f ||
        !isfinite(agent->avoidance_radius) || !(agent->avoidance_radius > 0.0f)) {
        return BREAK_NAV_INVALID;
    }
    for (u32 i = 0u; i < count; ++i) {
        const BreakSteerOccupancyNeighbor *n = &neighbors[i];
        if (!finite3(n->position) || !finite3(n->body_dir) || !finite3(n->velocity) ||
            !isfinite(n->path_radius) || n->path_radius < 0.0f ||
            (n->vehicle && !occ_vehicle_valid(n))) {
            return BREAK_NAV_INVALID;
        }
    }
    out->move_dir = agent->move_dir;
    out->desired_speed = agent->desired_speed;
    out->steering = false;
    if (!(occ_len3(agent->move_dir) > 0.01f) || !(agent->desired_speed > 0.01f)) {
        return BREAK_NAV_OK;
    }
    BreakSteerOccupancy occupancy;
    if (break_steer_occupancy_reset(&occupancy, agent->position, agent->body_dir,
                                    agent->avoidance_radius * 2.0f) != BREAK_NAV_OK) {
        return BREAK_NAV_INVALID;
    }
    f32 rad_scale = 1.0f - occ_clamp(state->adjust_time - 1.0f, 0.0f, 1.0f);
    f32 self_rad = agent->path_radius * rad_scale;
    for (u32 i = 0u; i < count; ++i) {
        const BreakSteerOccupancyNeighbor *n = &neighbors[i];
        if (n->vehicle) {
            BreakNavError e = occ_add_vehicle(&occupancy, n, self_rad);
            if (e != BREAK_NAV_OK) return e;
            continue;
        }
        f32 combined = self_rad + n->path_radius;
        if (!(combined > 0.0f)) continue;
        /* right = normalize(bodyDir.y, -bodyDir.x) in the reference frame;
         * with reference (x, y) = Break (x, -z) this is (-dir.z, 0, dir.x). */
        f32 rx = -n->body_dir.e[2];
        f32 rz = n->body_dir.e[0];
        f32 rl2 = rx * rx + rz * rz;
        f32 inv = rl2 > 0.0f ? 1.0f / sqrtf(rl2) : 0.0f;
        Vec3 right = vec3(rx * inv, 0.0f, rz * inv);
        BreakNavError e = break_steer_occupancy_add_circle(&occupancy, n->position, combined);
        if (e != BREAK_NAV_OK) return e;
        Vec3 v = n->velocity;
        if (v.e[0] * v.e[0] + v.e[1] * v.e[1] + v.e[2] * v.e[2] > 0.1f * 0.1f) {
            Vec3 predicted = vec3_add(vec3_add(n->position, vec3_scale(v, 0.25f)),
                                      vec3_scale(right, n->path_radius * 0.3f));
            e = break_steer_occupancy_add_circle(&occupancy, predicted, combined);
            if (e != BREAK_NAV_OK) return e;
        }
    }
    f32 bias = state->bias;
    Vec3 old_dir = agent->move_dir;
    Vec3 new_dir;
    if (break_steer_occupancy_nearest(&occupancy, old_dir, &bias, &new_dir) != BREAK_NAV_OK) {
        return BREAK_NAV_INVALID;
    }
    f32 adjust = state->adjust_time;
    f32 speed = agent->desired_speed;
    bool steering = fabsf(bias) > 0.1f;
    if (steering) {
        f32 d = old_dir.e[0] * new_dir.e[0] + old_dir.e[1] * new_dir.e[1] +
                old_dir.e[2] * new_dir.e[2];
        f32 slowdown = 1.0f - (d + 1.0f) * 0.5f;
        speed += (agent->min_speed - speed) * slowdown;
        if (slowdown > 0.1f) adjust += dt;
    } else {
        adjust -= dt;
    }
    state->bias = bias;
    state->adjust_time = occ_clamp(adjust, 0.0f, 3.0f);
    out->move_dir = new_dir;
    out->desired_speed = speed;
    out->steering = steering;
    return BREAK_NAV_OK;
}

BreakNavError break_steer_occupancy_gather(BreakSteerOccupancyGather *gather, bool enabled,
                                           f64 now, Vec3 position, Vec3 path_end,
                                           const BreakSteerOccupancyCandidate *candidates,
                                           u32 count, bool *out_gathered) {
    if (!gather || !out_gathered || (count > 0u && !candidates) || !isfinite(now) ||
        !finite3(position) || !finite3(path_end)) {
        return BREAK_NAV_INVALID;
    }
    for (u32 i = 0u; i < count; ++i) {
        const BreakSteerOccupancyCandidate *c = &candidates[i];
        if (!finite3(c->neighbor.position) || !finite3(c->neighbor.body_dir) ||
            !finite3(c->neighbor.velocity) || !isfinite(c->neighbor.path_radius) ||
            c->neighbor.path_radius < 0.0f || !isfinite(c->radius) || c->radius < 0.0f ||
            !isfinite(c->bottom) || !isfinite(c->top)) {
            return BREAK_NAV_INVALID;
        }
    }
    bool due = enabled && (now - gather->last_time > 0.5 || !gather->last_enabled);
    *out_gathered = false;
    if (due) {
        Vec3 to_end = vec3_sub(path_end, position);
        f32 radius = occ_len3(to_end);
        if (radius > 2.5f) radius = 2.5f;
        f32 bottom = position.e[1];
        f32 top = position.e[1] + 2.5f;
        u32 kept = 0u;
        for (u32 i = 0u; i < count && kept < BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS; ++i) {
            const BreakSteerOccupancyCandidate *c = &candidates[i];
            if (c->is_self || c->top < bottom || c->bottom > top) continue;
            f32 dx = c->neighbor.position.e[0] - position.e[0];
            f32 dz = c->neighbor.position.e[2] - position.e[2];
            f32 reach = radius + c->radius;
            if (dx * dx + dz * dz > reach * reach) continue;
            gather->neighbors[kept++] = c->neighbor;
        }
        gather->count = kept;
        gather->last_time = now;
        *out_gathered = true;
    }
    gather->last_enabled = enabled;
    return BREAK_NAV_OK;
}

typedef enum {
    OCC_OT_UNKNOWN = 0,
    OCC_OT_CONTROLLED,
    OCC_OT_AGENTSMALL,
    OCC_OT_AGENTMED
} OccObjectType;

static OccObjectType occ_object_type(BreakSteerObjectKind kind) {
    switch (kind) {
    case BREAK_STEER_OBJECT_CONTROLLED: return OCC_OT_CONTROLLED;
    case BREAK_STEER_OBJECT_PUPPET: return OCC_OT_AGENTSMALL;
    case BREAK_STEER_OBJECT_VEHICLE: return OCC_OT_AGENTMED;
    default: return OCC_OT_UNKNOWN;
    }
}

bool break_steer_nav_interaction(BreakSteerObjectKind navigator,
                                 const BreakSteerObstacleInfo *obstacle) {
    if (!obstacle || !obstacle->has_proxy || obstacle->linked_vehicle) return false;
    OccObjectType navigator_ot = occ_object_type(navigator);
    OccObjectType obstacle_ot = occ_object_type(obstacle->kind);
    switch (navigator_ot) {
    case OCC_OT_AGENTSMALL:
        return true;
    case OCC_OT_AGENTMED:
        return obstacle->hostile ? obstacle_ot >= navigator_ot : true;
    default:
        return false;
    }
}
