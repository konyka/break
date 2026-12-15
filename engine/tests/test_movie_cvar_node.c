/* test_movie_cvar_node.c - the reference Track View console variable node
 * (CAnimCVarNode, the reference CVarNode.cpp). */

#include "test_framework.h"

#include <movie/movie_cvar_node.h>
#include <stdio.h>
#include <string.h>

typedef struct Console {
    bool exists;
    f32 value;
    u32 sets;
    char last_name[64];
} Console;

static bool get_cvar(void *user, const char *name, f32 *out) {
    Console *c = (Console *)user;
    if (!c->exists || strcmp(name, "r_fog") != 0) return false;
    *out = c->value;
    return true;
}

static bool set_cvar(void *user, const char *name, f32 value) {
    Console *c = (Console *)user;
    snprintf(c->last_name, sizeof(c->last_name), "%s", name);
    if (!c->exists || strcmp(name, "r_fog") != 0) return false;
    c->value = value;
    c->sets++;
    return true;
}

static void node_start(MovieCVarNode *node, Console *c, const char *name) {
    MovieCVarNodeHooks hooks = {c, get_cvar, set_cvar};
    movie_cvar_node_init(node, name, &hooks);
}

/* SetName reads the variable's current value into the node (m_value), or
 * keeps -1e-20 when there is no such variable. */
TEST(the_node_starts_from_the_variable_value) {
    static MovieCVarNode node;
    Console c = {true, 0.5f, 0u, ""};
    node_start(&node, &c, "r_fog");
    ASSERT_FLOAT_EQ(node.value, 0.5f, 0.0);
    c.exists = false;
    node_start(&node, &c, "r_fog");
    ASSERT_FLOAT_EQ(node.value, -1e-20f, 0.0);
    ASSERT_STR_EQ(node.name, "r_fog");
}

/* Animate sets the variable only when the track value differs from the
 * node's last value; without a track nothing changes. Reset puts the last
 * value back to -1e-20, so the next frame sets the variable again even at
 * the same value. */
TEST(animate_sets_the_variable_when_the_value_changes) {
    static MovieCVarNode node;
    Console c = {true, 1.0f, 0u, ""};
    node_start(&node, &c, "r_fog");
    movie_cvar_node_animate(&node, 0.5f);
    ASSERT_EQ(c.sets, 0u);
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 1.0f, 4.0f, false));
    movie_cvar_node_animate(&node, 0.0f);
    ASSERT_EQ(c.sets, 1u);
    ASSERT_FLOAT_EQ(c.value, 0.0f, 0.0);
    movie_cvar_node_animate(&node, 0.0f);
    ASSERT_EQ(c.sets, 1u);
    movie_cvar_node_animate(&node, 1.0f);
    ASSERT_EQ(c.sets, 2u);
    ASSERT_FLOAT_EQ(c.value, 4.0f, 1e-6);
    ASSERT_FLOAT_EQ(node.value, 4.0f, 1e-6);
    movie_cvar_node_reset(&node);
    ASSERT_FLOAT_EQ(node.value, -1e-20f, 0.0);
    movie_cvar_node_animate(&node, 1.0f);
    ASSERT_EQ(c.sets, 3u);
    /* an empty track gives its default (0) */
    movie_float_track_init(&node.track);
    movie_cvar_node_animate(&node, 2.0f);
    ASSERT_EQ(c.sets, 4u);
    ASSERT_FLOAT_EQ(c.value, 0.0f, 0.0);
}

/* A missing variable is looked up by name every time and nothing is set,
 * but the node still keeps the new value (the reference sets m_value
 * first). */
TEST(a_missing_variable_is_not_created) {
    static MovieCVarNode node;
    Console c = {false, 0.0f, 0u, ""};
    node_start(&node, &c, "r_fog");
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 2.0f, true));
    movie_cvar_node_animate(&node, 0.0f);
    ASSERT_EQ(c.sets, 0u);
    ASSERT_STR_EQ(c.last_name, "r_fog");
    ASSERT_FLOAT_EQ(node.value, 2.0f, 0.0);
    movie_cvar_node_animate(NULL, 0.0f);
    movie_cvar_node_reset(NULL);
}

TEST(track_mask_controls_the_value_track) {
    static MovieCVarNode node;
    Console c = {true, 1.0f, 0u, ""};
    node_start(&node, &c, "r_fog");
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 4.0f, false));
    node.track_mask = 1u << 5;
    movie_cvar_node_animate(&node, 0.0f);
    ASSERT_EQ(c.sets, 0u);
    ASSERT_EQ(node.value, 1.0f);
    node.track_mask = 0u;
    movie_cvar_node_animate(&node, 0.0f);
    ASSERT_EQ(c.sets, 1u);
    ASSERT_EQ(node.value, 4.0f);
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_node_starts_from_the_variable_value);
    RUN_TEST(animate_sets_the_variable_when_the_value_changes);
    RUN_TEST(a_missing_variable_is_not_created);
    RUN_TEST(track_mask_controls_the_value_track);
TEST_MAIN_END()
