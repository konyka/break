#include "test_framework.h"
#include <ai/break_ai.h>
#include <math.h>

#define PI_F 3.14159265358979323846f

static BreakSteerOccupancy reset_forward_x(f32 radius) {
    BreakSteerOccupancy occupancy;
    memset(&occupancy, 0xff, sizeof(occupancy));
    if (break_steer_occupancy_reset(&occupancy, vec3(0, 0, 0), vec3(1, 0, 0), radius) !=
        BREAK_NAV_OK) {
        occupancy.span_count = 0xffffffffu;
    }
    return occupancy;
}

/* CAIRadialOccypancy::Reset flattens and normalizes the forward axis; the
 * side axis is (fwd.y, -fwd.x) in the reference Z-up frame, which is
 * (-fwd.z, 0, fwd.x) in Break's Y-up frame. */
TEST(occupancy_reset_builds_horizontal_axes) {
    BreakSteerOccupancy occupancy;
    ASSERT_EQ(break_steer_occupancy_reset(&occupancy, vec3(1, 2, 3), vec3(0, 5, 2), 4.0f),
              BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 0u);
    ASSERT_FLOAT_EQ(occupancy.axis_x.e[0], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(occupancy.axis_x.e[1], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(occupancy.axis_x.e[2], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.axis_y.e[0], -1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.axis_y.e[2], 0.0f, 0.0f);
    ASSERT_EQ(break_steer_occupancy_reset(&occupancy, vec3(0, 0, 0), vec3(0, 1, 0), 1.0f),
              BREAK_NAV_INVALID);
    ASSERT_EQ(break_steer_occupancy_reset(&occupancy, vec3(0, 0, 0), vec3(1, 0, 0), NAN),
              BREAK_NAV_INVALID);
    ASSERT_EQ(break_steer_occupancy_reset(NULL, vec3(0, 0, 0), vec3(1, 0, 0), 1.0f),
              BREAK_NAV_INVALID);
}

/* With no span the direction comes back unchanged and the bias is cleared. */
TEST(occupancy_free_direction_is_unchanged) {
    BreakSteerOccupancy occupancy = reset_forward_x(2.0f);
    f32 bias = 1.0f;
    Vec3 out;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(0.3f, 0.7f, -0.2f), &bias, &out),
              BREAK_NAV_OK);
    ASSERT_EQ(out.e[0], 0.3f);
    ASSERT_EQ(out.e[1], 0.7f);
    ASSERT_EQ(out.e[2], -0.2f);
    ASSERT_EQ(bias, 0.0f);
}

/* AddObstructionCircle at distance 2, radius 1, map radius 2: the span is
 * a +- asin(1/2). GetNearestUnoccupiedDirection with bias 0 scales the right
 * width by 0.75 and turns to smax; bias -1 scales the left width by 0.4 and
 * keeps smin; bias +1 scales the right width by 0.4 and keeps smax. */
TEST(occupancy_circle_span_and_bias_choice) {
    BreakSteerOccupancy occupancy = reset_forward_x(2.0f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(2, 0, 0), 1.0f), BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 1u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -PI_F / 6.0f, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, PI_F / 6.0f, 1e-6f);
    f32 bias = 0.0f;
    Vec3 out;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(1, 0, 0), &bias, &out),
              BREAK_NAV_OK);
    ASSERT_EQ(bias, 1.0f);
    ASSERT_FLOAT_EQ(out.e[0], cosf(PI_F / 6.0f), 1e-6f);
    ASSERT_FLOAT_EQ(out.e[1], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(out.e[2], 0.5f, 1e-6f);
    bias = -1.0f;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(1, 0, 0), &bias, &out),
              BREAK_NAV_OK);
    ASSERT_EQ(bias, -1.0f);
    ASSERT_FLOAT_EQ(out.e[2], -0.5f, 1e-6f);
    bias = 1.0f;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(1, 0, 0), &bias, &out),
              BREAK_NAV_OK);
    ASSERT_EQ(bias, 1.0f);
    ASSERT_FLOAT_EQ(out.e[2], 0.5f, 1e-6f);
    /* a direction at angle 0.4 is nearer smax even with the left bias:
     * w0 = 0.4+pi/6 times 0.4 = 0.3694 > w1 = pi/6-0.4 = 0.1236 */
    bias = -1.0f;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(cosf(0.4f), 0, sinf(0.4f)), &bias,
                                            &out), BREAK_NAV_OK);
    ASSERT_EQ(bias, 1.0f);
    ASSERT_FLOAT_EQ(out.e[2], 0.5f, 1e-6f);
}

