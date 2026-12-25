#include "test_framework.h"
#include <float.h>
#include <core/platform_thread.h>
#include <kernel/break_flow.h>
#include <kernel/break_flow_internal.h>
#include <string.h>

#define BREAK_FLOW_TESTING 1
#include "../src/kernel/break_flow_runtime.c"

typedef struct {
    World *world;
    BreakKernel *kernel;
    BreakFlowGraph *graph;
    u32 class_id;
    Entity actor;
} Fixture;

static bool fixture_make(Fixture *f) {
    memset(f, 0, sizeof(*f));
    f->world = world_create();
    if (!f->world) return false;
    world_register_component(f->world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernelConfig kernel_cfg = {0u, 2u};
    f->kernel = break_kernel_create(f->world, &kernel_cfg);
    if (!f->kernel) return false;
    ComponentType comps[1] = {BREAK_KERNEL_POSITION_COMPONENT};
    BreakKernelClassDesc cls = {"pawn", comps, 1u, NULL};
    BreakKernelSpawn spawn;
    spawn.position = vec3(1.0f, 2.0f, 3.0f);
    if (break_kernel_register_class(f->kernel, &cls, &f->class_id) != BREAK_KERNEL_OK) return false;
    spawn.class_id = f->class_id;
    if (break_kernel_spawn(f->kernel, &spawn, &f->actor) != BREAK_KERNEL_OK) return false;
    BreakKernelItemDesc item = {3u, 10u};
    if (break_kernel_item_define(f->kernel, &item) != BREAK_KERNEL_OK) return false;
    f->graph = break_flow_graph_create(NULL);
    return f->graph != NULL;
}

static void fixture_destroy(Fixture *f) {
    break_flow_graph_destroy(f->graph);
    break_kernel_destroy(f->kernel);
    world_destroy(f->world);
}

static Entity fixture_spawn(Fixture *f) {
    BreakKernelSpawn spawn;
    spawn.class_id = f->class_id;
    spawn.position = vec3(1.0f, 2.0f, 3.0f);
    Entity entity = ENTITY_NULL;
    if (break_kernel_spawn(f->kernel, &spawn, &entity) != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    return entity;
}

static u32 fixture_item_count(Fixture *f, Entity entity) {
    u32 count = UINT32_MAX;
    if (break_kernel_inventory_count(f->kernel, entity, 3u, &count) != BREAK_KERNEL_OK) {
        return UINT32_MAX;
    }
    return count;
}

static BreakFlowNodeDesc node(BreakFlowNodeType type) {
    BreakFlowNodeDesc d;
    memset(&d, 0, sizeof(d));
    d.type = type;
    d.event_key = type == BREAK_FLOW_NODE_EVENT ? 5u : 0u;
    d.delay_ticks = type == BREAK_FLOW_NODE_DELAY ? 2u : 0u;
    return d;
}

static u32 add(Fixture *f, BreakFlowNodeDesc d) {
    u32 id = 0u;
    if (break_flow_node_add(f->graph, &d, &id) != BREAK_FLOW_OK) return 0u;
    return id;
}

static bool edge(Fixture *f, BreakFlowPortKind kind, u32 sn, u32 sp,
                 u32 tn, u32 tp) {
    BreakFlowLinkDesc d = {kind, sn, sp, tn, tp};
    u32 id = 0u;
    return break_flow_link_add(f->graph, &d, &id) == BREAK_FLOW_OK;
}

static Vec3 position(const Fixture *f) {
    const Vec3 *p = (const Vec3 *)world_get_component(
        f->world, f->actor, BREAK_KERNEL_POSITION_COMPONENT);
    return p ? *p : vec3(-999.0f, -999.0f, -999.0f);
}

static f32 position_x(const Fixture *f) {
    Vec3 p = position(f);
    return p.e[0];
}

static bool build_math_action_graph(Fixture *f) {
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(f, d);
    d = node(BREAK_FLOW_NODE_MATH_MULTIPLY);
    d.b = 4.0f;
    u32 math = add(f, d);
    u32 sequence = add(f, node(BREAK_FLOW_NODE_SEQUENCE));
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f->actor;
    d.b = 4.0f;
    d.c = 5.0f;
    u32 set = add(f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f->actor;
    d.item_id = 3u;
    u32 add_item = add(f, d);
    return event && math && sequence && set && add_item &&
        edge(f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
             sequence, BREAK_FLOW_EXEC_IN) &&
        edge(f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_0,
             set, BREAK_FLOW_EXEC_IN) &&
        edge(f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_1,
             add_item, BREAK_FLOW_EXEC_IN) &&
        edge(f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
             math, BREAK_FLOW_MATH_INPUT_A) &&
        edge(f, BREAK_FLOW_PORT_VALUE, math, BREAK_FLOW_MATH_VALUE_OUT,
             set, BREAK_FLOW_ACTION_INPUT_X) &&
        edge(f, BREAK_FLOW_PORT_VALUE, math, BREAK_FLOW_MATH_VALUE_OUT,
             add_item, BREAK_FLOW_ACTION_INPUT_COUNT);
}

TEST(event_math_and_sequence_drive_real_entity_actions) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    ASSERT_TRUE(build_math_action_graph(&f));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 2.5f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    Vec3 p = position(&f);
    ASSERT_FLOAT_EQ(p.e[0], 10.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.e[1], 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.e[2], 5.0f, 0.0f);
    u32 count = 0u;
    ASSERT_EQ(break_kernel_inventory_count(f.kernel, f.actor, 3u, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 10u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(targeted_post_preserves_default_and_targets_each_event_entity) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    Entity other = fixture_spawn(&f);
    ASSERT_TRUE(entity_valid(other));

    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(&f, d);
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(event && delay && add_item);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);

    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 1u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);

    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 1u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 2u);
    ASSERT_EQ(fixture_item_count(&f, other), 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);

    u64 sequence = break_flow_runtime_next_sequence(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, ENTITY_NULL, 1.0f),
              BREAK_FLOW_INVALID);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), sequence);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(discard_entity_cancels_delay_without_touching_other_events) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    Entity other = fixture_spawn(&f);
    ASSERT_TRUE(entity_valid(other));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(&f, d);
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(event && delay && add_item);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 3u);

    u64 now = break_flow_runtime_now_tick(runtime);
    u64 sequence = break_flow_runtime_next_sequence(runtime);
    u32 discarded = 0u;
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, other, &discarded), BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 2u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), now);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), sequence);
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, other, &discarded), BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 0u);

    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 1u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(discard_entity_is_allowed_after_graph_revision_changes) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    ASSERT_TRUE(event != 0u);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_MATH_ADD)) != 0u);
    u32 discarded = 99u;
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, f.actor, &discarded), BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, ENTITY_NULL, &discarded),
              BREAK_FLOW_INVALID);
    ASSERT_EQ(discarded, 0u);
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, f.actor, NULL), BREAK_FLOW_INVALID);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(discard_entity_does_not_match_a_new_generation) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    Entity current = fixture_spawn(&f);
    ASSERT_TRUE(entity_valid(current));
    Entity old_generation = current;
    old_generation.generation++;
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(&f, d);
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(event && delay && add_item);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, old_generation, 1.0f),
              BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, current, 1.0f), BREAK_FLOW_OK);
    u32 discarded = 0u;
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, old_generation, &discarded),
              BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, current), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, current), 1u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(all_arithmetic_nodes_produce_hand_computed_results) {
    const f32 expected[4] = {6.5f, -1.5f, 10.0f, 0.625f};
    for (u32 i = 0u; i < 4u; i++) {
        Fixture f;
        ASSERT_TRUE(fixture_make(&f));
        u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
        BreakFlowNodeDesc d = node((BreakFlowNodeType)(BREAK_FLOW_NODE_MATH_ADD + i));
        d.b = 4.0f;
        u32 math = add(&f, d);
        d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
        d.entity = f.actor;
        u32 set = add(&f, d);
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                         set, BREAK_FLOW_EXEC_IN));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                         math, BREAK_FLOW_MATH_INPUT_A));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, math, BREAK_FLOW_MATH_VALUE_OUT,
                         set, BREAK_FLOW_ACTION_INPUT_X));
        BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
        ASSERT_NOT_NULL(runtime);
        ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 2.5f), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
        ASSERT_FLOAT_EQ(position_x(&f), expected[i], 0.000001f);
        break_flow_runtime_destroy(runtime);
        fixture_destroy(&f);
    }
}

