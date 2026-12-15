/* test_movie_material_node.c - the reference Track View material node
 * (CAnimMaterialNode, the reference MaterialNode.cpp). */

#include "test_framework.h"

#include <movie/movie_material_node.h>
#include <stdio.h>
#include <string.h>

typedef struct Materials {
    char log[1024];
    u32 finds;
    i32 sub_count;      /* sub-materials of "Rock" */
    u32 shader_params;  /* shader parameters of every material */
    bool no_resources;
} Materials;

static void logf_(Materials *m, const char *line) {
    strncat(m->log, line, sizeof(m->log) - strlen(m->log) - 1u);
}

static bool find(void *user, const char *name, i32 sub, u32 *out_shader_params) {
    Materials *m = (Materials *)user;
    char line[128];
    m->finds++;
    if (strcmp(name, "Rock") != 0) return false;
    if (sub >= 0 && sub >= m->sub_count) return false;
    if (m->no_resources) return false;
    snprintf(line, sizeof(line), "find %s %d;", name, (int)sub);
    logf_(m, line);
    *out_shader_params = m->shader_params;
    return true;
}

static void set_float(void *user, const char *name, i32 sub, MovieMaterialParam param,
                      u32 index, f32 value) {
    char line[128];
    snprintf(line, sizeof(line), "%s/%d p%d[%u]=%g;", name, (int)sub, (int)param,
             (unsigned)index, (double)value);
    logf_((Materials *)user, line);
}

static void set_color(void *user, const char *name, i32 sub, MovieMaterialParam param,
                      MovieVec3 value) {
    char line[128];
    snprintf(line, sizeof(line), "%s/%d c%d=%g,%g,%g;", name, (int)sub, (int)param,
             (double)value.x, (double)value.y, (double)value.z);
    logf_((Materials *)user, line);
}

static void start(MovieMaterialNode *node, Materials *m, const char *name) {
    MovieMaterialNodeHooks hooks = {m, find, set_float, set_color};
    memset(m, 0, sizeof(*m));
    m->sub_count = 2;
    m->shader_params = 2u;
    movie_material_node_init(node, name, &hooks);
}

static MovieMaterialTrack *add(MovieMaterialNode *node, i32 param) {
    MovieMaterialTrack *t = movie_material_node_add_track(node, param);
    return t;
}

/* Each track writes its parameter in track order: opacity and shininess
 * as floats, diffuse / specular / emission as colours (the sub-tracks
 * x, y, z as r, g, b), shader parameter n (param 200 + n - 1) only when the
 * material has that many. Ambient is accepted but never written (the
 * reference has no case for it). */
TEST(the_tracks_write_the_material_parameters) {
    static MovieMaterialNode node;
    Materials m;
    MovieMaterialTrack *t;
    start(&node, &m, "Rock");
    t = add(&node, MOVIE_MATERIAL_DIFFUSE);
    ASSERT_NOT_NULL(t);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.5f, true));
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[2], 0.0f, 1.0f, true));
    t = add(&node, MOVIE_MATERIAL_OPACITY);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 1.0f, 1.0f, false));
    t = add(&node, MOVIE_MATERIAL_AMBIENT);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 9.0f, true));
    t = add(&node, MOVIE_MATERIAL_SHININESS);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 32.0f, true));
    t = add(&node, MOVIE_MATERIAL_SHADER_PARAM_1 + 1);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 7.0f, true));
    t = add(&node, MOVIE_MATERIAL_SHADER_PARAM_1 + 2);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 8.0f, true));
    add(&node, MOVIE_MATERIAL_SPECULAR);
    add(&node, MOVIE_MATERIAL_EMISSION);
    movie_material_node_animate(&node, 1.0f);
    ASSERT_STR_EQ(m.log,
                  "find Rock -1;"
                  "Rock/-1 c103=0.5,0,1;"
                  "Rock/-1 p101[0]=1;"
                  "Rock/-1 p106[0]=32;"
                  "Rock/-1 p200[1]=7;"
                  "Rock/-1 c104=0,0,0;"
                  "Rock/-1 c105=0,0,0;");
}

/* "Name.[n]" picks sub-material n - 1 of Name; n below 1, beyond the
 * sub-materials or missing sets nothing; an unknown material or one
 * without shader resources sets nothing; with no tracks the material is
 * not even looked up. */