/* With bias 0 only the right width is scaled by 0.75: at angle -0.05 the
 * plain widths favour smin (0.4736 < 0.5736) but 0.75 * 0.5736 = 0.4302
 * turns to smax. */
TEST(occupancy_zero_bias_prefers_the_right_edge) {
    BreakSteerOccupancy occupancy = reset_forward_x(2.0f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(2, 0, 0), 1.0f), BREAK_NAV_OK);
    f32 bias = 0.0f;
    Vec3 out;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(cosf(-0.05f), 0, sinf(-0.05f)),
                                            &bias, &out), BREAK_NAV_OK);
    ASSERT_EQ(bias, 1.0f);
    ASSERT_FLOAT_EQ(out.e[2], 0.5f, 1e-6f);
    bias = 0.0f;
    ASSERT_EQ(break_steer_occupancy_nearest(&occupancy, vec3(cosf(-0.2f), 0, sinf(-0.2f)),
                                            &bias, &out), BREAK_NAV_OK);
    ASSERT_EQ(bias, -1.0f);
    ASSERT_FLOAT_EQ(out.e[2], -0.5f, 1e-6f);
}

/* Beyond the map radius the half-angle fades by 1 - ((dist-R)/r)^3; a
 * circle out of reach adds nothing; one that holds the centre adds a half
 * circle around its direction. */
TEST(occupancy_circle_falloff_reach_and_containment) {
    BreakSteerOccupancy occupancy = reset_forward_x(1.5f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(2, 0, 0), 1.0f), BREAK_NAV_OK);
    f32 ra = asinf(0.5f) * (1.0f - 0.125f);
    ASSERT_EQ(occupancy.span_count, 1u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, ra, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -ra, 1e-6f);

    occupancy = reset_forward_x(1.5f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(0, 0, 3.0f), 1.0f), BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 0u);

    occupancy = reset_forward_x(1.5f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(0, 0, 0.5f), 1.0f), BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 1u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, PI_F, 1e-6f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(NAN, 0, 0), 1.0f),
              BREAK_NAV_INVALID);
    ASSERT_EQ(occupancy.span_count, 1u);
}

/* AddObstructionDirection behind the agent spans [pi/2, 3pi/2]; the merge
 * splits it at +-pi and keeps the list sorted. */
TEST(occupancy_direction_wraps_at_pi) {
    BreakSteerOccupancy occupancy = reset_forward_x(2.0f);
    ASSERT_EQ(break_steer_occupancy_add_direction(&occupancy, vec3(-1, 0, 0)), BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 2u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -PI_F, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, -PI_F / 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[1].smin, PI_F / 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[1].smax, PI_F, 1e-6f);
}

/* A span starting below -pi is moved up by 2pi before the split: a half
 * circle towards angle -2.5 starts at -4.07 and becomes [2.21, pi] plus
 * [-pi, -0.93]. */
TEST(occupancy_span_below_minus_pi_wraps) {
    BreakSteerOccupancy occupancy = reset_forward_x(2.0f);
    ASSERT_EQ(break_steer_occupancy_add_direction(&occupancy, vec3(cosf(-2.5f), 0, sinf(-2.5f))),
              BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 2u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -PI_F, 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, -2.5f + PI_F / 2.0f, 1e-5f);
    ASSERT_FLOAT_EQ(occupancy.spans[1].smin, -2.5f - PI_F / 2.0f + 2.0f * PI_F, 1e-5f);
    ASSERT_FLOAT_EQ(occupancy.spans[1].smax, PI_F, 1e-6f);
}

