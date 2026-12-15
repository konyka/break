#include "test_framework.h"
#include <kernel/break_flow.h>
#include <stdint.h>
#include <string.h>

#define HEADER_SIZE 48u
#define NODE_SIZE 132u
#define LINK_SIZE 24u

static void put32(u8 *p, u32 v) {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static BreakFlowNodeDesc desc(BreakFlowNodeType type) {
    BreakFlowNodeDesc d;
    memset(&d, 0, sizeof(d));
    d.type = type;
    d.event_key = type == BREAK_FLOW_NODE_EVENT ? 42u : 0u;
    d.delay_ticks = type == BREAK_FLOW_NODE_DELAY ? 2u : 0u;
    d.entity.index = 7u;
    d.entity.generation = 9u;
    d.item_id = 3u;
    d.a = 2.5f;
    d.b = -3.0f;
    return d;
}

static bool add(BreakFlowGraph *g, BreakFlowNodeType type, u32 *id) {
    BreakFlowNodeDesc d = desc(type);
    return break_flow_node_add(g, &d, id) == BREAK_FLOW_OK;
}

static bool add_link(BreakFlowGraph *g, u32 sn, u32 sp, u32 tn, u32 tp,
                 BreakFlowPortKind kind, u32 *id) {
    BreakFlowLinkDesc d = {kind, sn, sp, tn, tp};
    return break_flow_link_add(g, &d, id) == BREAK_FLOW_OK;
}

static usize fixture(BreakFlowGraph **out, u8 bytes[512]) {
    BreakFlowConfig cfg = {8u, 16u};
    BreakFlowGraph *g = break_flow_graph_create(&cfg);
    u32 event = 0, math = 0, branch = 0, edge = 0;
    if (!g || !add(g, BREAK_FLOW_NODE_EVENT, &event) ||
        !add(g, BREAK_FLOW_NODE_MATH_ADD, &math) ||
        !add(g, BREAK_FLOW_NODE_BRANCH, &branch) ||
        !add_link(g, event, BREAK_FLOW_EVENT_VALUE_OUT, math,
              BREAK_FLOW_MATH_INPUT_A, BREAK_FLOW_PORT_VALUE, &edge) ||
        !add_link(g, math, BREAK_FLOW_MATH_VALUE_OUT, branch,
              BREAK_FLOW_BRANCH_CONDITION, BREAK_FLOW_PORT_VALUE, &edge)) {
        break_flow_graph_destroy(g);
        return 0u;
    }
    usize len = 0u;
    if (break_flow_serialize(g, bytes, 512u, &len) != BREAK_FLOW_OK) len = 0u;
    if (len == 0u) break_flow_graph_destroy(g);
    *out = len ? g : NULL;
    return len;
}

static void expect_invalid(const u8 *bytes, usize len) {
    BreakFlowGraph *loaded = (BreakFlowGraph *)(uintptr_t)1u;
    ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_INVALID);
    ASSERT_TRUE(loaded == NULL);
}

TEST(round_trip_preserves_ids_ports_properties_and_next_ids) {
    BreakFlowGraph *original = NULL;
    u8 bytes[512];
    usize len = fixture(&original, bytes);
    ASSERT_TRUE(len > HEADER_SIZE);
    BreakFlowGraph *loaded = NULL;
    ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_OK);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(break_flow_graph_node_count(loaded), 3u);
    ASSERT_EQ(break_flow_graph_link_count(loaded), 2u);
    for (u32 i = 0; i < 3u; i++) {
        u32 a_id = 0, b_id = 0;
        BreakFlowNodeDesc a, b;
        ASSERT_EQ(break_flow_node_at(original, i, &a_id, &a), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_node_at(loaded, i, &b_id, &b), BREAK_FLOW_OK);
        ASSERT_EQ(a_id, b_id);
        ASSERT_EQ(a.type, b.type);
        ASSERT_EQ(a.event_key, b.event_key);
        ASSERT_EQ(a.entity.index, b.entity.index);
        ASSERT_EQ(a.entity.generation, b.entity.generation);
        ASSERT_EQ(a.item_id, b.item_id);
        ASSERT_EQ(a.delay_ticks, b.delay_ticks);
        ASSERT_STR_EQ(a.name, b.name);
        ASSERT_TRUE(memcmp(&a.a, &b.a, sizeof(f32) * 3u) == 0);
    }
    BreakFlowLinkDesc edge;
    u32 edge_id = 0;
    ASSERT_EQ(break_flow_link_at(loaded, 1u, &edge_id, &edge), BREAK_FLOW_OK);
    ASSERT_EQ(edge.source_node, 2u);
    ASSERT_EQ(edge.source_port, BREAK_FLOW_MATH_VALUE_OUT);
    ASSERT_EQ(edge.target_node, 3u);
    ASSERT_EQ(edge.target_port, BREAK_FLOW_BRANCH_CONDITION);
    break_flow_graph_destroy(loaded);
    break_flow_graph_destroy(original);

    BreakFlowGraph *holes = break_flow_graph_create(NULL);
    u32 id = 0;
    ASSERT_TRUE(add(holes, BREAK_FLOW_NODE_SEQUENCE, &id));
    ASSERT_EQ(break_flow_node_remove(holes, id), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_serialize(holes, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
    loaded = NULL;
    ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_OK);
    ASSERT_TRUE(add(loaded, BREAK_FLOW_NODE_SEQUENCE, &id));
    ASSERT_EQ(id, 2u);
    break_flow_graph_destroy(loaded);
    break_flow_graph_destroy(holes);
}