TEST(sub_materials_and_lookups) {
    static MovieMaterialNode node;
    Materials m;
    MovieMaterialTrack *t;
    start(&node, &m, "Rock");
    movie_material_node_animate(&node, 0.0f);
    ASSERT_EQ(m.finds, 0u);
    static const char *const names[] = {"Rock.[2]", "Rock.[0]", "Rock.[3]", "Rock.[", "Sand",
                                        "Rock.[x]"};
    static const char *const logs[] = {"find Rock 1;Rock/1 p101[0]=0.5;", "", "", "", "", ""};
    for (u32 i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        start(&node, &m, names[i]);
        t = add(&node, MOVIE_MATERIAL_OPACITY);
        ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.5f, true));
        movie_material_node_animate(&node, 0.0f);
        ASSERT_STR_EQ(m.log, logs[i]);
    }
    start(&node, &m, "Rock");
    m.no_resources = true;
    t = add(&node, MOVIE_MATERIAL_OPACITY);
    movie_material_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(m.log, "");
    /* a material name of 64 bytes or more before ".[" is refused (the
     * reference copies it into 64 bytes) */
    start(&node, &m, "Rock567890123456789012345678901234567890123456789012345678901234.[1]");
    t = add(&node, MOVIE_MATERIAL_OPACITY);
    movie_material_node_animate(&node, 0.0f);
    ASSERT_EQ(m.finds, 0u);
}

/* A sub-material number outside 1..INT32_MAX picks no sub-material: it
 * neither wraps onto a small index nor overflows when made 0-based. */
TEST(sub_material_numbers_out_of_range_set_nothing) {
    static MovieMaterialNode node;
    Materials m;
    MovieMaterialTrack *t;
    static const char *const names[] = {"Rock.[4294967298]", "Rock.[-2147483648]",
                                        "Rock.[99999999999999999999]"};
    for (u32 i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        start(&node, &m, names[i]);
        m.sub_count = 0x7fffffff;
        t = add(&node, MOVIE_MATERIAL_OPACITY);
        ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.5f, true));
        movie_material_node_animate(&node, 0.0f);
        ASSERT_EQ(m.finds, 0u);
    }
    start(&node, &m, "Rock.[2147483647]");
    m.sub_count = 0x7fffffff;
    t = add(&node, MOVIE_MATERIAL_OPACITY);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.5f, true));
    movie_material_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(m.log, "find Rock 2147483646;Rock/2147483646 p101[0]=0.5;");
}

/* Parameters the node does not support are refused, and so is a track
 * past the node's capacity; shader parameters go from 200 to 208. */
TEST(supported_parameters) {
    static MovieMaterialNode node;
    Materials m;
    start(&node, &m, "Rock");
    ASSERT_TRUE(movie_material_param_supported(MOVIE_MATERIAL_OPACITY));
    ASSERT_TRUE(movie_material_param_supported(MOVIE_MATERIAL_SHADER_PARAM_1 + 8));
    ASSERT_FALSE(movie_material_param_supported(MOVIE_MATERIAL_SHADER_PARAM_1 + 9));
    ASSERT_FALSE(movie_material_param_supported(107));
    ASSERT_FALSE(movie_material_param_supported(100));
    ASSERT_TRUE(movie_material_param_is_color(MOVIE_MATERIAL_AMBIENT));
    ASSERT_FALSE(movie_material_param_is_color(MOVIE_MATERIAL_SHININESS));
    ASSERT_TRUE(movie_material_node_add_track(&node, 107) == NULL);
    for (u32 i = 0u; i < MOVIE_MATERIAL_MAX_TRACKS; ++i) {
        ASSERT_NOT_NULL(movie_material_node_add_track(&node, MOVIE_MATERIAL_OPACITY));
    }
    ASSERT_TRUE(movie_material_node_add_track(&node, MOVIE_MATERIAL_OPACITY) == NULL);
    movie_material_node_animate(NULL, 0.0f);
}

/* Float material tracks are type 4 and colour compounds type 5; the mask
 * selects them independently. */
TEST(track_mask_separates_float_and_color_tracks) {
    static MovieMaterialNode node;
    Materials m;
    MovieMaterialTrack *t;
    start(&node, &m, "Rock");
    t = add(&node, MOVIE_MATERIAL_OPACITY);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.5f, false));
    t = add(&node, MOVIE_MATERIAL_DIFFUSE);
    ASSERT_TRUE(movie_float_track_set_value(&t->tracks[0], 0.0f, 0.25f, false));
    node.track_mask = 1u << 4;
    movie_material_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(m.log, "find Rock -1;Rock/-1 p101[0]=0.5;");
    node.track_mask = 1u << 5;
    movie_material_node_animate(&node, 0.0f);
    ASSERT_STR_EQ(m.log, "find Rock -1;Rock/-1 p101[0]=0.5;find Rock -1;Rock/-1 c103=0.25,0,0;");
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_tracks_write_the_material_parameters);
    RUN_TEST(sub_materials_and_lookups);
    RUN_TEST(sub_material_numbers_out_of_range_set_nothing);
    RUN_TEST(supported_parameters);
    RUN_TEST(track_mask_separates_float_and_color_tracks);
TEST_MAIN_END()