TEST(comparison_and_branch_select_true_then_false) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_COMPARE_LESS);
    d.b = 10.0f;
    u32 compare = add(&f, d);
    u32 branch = add(&f, node(BREAK_FLOW_NODE_BRANCH));
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    d.a = 7.0f;
    u32 yes = add(&f, d);
    d.a = 9.0f;
    u32 no = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     branch, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     compare, BREAK_FLOW_MATH_INPUT_A));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, compare, BREAK_FLOW_MATH_VALUE_OUT,
                     branch, BREAK_FLOW_BRANCH_CONDITION));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, branch, BREAK_FLOW_BRANCH_TRUE_OUT,
                     yes, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, branch, BREAK_FLOW_BRANCH_FALSE_OUT,
                     no, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 5.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(position_x(&f), 7.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_reset(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 15.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(position_x(&f), 9.0f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(equal_and_greater_comparisons_cover_true_and_false_branches) {
    const struct {
        BreakFlowNodeType type;
        f32 value;
        f32 expected;
    } cases[4] = {
        {BREAK_FLOW_NODE_COMPARE_EQUAL, 5.0f, 7.0f},
        {BREAK_FLOW_NODE_COMPARE_EQUAL, 6.0f, 9.0f},
        {BREAK_FLOW_NODE_COMPARE_GREATER, 6.0f, 7.0f},
        {BREAK_FLOW_NODE_COMPARE_GREATER, 5.0f, 9.0f}
    };
    for (u32 i = 0u; i < 4u; i++) {
        Fixture f;
        ASSERT_TRUE(fixture_make(&f));
        u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
        BreakFlowNodeDesc d = node(cases[i].type);
        d.b = 5.0f;
        u32 compare = add(&f, d);
        u32 branch = add(&f, node(BREAK_FLOW_NODE_BRANCH));
        d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
        d.entity = f.actor;
        d.a = 7.0f;
        u32 yes = add(&f, d);
        d.a = 9.0f;
        u32 no = add(&f, d);
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                         branch, BREAK_FLOW_EXEC_IN));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                         compare, BREAK_FLOW_MATH_INPUT_A));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, compare, BREAK_FLOW_MATH_VALUE_OUT,
                         branch, BREAK_FLOW_BRANCH_CONDITION));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, branch, BREAK_FLOW_BRANCH_TRUE_OUT,
                         yes, BREAK_FLOW_EXEC_IN));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, branch, BREAK_FLOW_BRANCH_FALSE_OUT,
                         no, BREAK_FLOW_EXEC_IN));
        BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
        ASSERT_NOT_NULL(runtime);
        ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, cases[i].value), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
        ASSERT_FLOAT_EQ(position_x(&f), cases[i].expected, 0.0f);
        break_flow_runtime_destroy(runtime);
        fixture_destroy(&f);
    }
}