/* Overlapping obstructions merge into one span; disjoint ones stay sorted. */
TEST(occupancy_spans_merge_and_stay_sorted) {
    BreakSteerOccupancy occupancy = reset_forward_x(4.0f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(0, 0, 3.0f), 1.0f), BREAK_NAV_OK);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(0, 0, -3.0f), 1.0f), BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 2u);
    ASSERT_TRUE(occupancy.spans[0].smax < occupancy.spans[1].smin);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -PI_F / 2.0f - asinf(1.0f / 3.0f), 1e-6f);
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(3.0f, 0, 0), 2.9f), BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 1u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -PI_F / 2.0f - asinf(1.0f / 3.0f), 1e-6f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, PI_F / 2.0f + asinf(1.0f / 3.0f), 1e-6f);
}

/* AddObstructionLine clips the segment to the map circle before taking its
 * end angles: x = 1 across a radius-2 map gives +-pi/3. */
TEST(occupancy_line_is_clipped_to_the_map) {
    BreakSteerOccupancy occupancy = reset_forward_x(2.0f);
    ASSERT_EQ(break_steer_occupancy_add_line(&occupancy, vec3(1, 0, -5), vec3(1, 0, 5)),
              BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 1u);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smin, -PI_F / 3.0f, 1e-5f);
    ASSERT_FLOAT_EQ(occupancy.spans[0].smax, PI_F / 3.0f, 1e-5f);
    occupancy = reset_forward_x(2.0f);
    ASSERT_EQ(break_steer_occupancy_add_line(&occupancy, vec3(3, 0, -5), vec3(3, 0, 5)),
              BREAK_NAV_OK);
    ASSERT_EQ(break_steer_occupancy_add_line(&occupancy, vec3(1, 0, 3), vec3(1, 0, 5)),
              BREAK_NAV_OK);
    ASSERT_EQ(occupancy.span_count, 0u);
    ASSERT_EQ(break_steer_occupancy_add_line(&occupancy, vec3(1, 0, 1), vec3(1, 0, 1)),
              BREAK_NAV_INVALID);
}

/* The span table has a fixed capacity; a merge that would exceed it fails
 * and leaves the table unchanged. */
TEST(occupancy_capacity_is_transactional) {
    BreakSteerOccupancy occupancy = reset_forward_x(100.0f);
    u32 added = 0u;
    for (u32 i = 0u; i < BREAK_STEER_OCCUPANCY_MAX_SPANS; ++i) {
        f32 a = -PI_F + 0.05f + (f32)i * (2.0f * PI_F - 0.1f) / (f32)BREAK_STEER_OCCUPANCY_MAX_SPANS;
        ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy,
                                                   vec3(50.0f * cosf(a), 0, 50.0f * sinf(a)),
                                                   0.01f), BREAK_NAV_OK);
        added++;
    }
    ASSERT_EQ(occupancy.span_count, added);
    BreakSteerOccupancy before = occupancy;
    ASSERT_EQ(break_steer_occupancy_add_circle(&occupancy, vec3(50.0f, 0, 0.6f), 0.01f),
              BREAK_NAV_OVERLOAD);
    ASSERT_EQ(memcmp(&before, &occupancy, sizeof(occupancy)), 0);
}

static BreakSteerOccupancyAgent step_agent(void) {
    BreakSteerOccupancyAgent agent;
    memset(&agent, 0, sizeof(agent));
    agent.position = vec3(0, 0, 0);
    agent.body_dir = vec3(1, 0, 0);
    agent.move_dir = vec3(1, 0, 0);
    agent.desired_speed = 4.0f;
    agent.min_speed = 1.0f;
    agent.path_radius = 0.5f;
    agent.avoidance_radius = 1.5f;
    return agent;
}

/* CPuppet::NavigateAroundObjects with a free path: the move direction and
 * speed are unchanged, bias stays 0 and the adjust time decays. */
TEST(occupancy_step_free_path_keeps_direction) {
    BreakSteerOccupancyState state = {0.0f, 0.5f};
    BreakSteerOccupancyAgent agent = step_agent();
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, NULL, 0u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_FALSE(result.steering);
    ASSERT_EQ(result.move_dir.e[0], 1.0f);
    ASSERT_EQ(result.move_dir.e[2], 0.0f);
    ASSERT_EQ(result.desired_speed, 4.0f);
    ASSERT_EQ(state.bias, 0.0f);
    ASSERT_FLOAT_EQ(state.adjust_time, 0.4f, 1e-6f);
}