static u64 fnv1a(const u8 *p, usize n) {
    u64 h = 0xcbf29ce484222325ull;
    for (usize i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

/* Cross-architecture golden: the fixture's bytes are fixed by the format
 * (little-endian fields, IEEE floats, zero padding), so x86-64 and arm64,
 * which both run this test in CI, must produce the same length and hash.
 * A host-endian write, struct padding leaking into the stream or an
 * uninitialized byte changes the hash. Reloading the bytes and writing them
 * again must reproduce them exactly. */
TEST(serialized_bytes_match_the_cross_architecture_golden) {
    BreakFlowGraph *g = NULL;
    u8 bytes[512];
    /* a filled buffer makes any byte the writer leaves untouched visible */
    memset(bytes, 0xA5, sizeof(bytes));
    usize len = fixture(&g, bytes);
    ASSERT_EQ(len, (usize)492u);
    ASSERT_EQ(fnv1a(bytes, len), UINT64_C(0x6fc17e0ff3e4358a));
    BreakFlowGraph *loaded = NULL;
    ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_OK);
    u8 again[512];
    memset(again, 0xA5, sizeof(again));
    usize again_len = 0u;
    ASSERT_EQ(break_flow_serialize(loaded, again, sizeof(again), &again_len), BREAK_FLOW_OK);
    ASSERT_EQ(again_len, len);
    ASSERT_EQ(memcmp(again, bytes, len), 0);
    break_flow_graph_destroy(loaded);
    break_flow_graph_destroy(g);
}

TEST(serialization_capacity_is_checked_without_success_length) {
    BreakFlowGraph *original = NULL;
    u8 bytes[512];
    usize len = fixture(&original, bytes);
    ASSERT_TRUE(len > 0u);
    u8 small[16];
    memset(small, 0xA5, sizeof(small));
    usize written = 777u;
    ASSERT_EQ(break_flow_serialize(original, small, sizeof(small), &written),
              BREAK_FLOW_OVERLOAD);
    ASSERT_EQ(written, 777u);
    usize required = 0u;
    ASSERT_EQ(break_flow_serialized_size(original, &required), BREAK_FLOW_OK);
    ASSERT_EQ(required, len);
    break_flow_graph_destroy(original);
}

TEST(header_length_version_count_and_truncation_are_rejected) {
    BreakFlowGraph *original = NULL;
    u8 bytes[512];
    usize len = fixture(&original, bytes);
    ASSERT_TRUE(len > 0u);
    u8 bad[513];
    memcpy(bad, bytes, len);
    put32(bad + 8u, BREAK_FLOW_SERIAL_VERSION + 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 12u, HEADER_SIZE - 4u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 16u, (u32)len - 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 20u, 0u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 28u, BREAK_FLOW_HARD_MAX_NODES + 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 32u, BREAK_FLOW_HARD_MAX_LINKS + 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 36u, 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 40u, 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 36u, 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + 44u, 1u);
    expect_invalid(bad, len);
    expect_invalid(bytes, len - 1u);
    memcpy(bad, bytes, len);
    bad[len] = 0u;
    expect_invalid(bad, len + 1u);
    break_flow_graph_destroy(original);
}

TEST(node_records_validate_identity_names_types_and_ranges) {
    BreakFlowGraph *original = NULL;
    u8 bytes[512];
    usize len = fixture(&original, bytes);
    ASSERT_TRUE(len > 0u);
    u8 bad[512];
    memcpy(bad, bytes, len);
    put32(bad + HEADER_SIZE, 0u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + HEADER_SIZE + NODE_SIZE, 1u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + HEADER_SIZE + 4u, 0u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + HEADER_SIZE + 8u, 0u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    bad[HEADER_SIZE + 12u] = 1u;
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + HEADER_SIZE + 44u, 0u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + HEADER_SIZE + 64u, 0x7fc00000u);
    expect_invalid(bad, len);
    break_flow_graph_destroy(original);

    BreakFlowGraph *delay_graph = break_flow_graph_create(NULL);
    u32 delay = 0;
    ASSERT_TRUE(add(delay_graph, BREAK_FLOW_NODE_DELAY, &delay));
    ASSERT_EQ(break_flow_serialize(delay_graph, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
    put32(bytes + HEADER_SIZE + 60u, 0u);
    expect_invalid(bytes, len);
    break_flow_graph_destroy(delay_graph);
}

TEST(entity_handle_indices_are_range_validated) {
    BreakFlowGraph *g = break_flow_graph_create(NULL);
    u32 action = 0u;
    ASSERT_TRUE(add(g, BREAK_FLOW_NODE_ENTITY_SET_POSITION, &action));
    u8 bytes[512];
    usize len = 0u;
    ASSERT_EQ(break_flow_serialize(g, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
    put32(bytes + HEADER_SIZE + 48u, 0u);
    expect_invalid(bytes, len);
    put32(bytes + HEADER_SIZE + 48u, ECS_MAX_ENTITIES);
    expect_invalid(bytes, len);
    break_flow_graph_destroy(g);
}

TEST(link_references_ports_and_cycles_are_rejected) {
    BreakFlowGraph *original = NULL;
    u8 bytes[512];
    usize len = fixture(&original, bytes);
    ASSERT_TRUE(len > 0u);
    const usize links = HEADER_SIZE + 3u * NODE_SIZE;
    u8 bad[512];
    memcpy(bad, bytes, len);
    put32(bad + links + 8u, 99u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + links + 16u, 99u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + links + 20u, 99u);
    expect_invalid(bad, len);
    memcpy(bad, bytes, len);
    put32(bad + links + LINK_SIZE, 1u);
    expect_invalid(bad, len);
    break_flow_graph_destroy(original);

    BreakFlowGraph *g = break_flow_graph_create(NULL);
    u32 a = 0, b = 0, c = 0, edge = 0;
    ASSERT_TRUE(add(g, BREAK_FLOW_NODE_DELAY, &a));
    ASSERT_TRUE(add(g, BREAK_FLOW_NODE_DELAY, &b));
    ASSERT_TRUE(add(g, BREAK_FLOW_NODE_DELAY, &c));
    ASSERT_TRUE(add_link(g, a, BREAK_FLOW_DELAY_EXEC_OUT, b, BREAK_FLOW_EXEC_IN,
                     BREAK_FLOW_PORT_EXEC, &edge));
    ASSERT_TRUE(add_link(g, c, BREAK_FLOW_DELAY_EXEC_OUT, a, BREAK_FLOW_EXEC_IN,
                     BREAK_FLOW_PORT_EXEC, &edge));
    ASSERT_EQ(break_flow_serialize(g, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
    put32(bytes + HEADER_SIZE + 3u * NODE_SIZE + LINK_SIZE + 8u, b);
    expect_invalid(bytes, len);
    break_flow_graph_destroy(g);
}

TEST(camera_shake_node_roundtrips_current_and_reads_v1) {
    BreakFlowGraph *g = break_flow_graph_create(NULL);
    BreakFlowNodeDesc d = desc(BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE);
    d.d = 1.0f;
    d.e = 2.0f;
    d.f = 3.0f;
    d.g = 4.0f;
    d.h = 5.0f;
    d.i = 6.0f;
    u32 id = 0u;
    u8 bytes[256];
    usize len = 0u;
    ASSERT_NOT_NULL(g);
    ASSERT_EQ(break_flow_node_add(g, &d, &id), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_serialize(g, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
    ASSERT_EQ(len, 48u + 132u);
    ASSERT_EQ(get32(bytes + 8u), 3u);
    BreakFlowGraph *loaded = NULL;
    ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_OK);
    BreakFlowNodeDesc out;
    ASSERT_EQ(break_flow_node_get(loaded, id, &out), BREAK_FLOW_OK);
    ASSERT_EQ(out.type, BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE);
    ASSERT_FLOAT_EQ(out.d, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(out.e, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(out.f, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(out.g, 4.0f, 0.0);
    ASSERT_FLOAT_EQ(out.h, 5.0f, 0.0);
    ASSERT_FLOAT_EQ(out.i, 6.0f, 0.0);
    break_flow_graph_destroy(loaded);
    u8 legacy[48u + 80u];
    memset(legacy, 0, sizeof(legacy));
    memcpy(legacy, bytes, 48u + 76u);
    put32(legacy + 8u, 1u);
    put32(legacy + 16u, (u32)sizeof(legacy));
    loaded = NULL;
    ASSERT_EQ(break_flow_deserialize(legacy, sizeof(legacy), &loaded), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_node_get(loaded, id, &out), BREAK_FLOW_OK);
    ASSERT_FLOAT_EQ(out.d, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(out.i, 0.0f, 0.0);
    break_flow_graph_destroy(loaded);
    break_flow_graph_destroy(g);
}

static void put_f32(u8 *p, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    put32(p, bits);
}

/* An Event (key 42) feeding a Sequence and a Delay, written byte by byte in
 * the v1 (80-byte nodes, reserved word at 76) or v2 (104-byte nodes,
 * d..i at 76..96, reserved word at 100) layout. */
static usize legacy_fixture(u32 version, u8 *out) {
    const usize node = version == 1u ? 80u : 104u;
    const usize total = HEADER_SIZE + 3u * node + 2u * LINK_SIZE;
    static const char *const names[3] = {"enter", "seq", "wait"};
    const u32 types[3] = {BREAK_FLOW_NODE_EVENT, BREAK_FLOW_NODE_SEQUENCE,
                          BREAK_FLOW_NODE_DELAY};
    memset(out, 0, total);
    memcpy(out, "BREAKFG", 8u);
    put32(out + 8u, version);
    put32(out + 12u, HEADER_SIZE);
    put32(out + 16u, (u32)total);
    put32(out + 20u, 8u);
    put32(out + 24u, 8u);
    put32(out + 28u, 3u);
    put32(out + 32u, 2u);
    put32(out + 36u, 4u);
    put32(out + 40u, 3u);
    for (u32 i = 0u; i < 3u; ++i) {
        u8 *r = out + HEADER_SIZE + i * node;
        put32(r, i + 1u);
        put32(r + 4u, types[i]);
        put32(r + 8u, (u32)strlen(names[i]));
        memcpy(r + 12u, names[i], strlen(names[i]));
        if (types[i] == BREAK_FLOW_NODE_EVENT) put32(r + 44u, 42u);
        if (types[i] == BREAK_FLOW_NODE_DELAY) put32(r + 60u, 7u);
        put_f32(r + 64u, 1.5f + (f32)i);
        if (version == 2u) put_f32(r + 76u, 9.25f + (f32)i);
    }
    u8 *l = out + HEADER_SIZE + 3u * node;
    const u32 links[2][5] = {{1u, BREAK_FLOW_EVENT_EXEC_OUT, 2u, BREAK_FLOW_EXEC_IN, 0u},
                             {2u, BREAK_FLOW_SEQUENCE_OUT_1, 3u, BREAK_FLOW_EXEC_IN, 0u}};
    for (u32 i = 0u; i < 2u; ++i) {
        put32(l + i * LINK_SIZE, i + 1u);
        put32(l + i * LINK_SIZE + 4u, BREAK_FLOW_PORT_EXEC);
        put32(l + i * LINK_SIZE + 8u, links[i][0]);
        put32(l + i * LINK_SIZE + 12u, links[i][1]);
        put32(l + i * LINK_SIZE + 16u, links[i][2]);
        put32(l + i * LINK_SIZE + 20u, links[i][3]);
    }
    return total;
}

TEST(camera_shake_ex_roundtrips_v3_and_legacy_fixtures_stay_readable) {
    BreakFlowGraph *g = break_flow_graph_create(NULL);
    BreakFlowNodeDesc d = desc(BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX);
    d.g = -1.0f;
    d.h = 14.0f;
    d.i = 1.0f;
    d.j = 2.0f;
    d.k = 1.0f;
    d.l = 30.0f;
    d.m = 0.4f;
    d.n = 1.5f;
    d.view_shake_flags = 0x0cu;
    d.view_shake_preset = 2;
    u32 id = 0u;
    u8 bytes[512];
    usize len = 0u;
    ASSERT_NOT_NULL(g);
    ASSERT_EQ(break_flow_node_add(g, &d, &id), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_serialize(g, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
    ASSERT_EQ(len, HEADER_SIZE + NODE_SIZE);
    ASSERT_EQ(get32(bytes + 8u), 3u);
    BreakFlowGraph *loaded = NULL;
    ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_OK);
    BreakFlowNodeDesc out;
    ASSERT_EQ(break_flow_node_get(loaded, id, &out), BREAK_FLOW_OK);
    ASSERT_EQ(out.type, BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX);
    ASSERT_FLOAT_EQ(out.g, -1.0f, 0.0);
    ASSERT_FLOAT_EQ(out.h, 14.0f, 0.0);
    ASSERT_FLOAT_EQ(out.i, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(out.j, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(out.k, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(out.l, 30.0f, 0.0);
    ASSERT_FLOAT_EQ(out.m, 0.4f, 0.0);
    ASSERT_FLOAT_EQ(out.n, 1.5f, 0.0);
    ASSERT_EQ(out.view_shake_flags, 0x0cu);
    ASSERT_EQ(out.view_shake_preset, 2);
    break_flow_graph_destroy(loaded);
    const i32 presets[2] = {-1, INT32_MIN};
    for (u32 p = 0u; p < 2u; ++p) {
        d.view_shake_preset = presets[p];
        ASSERT_EQ(break_flow_node_set(g, id, &d), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_serialize(g, bytes, sizeof(bytes), &len), BREAK_FLOW_OK);
        loaded = NULL;
        ASSERT_EQ(break_flow_deserialize(bytes, len, &loaded), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_node_get(loaded, id, &out), BREAK_FLOW_OK);
        ASSERT_EQ(out.view_shake_preset, presets[p]);
        break_flow_graph_destroy(loaded);
    }
    /* each version rejects a non-zero word in its own reserved slot */
    put32(bytes + HEADER_SIZE + 128u, 1u);
    expect_invalid(bytes, len);
    break_flow_graph_destroy(g);

    for (u32 version = 1u; version <= 2u; ++version) {
        u8 legacy[512];
        usize legacy_len = legacy_fixture(version, legacy);
        loaded = NULL;
        ASSERT_EQ(break_flow_deserialize(legacy, legacy_len, &loaded), BREAK_FLOW_OK);
        ASSERT_EQ(break_flow_graph_node_count(loaded), 3u);
        ASSERT_EQ(break_flow_graph_link_count(loaded), 2u);
        for (u32 n = 0u; n < 3u; ++n) {
            ASSERT_EQ(break_flow_node_at(loaded, n, &id, &out), BREAK_FLOW_OK);
            ASSERT_EQ(id, n + 1u);
            ASSERT_FLOAT_EQ(out.a, 1.5f + (f32)n, 0.0);
            ASSERT_FLOAT_EQ(out.d, version == 2u ? 9.25f + (f32)n : 0.0f, 0.0);
            ASSERT_FLOAT_EQ(out.j, 0.0f, 0.0);
            ASSERT_FLOAT_EQ(out.n, 0.0f, 0.0);
            ASSERT_EQ(out.view_shake_flags, 0u);
            ASSERT_EQ(out.view_shake_preset, 0);
        }
        ASSERT_EQ(break_flow_node_at(loaded, 2u, &id, &out), BREAK_FLOW_OK);
        ASSERT_EQ(out.delay_ticks, 7u);
        BreakFlowLinkDesc link;
        u32 link_id = 0u;
        ASSERT_EQ(break_flow_link_at(loaded, 1u, &link_id, &link), BREAK_FLOW_OK);
        ASSERT_EQ(link_id, 2u);
        ASSERT_EQ(link.source_node, 2u);
        ASSERT_EQ(link.source_port, BREAK_FLOW_SEQUENCE_OUT_1);
        ASSERT_EQ(link.target_node, 3u);
        break_flow_graph_destroy(loaded);
        const usize reserved = HEADER_SIZE + (version == 1u ? 76u : 100u);
        put32(legacy + reserved, 1u);
        expect_invalid(legacy, legacy_len);
    }
}

TEST_MAIN_BEGIN()
    RUN_TEST(serialized_bytes_match_the_cross_architecture_golden);
    RUN_TEST(round_trip_preserves_ids_ports_properties_and_next_ids);
    RUN_TEST(serialization_capacity_is_checked_without_success_length);
    RUN_TEST(header_length_version_count_and_truncation_are_rejected);
    RUN_TEST(node_records_validate_identity_names_types_and_ranges);
    RUN_TEST(entity_handle_indices_are_range_validated);
    RUN_TEST(link_references_ports_and_cycles_are_rejected);
    RUN_TEST(camera_shake_node_roundtrips_current_and_reads_v1);
    RUN_TEST(camera_shake_ex_roundtrips_v3_and_legacy_fixtures_stay_readable);
TEST_MAIN_END()