TEST(delay_waits_two_ticks_and_event_queue_is_bounded) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    d.a = 7.0f; d.b = 8.0f; d.c = 9.0f;
    u32 set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     set, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntimeConfig cfg = {1u, 4u, 32u, NULL, {0}};
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &cfg);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OVERLOAD);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(position_x(&f), 1.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(position_x(&f), 1.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    Vec3 p = position(&f);
    ASSERT_FLOAT_EQ(p.e[0], 7.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.e[1], 8.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.e[2], 9.0f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(node_budget_resumes_across_frames_without_partial_node_actions) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    ASSERT_TRUE(build_math_action_graph(&f));
    BreakFlowRuntimeConfig cfg = {16u, 8u, 2u, NULL, {0}};
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &cfg);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_TIMEOUT);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_TIMEOUT);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_FLOAT_EQ(position_x(&f), 4.0f, 0.0f);
    u32 count = 99u;
    ASSERT_EQ(break_kernel_inventory_count(f.kernel, f.actor, 3u, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_kernel_inventory_count(f.kernel, f.actor, 3u, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 4u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 3u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(node_costlier_than_the_whole_budget_is_dropped_and_does_not_block_the_queue) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 heavy_event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    d.event_key = 6u;
    u32 light_event = add(&f, d);
    u32 math[3];
    for (u32 i = 0u; i < 3u; i++) {
        d = node(BREAK_FLOW_NODE_MATH_ADD);
        d.b = 1.0f;
        math[i] = add(&f, d);
        ASSERT_TRUE(math[i] != 0u);
    }
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    u32 heavy_set = add(&f, d);
    d.a = 6.0f;
    u32 light_set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, heavy_event, BREAK_FLOW_EVENT_EXEC_OUT,
                     heavy_set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, light_event, BREAK_FLOW_EVENT_EXEC_OUT,
                     light_set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, math[0], BREAK_FLOW_MATH_VALUE_OUT,
                     math[1], BREAK_FLOW_MATH_INPUT_A));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, math[1], BREAK_FLOW_MATH_VALUE_OUT,
                     math[2], BREAK_FLOW_MATH_INPUT_A));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, math[2], BREAK_FLOW_MATH_VALUE_OUT,
                     heavy_set, BREAK_FLOW_ACTION_INPUT_X));
    /* heavy_set costs 1 + 3 math nodes = 4 > budget 3, even from a fresh tick */
    BreakFlowRuntimeConfig cfg = {16u, 8u, 3u, NULL, {0}};
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &cfg);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 6u, f.actor, 0.0f), BREAK_FLOW_OK);
    /* both events run; heavy_set starts with budget already used, so it waits */
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_TIMEOUT);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 2u);
    /* a full budget is still not enough: the item is dropped, not retried */
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OVERLOAD);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 2u);
    ASSERT_FLOAT_EQ(position_x(&f), 1.0f, 0.0f);
    /* the queue behind it keeps moving */
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_FLOAT_EQ(position_x(&f), 6.0f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(action_failure_restores_world_queue_tick_and_graph_edit_requires_reset) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 sequence = add(&f, node(BREAK_FLOW_NODE_SEQUENCE));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    d.a = 8.0f;
    u32 set = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 11.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     sequence, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_0,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_1,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OVERLOAD);
    ASSERT_FLOAT_EQ(position_x(&f), 1.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_SEQUENCE)) != 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_REJECTED);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_reset(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(divide_by_zero_is_atomic_and_returns_failure) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_MATH_DIVIDE);
    d.b = 0.0f;
    u32 math = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    d.a = 9.0f;
    u32 set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, math, BREAK_FLOW_MATH_VALUE_OUT,
                     set, BREAK_FLOW_ACTION_INPUT_X));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 2.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_FAILED);
    ASSERT_FLOAT_EQ(position_x(&f), 1.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(delay_continuations_preserve_fifo_with_following_events) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_DELAY);
    d.delay_ticks = 1u;
    u32 delay = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    u32 set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     set, BREAK_FLOW_ACTION_INPUT_X));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 2.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 3u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    /* EXEC targets take 3/4; the two delay continuations take 5/6. */
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 7u);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 3.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 8u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(position_x(&f), 2.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    u64 after_second = break_flow_runtime_next_sequence(runtime);
    ASSERT_TRUE(after_second > 8u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(position_x(&f), 3.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 3u);
    ASSERT_TRUE(break_flow_runtime_next_sequence(runtime) > after_second);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(failed_sequence_restores_sequence_and_retry_has_no_duplicates_or_loss) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 sequence = add(&f, node(BREAK_FLOW_NODE_SEQUENCE));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    u32 set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     sequence, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_0,
                     add_item, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_1,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     set, BREAK_FLOW_ACTION_INPUT_X));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_kernel_inventory_add(f.kernel, f.actor, 3u, 10u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 2.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OVERLOAD);
    u32 count = 0u;
    ASSERT_EQ(break_kernel_inventory_count(f.kernel, f.actor, 3u, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 10u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 3u);

    BreakKernelSpawn spawn = {1u, {{0.0f, 0.0f, 0.0f}}};
    Entity other = ENTITY_NULL;
    ASSERT_EQ(break_kernel_spawn(f.kernel, &spawn, &other), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_transfer(f.kernel, f.actor, other, 3u, 5u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 3.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 4u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_kernel_inventory_count(f.kernel, f.actor, 3u, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 8u);
    ASSERT_FLOAT_EQ(position_x(&f), 3.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 13u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(invalid_event_value_source_rolls_back_entire_tick) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event_a = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    d.event_key = 7u;
    u32 event_b = add(&f, d);
    u32 sequence = add(&f, node(BREAK_FLOW_NODE_SEQUENCE));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    u32 set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event_a, BREAK_FLOW_EVENT_EXEC_OUT,
                     sequence, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_0,
                     add_item, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_1,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event_b, BREAK_FLOW_EVENT_VALUE_OUT,
                     set, BREAK_FLOW_ACTION_INPUT_X));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 8.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_FAILED);
    u32 count = 99u;
    ASSERT_EQ(break_kernel_inventory_count(f.kernel, f.actor, 3u, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 0u);
    ASSERT_FLOAT_EQ(position_x(&f), 1.0f, 0.0f);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

typedef struct {
    BreakFlowRuntime *runtime;
    Entity actor;
    BreakFlowError post;
    BreakFlowError targeted;
    BreakFlowError discard;
    u32 discarded;
    BreakFlowError tick;
    BreakFlowError reset;
} ThreadProbe;

static PLATFORM_THREAD_RET call_off_thread(PLATFORM_THREAD_ARG arg) {
    ThreadProbe *probe = (ThreadProbe *)arg;
    probe->post = break_flow_runtime_post(probe->runtime, 5u, probe->actor, 1.0f);
    probe->targeted = break_flow_runtime_post_targeted(probe->runtime, 5u, probe->actor, 1.0f);
    probe->discard = break_flow_runtime_discard_entity(probe->runtime, probe->actor,
                                                       &probe->discarded);
    probe->tick = break_flow_runtime_tick(probe->runtime);
    probe->reset = break_flow_runtime_reset(probe->runtime);
    return PLATFORM_THREAD_RETURN;
}

TEST(non_owner_thread_cannot_mutate_runtime) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_EVENT)) != 0u);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ThreadProbe probe;
    memset(&probe, 0, sizeof(probe));
    probe.runtime = runtime;
    probe.actor = f.actor;
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, call_off_thread, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.post, BREAK_FLOW_REJECTED);
    ASSERT_EQ(probe.targeted, BREAK_FLOW_REJECTED);
    ASSERT_EQ(probe.discard, BREAK_FLOW_REJECTED);
    ASSERT_EQ(probe.tick, BREAK_FLOW_REJECTED);
    ASSERT_EQ(probe.reset, BREAK_FLOW_REJECTED);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_view_shake_node_drives_movie_view) {
    Fixture f;
    MovieViewSystem views;
    BreakFlowRuntimeConfig config;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc shake = node(BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE);
    shake.entity = f.actor;
    shake.a = 0.5f;
    shake.b = 0.25f;
    shake.c = 0.0f;
    shake.d = 0.01f;
    shake.e = 0.02f;
    shake.f = 0.03f;
    shake.g = 2.0f;
    shake.h = 10.0f;
    shake.i = 0.5f;
    u32 camera = add(&f, shake);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     camera, BREAK_FLOW_EXEC_IN));
    movie_view_system_init(&views);
    const u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    memset(&config, 0, sizeof(config));
    config.view_system = &views;
    config.shake_host.entity_is_local_player = true;
    config.shake_host.has_client_actor = true;
    config.shake_host.player_view = view;
    config.shake_host.active_view = view;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieView *active_view = movie_view_system_view(&views, view);
    ASSERT_NOT_NULL(active_view);
    ASSERT_EQ(active_view->shake_count, 1u);
    const MovieViewShake *s = &active_view->shakes[0];
    ASSERT_FLOAT_EQ(s->amount.x, 0.5f * 3.14159265358979323846f / 180.0f, 1e-6);
    ASSERT_FLOAT_EQ(s->amount_vector.x, 0.01f, 0.0);
    ASSERT_FLOAT_EQ(s->frequency, 0.1f, 1e-6);
    ASSERT_FLOAT_EQ(s->randomness, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(s->fade_out, 2.0f, 0.0);
    ASSERT_EQ(s->id, MOVIE_VIEW_SHAKE_NODE_ID);
    ASSERT_TRUE(s->do_flip);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

static BreakFlowNodeDesc view_shake_desc(Entity entity, f32 angle) {
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE);
    d.entity = entity;
    d.a = angle;
    d.g = 1.0f;
    d.h = 10.0f;
    return d;
}