/* A static neighbour ahead blocks asin((r+r)/d) on each side: path radius
 * 0.5 each, distance 2 gives +-pi/6. With bias 0 the agent turns to smax
 * (+pi/6), bias becomes +1, the speed slows by (1 - (cos(pi/6)+1)/2)
 * towards the minimum and, since that slowdown is under 0.1, the adjust
 * time is kept (only a free path decays it). */
TEST(occupancy_step_static_neighbour_turns_and_slows) {
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    BreakSteerOccupancyNeighbor neighbour;
    memset(&neighbour, 0, sizeof(neighbour));
    neighbour.position = vec3(2, 0, 0);
    neighbour.body_dir = vec3(-1, 0, 0);
    neighbour.path_radius = 0.5f;
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_TRUE(result.steering);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], cosf(PI_F / 6.0f), 1e-6f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], 0.5f, 1e-6f);
    f32 slowdown = 1.0f - (cosf(PI_F / 6.0f) + 1.0f) * 0.5f;
    ASSERT_FLOAT_EQ(result.desired_speed, 4.0f + (1.0f - 4.0f) * slowdown, 1e-5f);
    ASSERT_EQ(state.adjust_time, 0.0f);
}

/* Past 1 s the agent's own radius shrinks by 1 - clamp(t - 1, 0, 1); a
 * slowdown over 0.1 grows the adjust time by dt, clamped to 3. */
TEST(occupancy_step_adjust_time_grows_and_shrinks_radius) {
    BreakSteerOccupancyState state = {0.0f, 2.95f};
    BreakSteerOccupancyAgent agent = step_agent();
    BreakSteerOccupancyNeighbor neighbour;
    memset(&neighbour, 0, sizeof(neighbour));
    neighbour.position = vec3(1.2f, 0, 0);
    neighbour.body_dir = vec3(-1, 0, 0);
    neighbour.path_radius = 0.5f;
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    /* adjust 2.95 gives radScale 0, so only the neighbour's 0.5 counts:
     * asin(0.5/1.2) */
    f32 ra = asinf(0.5f / 1.2f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(ra), 1e-5f);
    f32 slowdown = 1.0f - (cosf(ra) + 1.0f) * 0.5f;
    ASSERT_TRUE(slowdown < 0.1f);
    /* steering with a slowdown under 0.1 keeps the adjust time */
    ASSERT_FLOAT_EQ(state.adjust_time, 2.95f, 0.0f);

    state.adjust_time = 0.0f;
    state.bias = 0.0f;
    neighbour.position = vec3(0.9f, 0, 0);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.5f, &result),
              BREAK_NAV_OK);
    /* distance 0.9 < 1.0: the neighbour holds the centre, a half circle
     * turns the agent by pi/2 and the slowdown is 0.5 */
    ASSERT_FLOAT_EQ(result.move_dir.e[2], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(result.desired_speed, 4.0f + (1.0f - 4.0f) * 0.5f, 1e-5f);
    ASSERT_FLOAT_EQ(state.adjust_time, 0.5f, 1e-6f);
    state.adjust_time = 2.9f;
    neighbour.position = vec3(0.4f, 0, 0);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.5f, &result),
              BREAK_NAV_OK);
    ASSERT_EQ(state.adjust_time, 3.0f);
}

/* A neighbour moving faster than 0.1 m/s adds a second circle at
 * pos + v*0.25 + right*r*0.3, right = (bodyDir.y, -bodyDir.x) in the
 * reference frame. */
