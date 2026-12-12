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
TEST_MAIN_END()