static BreakFlowRuntimeConfig view_shake_config(MovieViewSystem *views, u32 view) {
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.view_system = views;
    config.shake_host.has_client_actor = true;
    config.shake_host.player_view = view;
    config.shake_host.active_view = view;
    return config;
}

static BreakFlowNodeDesc view_shake_ex_desc(Entity entity) {
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX);
    d.entity = entity;
    d.a = 0.7f;
    d.b = 0.8f;
    d.c = 0.9f;
    d.d = 0.01f;
    d.e = 0.02f;
    d.f = 0.03f;
    d.g = -1.0f;
    d.h = 12.0f;
    d.i = 1.0f;
    d.j = 2.0f;
    d.k = 1.0f;
    d.l = 30.0f;
    d.m = 0.4f;
    d.n = 1.5f;
    d.view_shake_flags = 0x0cu;
    return d;
}

TEST(view_shake_requires_the_node_entity_to_be_the_local_player) {
    Fixture f;
    MovieViewSystem views;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 valid = add(&f, view_shake_desc(f.actor, 0.5f));
    Entity wrong_generation = f.actor;
    wrong_generation.generation++;
    u32 stale = add(&f, view_shake_desc(wrong_generation, 1.0f));
    Entity wrong_entity = f.actor;
    wrong_entity.index++;
    u32 other = add(&f, view_shake_desc(wrong_entity, 1.5f));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     valid, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, valid, BREAK_FLOW_ACTION_EXEC_OUT,
                     stale, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, stale, BREAK_FLOW_ACTION_EXEC_OUT,
                     other, BREAK_FLOW_EXEC_IN));
    movie_view_system_init(&views);
    u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    BreakFlowRuntimeConfig config = view_shake_config(&views, view);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                     &config.shake_host, view), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieView *active = movie_view_system_view(&views, view);
    ASSERT_NOT_NULL(active);
    ASSERT_EQ(active->shake_count, 1u);
    ASSERT_FLOAT_EQ(active->shakes[0].amount.x,
                    0.5f * 3.14159265358979323846f / 180.0f, 1e-6);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

static void check_view_shake_rollback(bool action_failure, bool ex) {
    Fixture f;
    MovieViewSystem views;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 shake = ex ? add(&f, view_shake_ex_desc(f.actor))
                   : add(&f, view_shake_desc(f.actor, 0.5f));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     shake, BREAK_FLOW_EXEC_IN));
    if (action_failure) {
        BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
        d.entity = f.actor;
        d.item_id = 3u;
        d.a = 11.0f;
        u32 add_item = add(&f, d);
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, shake, BREAK_FLOW_ACTION_EXEC_OUT,
                         add_item, BREAK_FLOW_EXEC_IN));
    } else {
        u32 sequence = add(&f, node(BREAK_FLOW_NODE_SEQUENCE));
        u32 first = add(&f, node(BREAK_FLOW_NODE_DELAY));
        u32 second = add(&f, node(BREAK_FLOW_NODE_DELAY));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, shake, BREAK_FLOW_ACTION_EXEC_OUT,
                         sequence, BREAK_FLOW_EXEC_IN));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_0,
                         first, BREAK_FLOW_EXEC_IN));
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_1,
                         second, BREAK_FLOW_EXEC_IN));
    }
    movie_view_system_init(&views);
    u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    BreakFlowRuntimeConfig config = view_shake_config(&views, view);
    if (!action_failure) config.max_events = 1u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                     &config.shake_host, view), BREAK_FLOW_OK);
    MovieViewSystem before = views;
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OVERLOAD);
    ASSERT_TRUE(memcmp(&before, &views, sizeof(before)) == 0);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(view_shake_is_rolled_back_when_the_entity_action_commit_fails) {
    check_view_shake_rollback(true, false);
}

TEST(view_shake_is_rolled_back_when_a_later_output_cannot_be_queued) {
    check_view_shake_rollback(false, false);
}