TEST(occupancy_step_moving_neighbour_adds_predicted_circle) {
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    agent.move_dir = vec3(0, 0, 1);
    BreakSteerOccupancyNeighbor neighbour;
    memset(&neighbour, 0, sizeof(neighbour));
    neighbour.position = vec3(2, 0, 0);
    neighbour.body_dir = vec3(1, 0, 0);
    neighbour.path_radius = 0.5f;
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_FALSE(result.steering);
    neighbour.velocity = vec3(-8.0f, 0, 8.0f);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    /* the second circle sits at pos + v*0.25 = (0, 0, 2) plus right*0.15,
     * where right = (bodyDir.y, -bodyDir.x) in the reference frame is
     * (0, 0, 1) here: (0, 0, 2.15), which blocks the +z move direction */
    BreakSteerOccupancy expected;
    ASSERT_EQ(break_steer_occupancy_reset(&expected, vec3(0, 0, 0), vec3(1, 0, 0), 3.0f),
              BREAK_NAV_OK);
    ASSERT_EQ(break_steer_occupancy_add_circle(&expected, vec3(2, 0, 0), 1.0f), BREAK_NAV_OK);
    ASSERT_EQ(break_steer_occupancy_add_circle(&expected, vec3(0, 0, 2.15f), 1.0f), BREAK_NAV_OK);
    f32 bias = 0.0f;
    Vec3 dir;
    ASSERT_EQ(break_steer_occupancy_nearest(&expected, vec3(0, 0, 1), &bias, &dir), BREAK_NAV_OK);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], dir.e[0], 1e-6f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], dir.e[2], 1e-6f);
    ASSERT_EQ(state.bias, bias);
    ASSERT_TRUE(result.steering);
}

/* NavigateAroundObjects only steers while moving (|moveDir| > 0.01 and
 * desired speed > 0.01); invalid input fails without touching the state. */
TEST(occupancy_step_requires_motion_and_valid_input) {
    BreakSteerOccupancyState state = {1.0f, 1.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    agent.desired_speed = 0.0f;
    BreakSteerOccupancyNeighbor neighbour;
    memset(&neighbour, 0, sizeof(neighbour));
    neighbour.position = vec3(0.5f, 0, 0);
    neighbour.body_dir = vec3(1, 0, 0);
    neighbour.path_radius = 0.5f;
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_FALSE(result.steering);
    ASSERT_EQ(result.move_dir.e[0], 1.0f);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_EQ(state.adjust_time, 1.0f);
    agent = step_agent();
    agent.position = vec3(NAN, 0, 0);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, 0.1f, &result),
              BREAK_NAV_INVALID);
    agent = step_agent();
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, NULL, 1u, 0.1f, &result),
              BREAK_NAV_INVALID);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &neighbour, 1u, -1.0f, &result),
              BREAK_NAV_INVALID);
    BreakSteerOccupancyNeighbor many[BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS + 1u];
    for (u32 i = 0u; i <= BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS; ++i) many[i] = neighbour;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, many,
                                         BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS + 1u, 0.1f, &result),
              BREAK_NAV_INVALID);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_EQ(state.adjust_time, 1.0f);
}

static BreakSteerOccupancyCandidate candidate_at(f32 x, f32 z, f32 radius) {
    BreakSteerOccupancyCandidate c;
    memset(&c, 0, sizeof(c));
    c.neighbor.position = vec3(x, 0, z);
    c.neighbor.body_dir = vec3(1, 0, 0);
    c.neighbor.path_radius = radius;
    c.radius = radius;
    c.bottom = 0.0f;
    c.top = 1.8f;
    return c;
}

/* NavigateAroundObjects gathers when steering is enabled and either 0.5 s
 * passed since the last gather or steering was just enabled; the cylinder
 * radius is min(2.5, distance to the path end) and 2.5 m high. */
