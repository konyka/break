/* test_movie_script_var_node.c - the reference Track View script variable
 * node (CAnimScriptVarNode, the reference ScriptVarNode.cpp). */

#include "test_framework.h"

#include <movie/movie_script_var_node.h>
#include <stdio.h>
#include <string.h>

typedef struct Script {
    char log[512];
    bool has_table;
} Script;

static void set_global(void *user, const char *name, f32 value) {
    Script *s = (Script *)user;
    char line[160];
    snprintf(line, sizeof(line), "G %s=%g;", name, (double)value);
    strncat(s->log, line, sizeof(s->log) - strlen(s->log) - 1u);
}

static bool set_in_table(void *user, const char *table, const char *key, f32 value) {
    Script *s = (Script *)user;
    char line[160];
    if (!s->has_table) return false;
    snprintf(line, sizeof(line), "T %s[%s]=%g;", table, key, (double)value);
    strncat(s->log, line, sizeof(s->log) - strlen(s->log) - 1u);
    return true;
}

static void start(MovieScriptVarNode *node, Script *s, const char *name) {
    MovieScriptVarNodeHooks hooks = {s, set_global, set_in_table};
    memset(s, 0, sizeof(*s));
    s->has_table = true;
    movie_script_var_node_init(node, name, &hooks);
}

/* The node starts at -1e-20 (it does not read the script value, unlike the
 * CVar node). A name without a dot is a global; with one, the part before
 * the first dot is a global table and the rest the key in it. The value is
 * set when the track value changes; Reset forgets it. */
TEST(the_node_sets_a_global_or_a_table_field) {
    static MovieScriptVarNode node;
    Script s;
    start(&node, &s, "Speed");
    ASSERT_FLOAT_EQ(node.value, -1e-20f, 0.0);
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 2.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 1.0f, 4.0f, false));
    movie_script_var_node_animate(&node, 0.0f);
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "G Speed=2;");
    movie_script_var_node_reset(&node);
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "G Speed=2;G Speed=2;");
    start(&node, &s, "Player.speed.max");
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 3.0f, true));
    movie_script_var_node_animate(&node, 0.5f);
    ASSERT_STR_EQ(s.log, "T Player[speed.max]=3;");
}

/* A missing table sets nothing (GetGlobalValue fails); the node still
 * keeps the value, so the same value is not tried again. Without a track
 * nothing happens. */
TEST(a_missing_table_sets_nothing) {
    static MovieScriptVarNode node;
    Script s;
    /* without a track the node keeps its own value and sets nothing (an
     * empty track would give 0) */
    start(&node, &s, "Plain");
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "");
    ASSERT_FLOAT_EQ(node.value, -1e-20f, 0.0);
    start(&node, &s, "Gone.x");
    s.has_table = false;
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "");
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 1.0f, true));
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "");
    ASSERT_FLOAT_EQ(node.value, 1.0f, 0.0);
    s.has_table = true;
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "");
    /* a leading dot is an empty table name */
    start(&node, &s, ".x");
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 5.0f, true));
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "T [x]=5;");
    movie_script_var_node_animate(NULL, 0.0f);
    movie_script_var_node_reset(NULL);
}

TEST(track_mask_controls_script_values) {
    static MovieScriptVarNode node;
    Script s;
    start(&node, &s, "Speed");
    node.has_value = true;
    ASSERT_TRUE(movie_float_track_set_value(&node.track, 0.0f, 2.0f, false));
    node.track_mask = 1u << 5;
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "");
    node.track_mask = 0u;
    movie_script_var_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(s.log, "G Speed=2;");
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_node_sets_a_global_or_a_table_field);
    RUN_TEST(a_missing_table_sets_nothing);
    RUN_TEST(track_mask_controls_script_values);
TEST_MAIN_END()