TEST(sequence_exhaustion_during_lazy_camera_scheduling_restores_view_shake) {
    Fixture f;
    MovieViewSystem views;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 shake = add(&f, view_shake_desc(f.actor, 0.5f));
    BreakFlowNodeDesc camera = node(BREAK_FLOW_NODE_CAMERA_YPR);
    camera.entity = f.actor;
    ASSERT_TRUE(add(&f, camera) != 0u);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     shake, BREAK_FLOW_EXEC_IN));
    movie_view_system_init(&views);
    u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    BreakFlowRuntimeConfig config = view_shake_config(&views, view);
    config.max_events = 1u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                     &config.shake_host, view), BREAK_FLOW_OK);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.direction.y = 1.0f;
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    break_flow_runtime_set_next_sequence_for_test(runtime, UINT64_MAX - 1u);
    MovieViewSystem before = views;
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OVERLOAD);
    ASSERT_TRUE(memcmp(&before, &views, sizeof(before)) == 0);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), UINT64_MAX - 1u);
    break_flow_runtime_set_next_sequence_for_test(runtime, 2u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 4u);
    MovieView *active = movie_view_system_view(&views, view);
    ASSERT_NOT_NULL(active);
    ASSERT_EQ(active->shake_count, 1u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(view_shake_added_before_reset_uses_the_same_rollback) {
    Fixture f;
    MovieViewSystem views;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc action = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    action.entity = f.actor;
    action.item_id = 3u;
    action.a = 11.0f;
    u32 add_item = add(&f, action);
    movie_view_system_init(&views);
    u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    BreakFlowRuntimeConfig config = view_shake_config(&views, view);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    u32 shake = add(&f, view_shake_desc(f.actor, 0.5f));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     shake, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, shake, BREAK_FLOW_ACTION_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    ASSERT_EQ(break_flow_runtime_reset(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                     &config.shake_host, view), BREAK_FLOW_OK);
    MovieViewSystem before = views;
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OVERLOAD);
    ASSERT_TRUE(memcmp(&before, &views, sizeof(before)) == 0);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(view_shake_ex_trigger_maps_all_parameters) {
    Fixture f;
    MovieViewSystem views;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 shake = add(&f, view_shake_ex_desc(f.actor));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     shake, BREAK_FLOW_EXEC_IN));
    movie_view_system_init(&views);
    u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    BreakFlowRuntimeConfig config = view_shake_config(&views, view);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                     &config.shake_host, view), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieView *active = movie_view_system_view(&views, view);
    ASSERT_NOT_NULL(active);
    ASSERT_EQ(active->shake_count, 1u);
    const MovieViewShake *s = &active->shakes[0];
    const f32 falloff = 28.0f / 29.0f;
    ASSERT_FLOAT_EQ(s->amount.x, 0.7f * 3.14159265358979323846f / 180.0f * falloff, 1e-6);
    ASSERT_FLOAT_EQ(s->amount_vector.x, 0.01f * falloff, 1e-6);
    ASSERT_FLOAT_EQ(s->frequency, 1.0f / 12.0f, 1e-6);
    ASSERT_FLOAT_EQ(s->randomness, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(s->sustain, -1.0f, 0.0);
    ASSERT_FLOAT_EQ(s->fade_in, 0.4f, 0.0);
    ASSERT_FLOAT_EQ(s->fade_out, 1.5f, 0.0);
    ASSERT_TRUE(s->permanent);
    ASSERT_TRUE(s->ground_only);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(view_shake_ex_frequency_updates_only_frequency_and_stop_interrupts) {
    Fixture f;
    MovieViewSystem views;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    u32 trigger = add(&f, view_shake_ex_desc(f.actor));
    BreakFlowNodeDesc frequency = view_shake_ex_desc(f.actor);
    frequency.a = 9.0f;
    frequency.d = 0.5f;
    frequency.m = 4.0f;
    frequency.h = 18.0f;
    u32 update = add(&f, frequency);
    u32 stop = add(&f, view_shake_ex_desc(f.actor));
    u32 sequence = add(&f, node(BREAK_FLOW_NODE_SEQUENCE));
    BreakFlowNodeDesc delay = node(BREAK_FLOW_NODE_DELAY);
    delay.delay_ticks = 5u;
    u32 update_delay = add(&f, delay);
    delay.delay_ticks = 10u;
    u32 stop_delay = add(&f, delay);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     trigger, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, trigger, BREAK_FLOW_ACTION_EXEC_OUT,
                     sequence, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_0,
                     update_delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, update_delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     update, BREAK_FLOW_VIEW_SHAKE_FREQUENCY_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, sequence, BREAK_FLOW_SEQUENCE_OUT_1,
                     stop_delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, stop_delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     stop, BREAK_FLOW_VIEW_SHAKE_STOP_IN));
    movie_view_system_init(&views);
    u32 view = movie_view_system_create_view(&views, 1u);
    movie_view_system_set_active_view(&views, view);
    BreakFlowRuntimeConfig config = view_shake_config(&views, view);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                     &config.shake_host, view), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieView *active = movie_view_system_view(&views, view);
    ASSERT_NOT_NULL(active);
    ASSERT_EQ(active->shake_count, 1u);
    const MovieViewShake before = active->shakes[0];
    while (break_flow_runtime_now_tick(runtime) < 6u) {
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    }
    ASSERT_FLOAT_EQ(active->shakes[0].frequency, 1.0f / 18.0f, 1e-6);
    ASSERT_FLOAT_EQ(active->shakes[0].amount.x, before.amount.x, 0.0);
    ASSERT_FLOAT_EQ(active->shakes[0].amount_vector.x, before.amount_vector.x, 0.0);
    ASSERT_FLOAT_EQ(active->shakes[0].fade_in, before.fade_in, 0.0);
    ASSERT_FLOAT_EQ(active->shakes[0].fade_out, before.fade_out, 0.0);
    ASSERT_TRUE(active->shakes[0].updating);
    while (break_flow_runtime_now_tick(runtime) < 11u) {
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    }
    ASSERT_TRUE(active->shakes[0].interrupted);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(view_shake_ex_presets_replace_parameters_and_out_of_range_uses_ports) {
    for (i32 preset = 2; preset <= 5; preset += 3) {
        Fixture f;
        MovieViewSystem views;
        ASSERT_TRUE(fixture_make(&f));
        u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
        BreakFlowNodeDesc d = view_shake_ex_desc(f.actor);
        d.view_shake_preset = preset;
        u32 shake = add(&f, d);
        ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                         shake, BREAK_FLOW_EXEC_IN));
        movie_view_system_init(&views);
        u32 view = movie_view_system_create_view(&views, 1u);
        movie_view_system_set_active_view(&views, view);
        BreakFlowRuntimeConfig config = view_shake_config(&views, view);
        BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
        ASSERT_NOT_NULL(runtime);
        ASSERT_EQ(break_flow_runtime_set_view_shake_host(runtime, &views, f.actor,
                                                         &config.shake_host, view), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.0f), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
        MovieView *active = movie_view_system_view(&views, view);
        ASSERT_NOT_NULL(active);
        ASSERT_EQ(active->shake_count, 1u);
        const MovieViewShake *s = &active->shakes[0];
        if (preset == 2) {
            ASSERT_FLOAT_EQ(s->amount.x, 0.9f * 3.14159265358979323846f / 180.0f, 1e-6);
            ASSERT_FLOAT_EQ(s->amount_vector.x, 0.015f, 0.0);
            ASSERT_FLOAT_EQ(s->frequency, 1.0f / 14.0f, 1e-6);
            ASSERT_FLOAT_EQ(s->fade_out, 2.7f, 0.0);
            ASSERT_FALSE(s->permanent);
            ASSERT_FALSE(s->ground_only);
        } else {
            ASSERT_FLOAT_EQ(s->amount.x,
                0.7f * 3.14159265358979323846f / 180.0f * (28.0f / 29.0f), 1e-6);
            ASSERT_FLOAT_EQ(s->fade_in, 0.4f, 0.0);
            ASSERT_TRUE(s->permanent);
            ASSERT_TRUE(s->ground_only);
        }
        break_flow_runtime_destroy(runtime);
        fixture_destroy(&f);
    }
}