TEST(occupancy_gather_period_and_radius) {
    BreakSteerOccupancyGather gather;
    memset(&gather, 0, sizeof(gather));
    BreakSteerOccupancyCandidate candidates[3] = {
        candidate_at(1.0f, 0.0f, 0.4f),
        candidate_at(2.8f, 0.0f, 0.4f),
        candidate_at(0.0f, 3.5f, 0.4f),
    };
    bool gathered = false;
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 0.0, vec3(0, 0, 0), vec3(10, 0, 0),
                                           candidates, 3u, &gathered), BREAK_NAV_OK);
    ASSERT_TRUE(gathered);
    ASSERT_EQ(gather.count, 2u);
    ASSERT_EQ(gather.neighbors[0].position.e[0], 1.0f);
    ASSERT_EQ(gather.neighbors[1].position.e[0], 2.8f);
    candidates[0].neighbor.position = vec3(0.5f, 0, 0);
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 0.5, vec3(0, 0, 0), vec3(10, 0, 0),
                                           candidates, 3u, &gathered), BREAK_NAV_OK);
    ASSERT_FALSE(gathered);
    ASSERT_EQ(gather.neighbors[0].position.e[0], 1.0f);
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 0.51, vec3(0, 0, 0), vec3(1.5f, 0, 0),
                                           candidates, 3u, &gathered), BREAK_NAV_OK);
    ASSERT_TRUE(gathered);
    ASSERT_EQ(gather.count, 1u);
    ASSERT_EQ(gather.neighbors[0].position.e[0], 0.5f);
    /* steering off: nothing gathered, list kept; turning it on regathers at once */
    ASSERT_EQ(break_steer_occupancy_gather(&gather, false, 0.6, vec3(0, 0, 0), vec3(10, 0, 0),
                                           candidates, 3u, &gathered), BREAK_NAV_OK);
    ASSERT_FALSE(gathered);
    ASSERT_EQ(gather.count, 1u);
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 0.62, vec3(0, 0, 0), vec3(10, 0, 0),
                                           candidates, 3u, &gathered), BREAK_NAV_OK);
    ASSERT_TRUE(gathered);
    ASSERT_EQ(gather.count, 2u);
}

/* The cylinder spans the agent position to 2.5 m above it; a candidate
 * whose vertical extent misses it, or that is the agent itself, is skipped,
 * and at most 10 are kept in candidate order. */
TEST(occupancy_gather_height_self_and_cap) {
    BreakSteerOccupancyGather gather;
    memset(&gather, 0, sizeof(gather));
    BreakSteerOccupancyCandidate candidates[13];
    for (u32 i = 0u; i < 13u; ++i) candidates[i] = candidate_at(0.1f * (f32)(i + 1u), 0, 0.3f);
    candidates[0].bottom = 2.6f;
    candidates[0].top = 4.0f;
    candidates[1].bottom = -2.0f;
    candidates[1].top = -0.1f;
    candidates[2].is_self = true;
    bool gathered = false;
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 1.0, vec3(0, 0, 0), vec3(10, 0, 0),
                                           candidates, 13u, &gathered), BREAK_NAV_OK);
    ASSERT_TRUE(gathered);
    ASSERT_EQ(gather.count, BREAK_STEER_OCCUPANCY_MAX_NEIGHBORS);
    ASSERT_FLOAT_EQ(gather.neighbors[0].position.e[0], 0.4f, 1e-6f);
    ASSERT_FLOAT_EQ(gather.neighbors[9].position.e[0], 1.3f, 1e-6f);
    candidates[3].neighbor.position = vec3(NAN, 0, 0);
    BreakSteerOccupancyGather before = gather;
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 5.0, vec3(0, 0, 0), vec3(10, 0, 0),
                                           candidates, 13u, &gathered), BREAK_NAV_INVALID);
    ASSERT_EQ(memcmp(&before, &gather, sizeof(gather)), 0);
}

/* A vehicle facing +x at (3, 0, 0): reference local x (right) maps to Break
 * +z, local y (forward) to +x. Its floor rectangle u in [-2, 2], v in
 * [-1, 1], grown by the agent radius 0.5, has a near edge at x = 0.5 for
 * z in [-1.5, 1.5]; clipped to the radius-4 map the edges block
 * +-atan(1.5 / 0.5) = +-atan(3). */
static BreakSteerOccupancyNeighbor vehicle_at(f32 x, f32 z) {
    BreakSteerOccupancyNeighbor v;
    memset(&v, 0, sizeof(v));
    v.vehicle = true;
    v.position = vec3(x, 0, z);
    v.body_dir = vec3(1, 0, 0);
    v.axis_right = vec3(0, 0, 1);
    v.axis_forward = vec3(1, 0, 0);
    v.axis_up = vec3(0, 1, 0);
    v.local_min = vec3(-1.0f, -2.0f, 0.0f);
    v.local_max = vec3(1.0f, 2.0f, 1.5f);
    return v;
}