TEST(view_shake_ex_is_rolled_back_when_the_entity_action_commit_fails) {
    check_view_shake_rollback(true, true);
}

TEST(camera_nodes_activate_from_scalar_math_and_vector_events) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 scalar = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_MATH_MULTIPLY);
    d.b = 4.0f;
    u32 math = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 ypr = add(&f, d);
    d = node(BREAK_FLOW_NODE_EVENT);
    d.event_key = 6u;
    u32 vector = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    u32 camera = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, scalar, BREAK_FLOW_EVENT_VALUE_OUT,
                     math, BREAK_FLOW_MATH_INPUT_A));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, math, BREAK_FLOW_MATH_VALUE_OUT,
                     ypr, 0u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, vector, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 0u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.position = (MovieVec3){1.0f, 2.0f, 3.0f};
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.25f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_NOT_NULL(host);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 1.0f, 1e-5f);
    ASSERT_FLOAT_EQ(host->camera.ypr.y, 0.2f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.3f, 1e-6f);
    const MovieVec3 direction_before = host->camera.direction;
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 6u, f.actor,
                                             (MovieVec3){4.0f, 5.0f, 6.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 2u);
    ASSERT_FLOAT_EQ(host->camera.position.x, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(host->camera.position.y, 5.0f, 0.0f);
    ASSERT_FLOAT_EQ(host->camera.position.z, 6.0f, 0.0f);
    ASSERT_FLOAT_EQ(host->camera.direction.x, direction_before.x, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.y, direction_before.y, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.z, direction_before.z, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_value_activation_requires_the_local_entity) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    d.entity.generation++;
    u32 ypr = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     ypr, 0u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.25f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 0u);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 0.1f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_value_activation_and_inputs_roll_back_with_the_tick) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 ypr = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    d.entity.generation++;
    u32 stale_set = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     stale_set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     ypr, 0u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.25f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_STALE);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 0u);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 0.1f, 0.0f);
    ASSERT_EQ(break_flow_node_remove(f.graph, stale_set), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_reset(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.25f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 0.25f, 1e-5f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_scalar_activation_preserves_the_nonzero_target_port) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 ypr = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     ypr, 1u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.4f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.ypr.y, 0.4f, 1e-5f);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.3f, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_scalar_activation_fans_out_to_every_matching_input) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 ypr = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     ypr, 0u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     ypr, 1u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.4f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 0.4f, 1e-5f);
    ASSERT_FLOAT_EQ(host->camera.ypr.y, 0.4f, 1e-5f);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.3f, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_vector_activation_fans_out_and_posts_keep_their_payload_kind) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    u32 camera = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 ypr = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 0u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 1u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     ypr, 0u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.position = (MovieVec3){1.0f, 2.0f, 3.0f};
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.3f};
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.4f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.position.x, 1.0f, 0.0f);
    const MovieVec3 scalar_direction = movie_camera_viewdir((MovieVec3){0.4f, 0.2f, 0.3f});
    ASSERT_FLOAT_EQ(host->camera.direction.x, scalar_direction.x, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.y, scalar_direction.y, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.z, scalar_direction.z, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, 0.4f, 1e-5f);
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 5u, f.actor,
                                             (MovieVec3){4.0f, 5.0f, 6.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(host->camera.position.x, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(host->camera.position.y, 5.0f, 0.0f);
    ASSERT_FLOAT_EQ(host->camera.position.z, 6.0f, 0.0f);
    ASSERT_EQ(host->apply_count, 3u);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.3f, 1e-5f);
    const f32 length = sqrtf(host->camera.direction.x * host->camera.direction.x +
                             host->camera.direction.y * host->camera.direction.y +
                             host->camera.direction.z * host->camera.direction.z);
    ASSERT_FLOAT_EQ(length, 1.0f, 1e-5f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

static MovieCameraFlowCamera camera_fixture_values(void) {
    MovieCameraFlowCamera initial;
    memset(&initial, 0, sizeof(initial));
    initial.position = (MovieVec3){1.0f, 2.0f, 3.0f};
    initial.direction = (MovieVec3){0.0f, 1.0f, 0.0f};
    initial.ypr = (MovieVec3){0.1f, 0.2f, 0.8f};
    return initial;
}

TEST(camera_regular_update_emits_current_values_each_tick) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 source = add(&f, d);
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, source, 0u, target, 1u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.ypr.y, 0.1f, 1e-5f);
    host->camera.ypr.x = 0.5f;
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 2u);
    ASSERT_FLOAT_EQ(host->camera.ypr.y, 0.5f, 1e-5f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_update_uses_node_id_order_and_preserves_budget_prefix) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 first = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 1.0f;
    u32 second = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, first, 0u, target, 1u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, second, 2u, target, 2u));
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.node_budget = 4u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_TIMEOUT);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.ypr.y, 0.1f, 1e-5f);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.8f, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_active_port_controls_regular_update_from_the_next_tick) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 0.0f;
    d.g = 0.8f;
    u32 camera = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     camera, 3u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, camera, 2u, target, 2u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 2u);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.8f, 1e-5f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_update_emits_vectors_and_checks_the_source_entity) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 1.0f;
    u32 source = add(&f, d);
    d.h = 0.0f;
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, source, 0u, target, 0u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, source, 1u, target, 1u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 2u);
    ASSERT_FLOAT_EQ(host->camera.position.x, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.y, 1.0f, 1e-6f);
    d.h = 1.0f;
    d.entity.generation++;
    ASSERT_EQ(break_flow_node_set(f.graph, source, &d), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_reset(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_position_activation_preserves_an_enabled_regular_update) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 1.0f;
    d.g = 0.8f;
    u32 camera = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 0u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, camera, 2u, target, 2u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 5u, f.actor,
                                             (MovieVec3){4.0f, 5.0f, 6.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 3u);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.8f, 1e-5f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_nodes_do_not_share_regular_update_state) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 0.0f;
    d.g = 0.8f;
    u32 first = add(&f, d);
    u32 second = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 target = add(&f, d);
    d = node(BREAK_FLOW_NODE_EVENT);
    d.event_key = 6u;
    u32 vector_event = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     first, 3u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, vector_event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     second, 0u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, second, 2u, target, 2u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 6u, f.actor,
                                             (MovieVec3){4.0f, 5.0f, 6.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 2u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_reset_recomputes_regular_update_from_the_edited_active_value) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 0.0f;
    d.g = 0.8f;
    u32 camera = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, camera, 2u, target, 2u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 1.0f;
    d.g = 0.8f;
    ASSERT_EQ(break_flow_node_set(f.graph, camera, &d), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_REJECTED);
    ASSERT_EQ(break_flow_runtime_reset(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.8f, 1e-5f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(non_local_camera_active_activation_does_not_change_regular_state) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 local_event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    d.h = 0.0f;
    d.g = 0.8f;
    u32 local = add(&f, d);
    d.entity.generation++;
    u32 non_local = add(&f, d);
    d = node(BREAK_FLOW_NODE_EVENT);
    d.event_key = 6u;
    u32 other_event = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    d.entity.generation++;
    u32 target = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, local_event, BREAK_FLOW_EVENT_VALUE_OUT,
                     local, 3u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, other_event, BREAK_FLOW_EVENT_VALUE_OUT,
                     non_local, 3u));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, non_local, 2u, target, 2u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 6u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(host->apply_count, 1u);
    Entity local_entity = f.actor;
    local_entity.generation++;
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, local_entity, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_update_defers_until_pending_events_free_capacity) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    d.b = 4.0f;
    d.c = 5.0f;
    u32 set = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    ASSERT_TRUE(add(&f, d) != 0u);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     set, BREAK_FLOW_ACTION_INPUT_X));
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.max_events = 1u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 8.5f), BREAK_FLOW_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    }
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 4u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 7u);
    Vec3 p = position(&f);
    ASSERT_FLOAT_EQ(p.e[0], 8.5f, 0.0f);
    ASSERT_FLOAT_EQ(p.e[1], 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.e[2], 5.0f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_updates_exceeding_event_capacity_all_make_progress) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    for (u32 i = 0u; i < 3u; ++i) ASSERT_TRUE(add(&f, d) != 0u);
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.max_events = 1u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 4u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 7u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_updates_fit_around_a_nearly_full_default_queue) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_EVENT)) != 0u);
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    ASSERT_TRUE(add(&f, d) != 0u);
    ASSERT_TRUE(add(&f, d) != 0u);
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.node_budget = 512u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    for (u32 i = 0u; i < 255u; ++i) {
        ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    }
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 256u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 258u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 260u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_update_left_by_timeout_is_not_enqueued_twice) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_EVENT)) != 0u);
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    ASSERT_TRUE(add(&f, d) != 0u);
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.max_events = 2u;
    config.node_budget = 1u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_TIMEOUT);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 3u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 3u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_update_does_not_block_a_delay_continuation) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_DELAY);
    d.delay_ticks = 2u;
    u32 delay = add(&f, d);
    d = node(BREAK_FLOW_NODE_ENTITY_SET_POSITION);
    d.entity = f.actor;
    u32 set = add(&f, d);
    d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    ASSERT_TRUE(add(&f, d) != 0u);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     set, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     set, BREAK_FLOW_ACTION_INPUT_X));
    BreakFlowRuntimeConfig config;
    memset(&config, 0, sizeof(config));
    config.max_events = 1u;
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, &config);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 9.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 3u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 6u);
    ASSERT_FLOAT_EQ(position_x(&f), 9.0f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

static f32 *runtime_camera_component(MovieCameraFlowCamera *camera, u32 index) {
    MovieVec3 *vector = index < 3u ? &camera->position :
        (index < 6u ? &camera->direction : &camera->ypr);
    switch (index % 3u) {
        case 0u: return &vector->x;
        case 1u: return &vector->y;
        default: return &vector->z;
    }
}

TEST(camera_host_setter_rejects_nonfinite_components_atomically) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    u32 camera = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 0u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_NOT_NULL(host);
    const f32 invalid_values[2] = {NAN, INFINITY};
    for (u32 i = 0u; i < 9u; ++i) {
        for (u32 j = 0u; j < 2u; ++j) {
            MovieCameraFlowCamera invalid = initial;
            *runtime_camera_component(&invalid, i) = invalid_values[j];
            MovieCameraFlowHost before = *host;
            ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, ENTITY_NULL, &invalid),
                      BREAK_FLOW_INVALID);
            ASSERT_TRUE(memcmp(host, &before, sizeof(before)) == 0);
        }
    }
    MovieCameraFlowCamera expected = host->camera;
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &host->camera), BREAK_FLOW_OK);
    ASSERT_TRUE(memcmp(&host->camera, &expected, sizeof(expected)) == 0);
    ASSERT_TRUE(memcmp(&host->applied, &expected, sizeof(expected)) == 0);
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 5u, f.actor,
                                             (MovieVec3){4.0f, 5.0f, 6.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.position.x, 4.0f, 0.0f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_regular_update_rejects_a_direct_nonfinite_write) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA_YPR);
    d.entity = f.actor;
    ASSERT_TRUE(add(&f, d) != 0u);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_NOT_NULL(host);
    const f32 invalid_values[2] = {NAN, INFINITY};
    for (u32 i = 0u; i < 2u; ++i) {
        ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
        host->camera.ypr.y = invalid_values[i];
        MovieCameraFlowHost before = *host;
        ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_INVALID);
        ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
        ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
        ASSERT_TRUE(memcmp(host, &before, sizeof(before)) == 0);
    }
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_activation_rejects_a_direct_nonfinite_write) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    u32 camera = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                     camera, 2u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_NOT_NULL(host);
    host->camera.position.z = INFINITY;
    MovieCameraFlowHost before = *host;
    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, f.actor, 0.4f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_INVALID);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    ASSERT_TRUE(memcmp(host, &before, sizeof(before)) == 0);
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.ypr.z, 0.4f, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_large_direction_event_produces_a_finite_unit_direction) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    u32 camera = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 1u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 5u, f.actor,
                                             (MovieVec3){FLT_MAX, 0.0f, 0.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 1u);
    for (u32 i = 0u; i < 9u; ++i) {
        ASSERT_TRUE(isfinite(*runtime_camera_component(&host->camera, i)));
    }
    ASSERT_FLOAT_EQ(host->camera.direction.x, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.y, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.z, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, -1.57079632679f, 1e-5f);
    ASSERT_FLOAT_EQ(host->applied.direction.x, 1.0f, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(camera_tiny_direction_event_produces_a_finite_unit_direction) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_CAMERA);
    d.entity = f.actor;
    u32 camera = add(&f, d);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_VECTOR, event, BREAK_FLOW_EVENT_VECTOR_OUT,
                     camera, 1u));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    MovieCameraFlowCamera initial = camera_fixture_values();
    ASSERT_EQ(break_flow_runtime_set_camera_host(runtime, f.actor, &initial), BREAK_FLOW_OK);
    MovieCameraFlowHost *host = break_flow_runtime_camera_host(runtime);
    ASSERT_EQ(break_flow_runtime_post_vector(runtime, 5u, f.actor,
                                             (MovieVec3){1e-30f, 0.0f, 0.0f}), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(host->apply_count, 1u);
    ASSERT_FLOAT_EQ(host->camera.direction.x, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.y, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.direction.z, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(host->camera.ypr.x, -1.57079632679f, 1e-5f);
    ASSERT_FLOAT_EQ(host->applied.direction.x, 1.0f, 1e-6f);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST(targeted_post_rejects_out_of_range_indices_without_queue_changes) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_EVENT)) != 0u);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    Entity invalid = f.actor;
    invalid.index = 0u;
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, invalid, 1.0f), BREAK_FLOW_INVALID);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    invalid.index = ECS_MAX_ENTITIES;
    invalid.generation = 1u;
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, invalid, 1.0f), BREAK_FLOW_INVALID);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    invalid.index = UINT32_MAX;
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, invalid, 1.0f), BREAK_FLOW_INVALID);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    invalid.index = ECS_MAX_ENTITIES - 1u;
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, invalid, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 3u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}