TEST(occupancy_step_vehicle_rectangle_edges) {
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    agent.avoidance_radius = 2.0f;
    BreakSteerOccupancyNeighbor vehicle = vehicle_at(3.0f, 0.0f);
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    f32 edge = atanf(3.0f);
    ASSERT_TRUE(result.steering);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], cosf(edge), 1e-5f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(edge), 1e-5f);
}

/* The rectangle grows by a quarter of the vehicle velocity along each axis:
 * moving towards -z (axis v) by 4 m/s lowers v min by 1, so the left edge
 * reaches atan2(-2.5, 0.5); bias -1 keeps that side. */
TEST(occupancy_step_vehicle_rectangle_grows_with_velocity) {
    BreakSteerOccupancyState state = {-1.0f, 0.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    agent.avoidance_radius = 2.0f;
    BreakSteerOccupancyNeighbor vehicle = vehicle_at(3.0f, 0.0f);
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], -sinf(atanf(3.0f)), 1e-5f);
    state.bias = -1.0f;
    vehicle.velocity = vec3(0, 0, -4.0f);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    f32 edge = atan2f(-2.5f, 0.5f);
    ASSERT_EQ(state.bias, -1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], cosf(edge), 1e-5f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(edge), 1e-5f);
}

/* Asymmetric local bounds: local x (right, Break +z here) in [-3, 1].
 * Reference axisv = (u.y, -u.x) is Break +z for a +x heading, so v spans
 * [-3, 1]; grown by 0.5 the near edge covers z in [-3.5, 1.5] and bias 0
 * turns to the +z edge at atan(1.5 / 0.5), bias -1 to the -z edge. */
TEST(occupancy_step_vehicle_rectangle_side_axis_orientation) {
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    agent.avoidance_radius = 4.0f;
    BreakSteerOccupancyNeighbor vehicle = vehicle_at(3.0f, 0.0f);
    vehicle.local_min = vec3(-3.0f, -2.0f, 0.0f);
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    /* the -z edge reaches atan2(-3.5, 0.5); widths w0 = 1.429, w1 = 1.249*0.75 */
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], cosf(atanf(3.0f)), 1e-5f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(atanf(3.0f)), 1e-5f);
    state.bias = -1.0f;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    f32 left = atan2f(-3.5f, 0.5f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(left), 1e-5f);
}

/* An agent within 0.1 of the grown rectangle blocks the half plane towards
 * the vehicle centre instead of the edges; invalid vehicle data fails. */
TEST(occupancy_step_inside_vehicle_rectangle_blocks_half_plane) {
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyAgent agent = step_agent();
    agent.avoidance_radius = 2.0f;
    BreakSteerOccupancyNeighbor vehicle = vehicle_at(2.55f, 0.0f);
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], 1.0f, 1e-6f);
    state.bias = 0.0f;
    vehicle = vehicle_at(2.65f, 0.0f);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_OK);
    ASSERT_TRUE(fabsf(result.move_dir.e[2] - 1.0f) > 1e-3f);
    vehicle.local_min = vec3(2.0f, -2.0f, 0.0f);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_INVALID);
    vehicle = vehicle_at(3.0f, 0.0f);
    vehicle.axis_forward = vec3(0, 1, 0);
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &vehicle, 1u, 0.1f, &result),
              BREAK_NAV_INVALID);
}

/* CPuppet::GetNavInteraction with GetObjectType: a puppet maps to small
 * agent, a vehicle to medium; a navigator controlled outside the AI (reference AIOBJECT_PLAYER) or
 * unknown ignores everything; a small agent steers around every obstacle;
 * medium/big agents ignore smaller enemies. An obstacle linked to a vehicle
 * or without a proxy is ignored. */
TEST(occupancy_nav_interaction_follows_reference_table) {
    typedef struct {
        BreakSteerObjectKind navigator;
        BreakSteerObjectKind obstacle;
        bool hostile;
        bool expected;
    } Row;
    const Row rows[] = {
        {BREAK_STEER_OBJECT_PUPPET, BREAK_STEER_OBJECT_PUPPET, false, true},
        {BREAK_STEER_OBJECT_PUPPET, BREAK_STEER_OBJECT_PUPPET, true, true},
        {BREAK_STEER_OBJECT_PUPPET, BREAK_STEER_OBJECT_CONTROLLED, true, true},
        {BREAK_STEER_OBJECT_PUPPET, BREAK_STEER_OBJECT_VEHICLE, false, true},
        {BREAK_STEER_OBJECT_PUPPET, BREAK_STEER_OBJECT_OTHER, false, true},
        {BREAK_STEER_OBJECT_CONTROLLED, BREAK_STEER_OBJECT_PUPPET, false, false},
        {BREAK_STEER_OBJECT_OTHER, BREAK_STEER_OBJECT_PUPPET, false, false},
        {BREAK_STEER_OBJECT_VEHICLE, BREAK_STEER_OBJECT_PUPPET, false, true},
        {BREAK_STEER_OBJECT_VEHICLE, BREAK_STEER_OBJECT_PUPPET, true, false},
        {BREAK_STEER_OBJECT_VEHICLE, BREAK_STEER_OBJECT_CONTROLLED, true, false},
        {BREAK_STEER_OBJECT_VEHICLE, BREAK_STEER_OBJECT_VEHICLE, true, true},
        {BREAK_STEER_OBJECT_VEHICLE, BREAK_STEER_OBJECT_OTHER, true, false},
    };
    for (u32 i = 0u; i < sizeof(rows) / sizeof(rows[0]); ++i) {
        BreakSteerObstacleInfo info = {rows[i].obstacle, rows[i].hostile, true, false};
        ASSERT_EQ(break_steer_nav_interaction(rows[i].navigator, &info), rows[i].expected);
    }
    BreakSteerObstacleInfo linked = {BREAK_STEER_OBJECT_PUPPET, false, true, true};
    ASSERT_FALSE(break_steer_nav_interaction(BREAK_STEER_OBJECT_PUPPET, &linked));
    BreakSteerObstacleInfo no_proxy = {BREAK_STEER_OBJECT_PUPPET, false, false, false};
    ASSERT_FALSE(break_steer_nav_interaction(BREAK_STEER_OBJECT_PUPPET, &no_proxy));
    ASSERT_FALSE(break_steer_nav_interaction(BREAK_STEER_OBJECT_PUPPET, NULL));
}

TEST_MAIN_BEGIN()
    RUN_TEST(occupancy_reset_builds_horizontal_axes);
    RUN_TEST(occupancy_free_direction_is_unchanged);
    RUN_TEST(occupancy_circle_span_and_bias_choice);
    RUN_TEST(occupancy_zero_bias_prefers_the_right_edge);
    RUN_TEST(occupancy_circle_falloff_reach_and_containment);
    RUN_TEST(occupancy_direction_wraps_at_pi);
    RUN_TEST(occupancy_span_below_minus_pi_wraps);
    RUN_TEST(occupancy_spans_merge_and_stay_sorted);
    RUN_TEST(occupancy_line_is_clipped_to_the_map);
    RUN_TEST(occupancy_capacity_is_transactional);
    RUN_TEST(occupancy_step_free_path_keeps_direction);
    RUN_TEST(occupancy_step_static_neighbour_turns_and_slows);
    RUN_TEST(occupancy_step_adjust_time_grows_and_shrinks_radius);
    RUN_TEST(occupancy_step_moving_neighbour_adds_predicted_circle);
    RUN_TEST(occupancy_step_requires_motion_and_valid_input);
    RUN_TEST(occupancy_gather_period_and_radius);
    RUN_TEST(occupancy_gather_height_self_and_cap);
    RUN_TEST(occupancy_step_vehicle_rectangle_edges);
    RUN_TEST(occupancy_step_vehicle_rectangle_grows_with_velocity);
    RUN_TEST(occupancy_step_vehicle_rectangle_side_axis_orientation);
    RUN_TEST(occupancy_step_inside_vehicle_rectangle_blocks_half_plane);
    RUN_TEST(occupancy_nav_interaction_follows_reference_table);
TEST_MAIN_END()