TEST_MAIN_BEGIN()
    RUN_TEST(event_math_and_sequence_drive_real_entity_actions);
    RUN_TEST(targeted_post_preserves_default_and_targets_each_event_entity);
    RUN_TEST(discard_entity_cancels_delay_without_touching_other_events);
    RUN_TEST(discard_entity_is_allowed_after_graph_revision_changes);
    RUN_TEST(discard_entity_does_not_match_a_new_generation);
    RUN_TEST(all_arithmetic_nodes_produce_hand_computed_results);
    RUN_TEST(comparison_and_branch_select_true_then_false);
    RUN_TEST(equal_and_greater_comparisons_cover_true_and_false_branches);
    RUN_TEST(delay_waits_two_ticks_and_event_queue_is_bounded);
    RUN_TEST(node_budget_resumes_across_frames_without_partial_node_actions);
    RUN_TEST(node_costlier_than_the_whole_budget_is_dropped_and_does_not_block_the_queue);
    RUN_TEST(action_failure_restores_world_queue_tick_and_graph_edit_requires_reset);
    RUN_TEST(divide_by_zero_is_atomic_and_returns_failure);
    RUN_TEST(delay_continuations_preserve_fifo_with_following_events);
    RUN_TEST(failed_sequence_restores_sequence_and_retry_has_no_duplicates_or_loss);
    RUN_TEST(invalid_event_value_source_rolls_back_entire_tick);
    RUN_TEST(non_owner_thread_cannot_mutate_runtime);
    RUN_TEST(camera_view_shake_node_drives_movie_view);
    RUN_TEST(view_shake_requires_the_node_entity_to_be_the_local_player);
    RUN_TEST(view_shake_is_rolled_back_when_the_entity_action_commit_fails);
    RUN_TEST(view_shake_is_rolled_back_when_a_later_output_cannot_be_queued);
    RUN_TEST(sequence_exhaustion_during_lazy_camera_scheduling_restores_view_shake);
    RUN_TEST(view_shake_added_before_reset_uses_the_same_rollback);
    RUN_TEST(view_shake_ex_trigger_maps_all_parameters);
    RUN_TEST(view_shake_ex_frequency_updates_only_frequency_and_stop_interrupts);
    RUN_TEST(view_shake_ex_presets_replace_parameters_and_out_of_range_uses_ports);
    RUN_TEST(view_shake_ex_is_rolled_back_when_the_entity_action_commit_fails);
    RUN_TEST(camera_nodes_activate_from_scalar_math_and_vector_events);
    RUN_TEST(camera_value_activation_requires_the_local_entity);
    RUN_TEST(camera_value_activation_and_inputs_roll_back_with_the_tick);
    RUN_TEST(camera_scalar_activation_preserves_the_nonzero_target_port);
    RUN_TEST(camera_scalar_activation_fans_out_to_every_matching_input);
    RUN_TEST(camera_vector_activation_fans_out_and_posts_keep_their_payload_kind);
    RUN_TEST(camera_regular_update_emits_current_values_each_tick);
    RUN_TEST(camera_regular_update_uses_node_id_order_and_preserves_budget_prefix);
    RUN_TEST(camera_active_port_controls_regular_update_from_the_next_tick);
    RUN_TEST(camera_regular_update_emits_vectors_and_checks_the_source_entity);
    RUN_TEST(camera_position_activation_preserves_an_enabled_regular_update);
    RUN_TEST(camera_nodes_do_not_share_regular_update_state);
    RUN_TEST(camera_reset_recomputes_regular_update_from_the_edited_active_value);
    RUN_TEST(non_local_camera_active_activation_does_not_change_regular_state);
    RUN_TEST(camera_regular_update_defers_until_pending_events_free_capacity);
    RUN_TEST(camera_regular_updates_exceeding_event_capacity_all_make_progress);
    RUN_TEST(camera_regular_updates_fit_around_a_nearly_full_default_queue);
    RUN_TEST(camera_regular_update_left_by_timeout_is_not_enqueued_twice);
    RUN_TEST(camera_regular_update_does_not_block_a_delay_continuation);
    RUN_TEST(camera_host_setter_rejects_nonfinite_components_atomically);
    RUN_TEST(camera_regular_update_rejects_a_direct_nonfinite_write);
    RUN_TEST(camera_activation_rejects_a_direct_nonfinite_write);
    RUN_TEST(camera_large_direction_event_produces_a_finite_unit_direction);
    RUN_TEST(camera_tiny_direction_event_produces_a_finite_unit_direction);
    RUN_TEST(targeted_post_rejects_out_of_range_indices_without_queue_changes);
TEST_MAIN_END()
