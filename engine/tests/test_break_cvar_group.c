#include "test_framework.h"

#include <system/break_cvar.h>
#include <system/break_cvar_group.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char kPreset[] =
    "# view preset\n"
    "[default]\n"
    "= 1\n"
    "view.grid = true\n"
    "view.stats = true\n"
    "view.wireframe = false\n"
    "view.speed = 1.5\n"
    "view.mode = lit\n"
    "\n"
    "[0]\n"
    "view.grid = false\n"
    "view.stats = false\n"
    "view.mode = flat\n"
    "\n"
    "[1]\n"
    "\n"
    "[3]\n"
    "view.wireframe = true\n"
    "view.speed = 4\n";

static u32 g_changes;

static void count_change(const char *name, void *user) {
    (void)name;
    (void)user;
    g_changes++;
}

static BreakCVarRegistry *make_registry(void) {
    BreakCVarRegistry *r = break_cvar_create(32u);
    BreakCVarDesc d;
    if (r == NULL) return NULL;
    memset(&d, 0, sizeof(d));
    d.type = BREAK_CVAR_BOOL;
    d.changed = count_change;
    d.name = "view.grid";
    d.default_value.boolean = true;
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) abort();
    d.name = "view.stats";
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) abort();
    d.name = "view.wireframe";
    d.default_value.boolean = false;
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) abort();
    memset(&d, 0, sizeof(d));
    d.name = "view.speed";
    d.type = BREAK_CVAR_FLOAT;
    d.min_number = 0.0;
    d.max_number = 10.0;
    d.default_value.number = 1.5;
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) abort();
    memset(&d, 0, sizeof(d));
    d.name = "view.mode";
    d.type = BREAK_CVAR_STRING;
    d.default_value.string = "lit";
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) abort();
    memset(&d, 0, sizeof(d));
    d.name = "view.locked";
    d.type = BREAK_CVAR_INT;
    d.flags = BREAK_CVAR_READONLY;
    d.min_integer = 0;
    d.max_integer = 9;
    d.default_value.integer = 2;
    if (break_cvar_register(r, &d) != BREAK_CVAR_OK) abort();
    return r;
}

static bool get_bool(BreakCVarRegistry *r, const char *name) {
    BreakCVarValue v;
    if (break_cvar_get(r, name, BREAK_CVAR_BOOL, &v) != BREAK_CVAR_OK) abort();
    return v.boolean;
}

static f64 get_float(BreakCVarRegistry *r, const char *name) {
    BreakCVarValue v;
    if (break_cvar_get(r, name, BREAK_CVAR_FLOAT, &v) != BREAK_CVAR_OK) abort();
    return v.number;
}

static i64 get_int(BreakCVarRegistry *r, const char *name) {
    BreakCVarValue v;
    if (break_cvar_get(r, name, BREAK_CVAR_INT, &v) != BREAK_CVAR_OK) abort();
    return v.integer;
}

static const char *get_string(BreakCVarRegistry *r, const char *name) {
    BreakCVarValue v;
    if (break_cvar_get(r, name, BREAK_CVAR_STRING, &v) != BREAK_CVAR_OK) abort();
    return v.string;
}

static BreakCVarStatus load(BreakCVarGroupSet *g, const char *name, const char *text, u32 flags,
                            char *error, usize capacity) {
    return break_cvar_group_load_memory(g, name, text, strlen(text), flags, error, capacity);
}

static BreakCVarStatus set_int(BreakCVarRegistry *r, const char *name, i64 value) {
    BreakCVarValue v;
    v.integer = value;
    return break_cvar_set(r, name, v, false);
}

TEST(load_registers_the_group_and_applies_the_initial_level) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    BreakCVarInfo info;
    ASSERT_TRUE(g != NULL);
    ASSERT_TRUE(break_cvar_group_set_create(NULL) == NULL);
    ASSERT_TRUE(break_cvar_set(r, "view.grid", (BreakCVarValue){.boolean = false}, false) ==
                BREAK_CVAR_OK);
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_count(g), 1u);
    ASSERT_STR_EQ(break_cvar_group_name(g, 0u), "view.preset");
    ASSERT_TRUE(break_cvar_group_name(g, 1u) == NULL);
    ASSERT_EQ(get_int(r, "view.preset"), 1);
    ASSERT_EQ(break_cvar_describe(r, "view.preset", &info), BREAK_CVAR_OK);
    ASSERT_EQ(info.type, BREAK_CVAR_INT);
    ASSERT_EQ(info.min_integer, 0);
    ASSERT_EQ(info.max_integer, 3);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_TRUE(get_bool(r, "view.stats"));
    ASSERT_STR_EQ(get_string(r, "view.mode"), "lit");
    ASSERT_EQ(break_cvar_group_real_level(g, "view.preset"), 1);
    break_cvar_group_set_destroy(g);
    break_cvar_group_set_destroy(NULL);
    break_cvar_destroy(r);
}

TEST(setting_a_level_writes_its_members_then_the_defaults) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(set_int(r, "view.preset", 3), BREAK_CVAR_OK);
    /* the changed callback only marks the group; nothing is written yet */
    ASSERT_TRUE(!get_bool(r, "view.wireframe"));
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.wireframe"));
    ASSERT_TRUE(get_float(r, "view.speed") == 4.0);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_real_level(g, "view.preset"), 3);
    ASSERT_EQ(set_int(r, "view.preset", 0), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_TRUE(!get_bool(r, "view.stats"));
    ASSERT_TRUE(!get_bool(r, "view.wireframe"));
    ASSERT_TRUE(get_float(r, "view.speed") == 1.5);
    ASSERT_STR_EQ(get_string(r, "view.mode"), "flat");
    /* a gap level (2) writes [default] only */
    ASSERT_EQ(set_int(r, "view.preset", 2), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_STR_EQ(get_string(r, "view.mode"), "lit");
    ASSERT_EQ(break_cvar_group_real_level(g, "view.preset"), 2);
    /* out of range is the INT CVar's range check */
    ASSERT_EQ(set_int(r, "view.preset", 4), BREAK_CVAR_OVERLOAD);
    ASSERT_EQ(set_int(r, "view.preset", -1), BREAK_CVAR_OVERLOAD);
    /* nothing pending: no writes */
    g_changes = 0u;
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_EQ(g_changes, 0u);
    ASSERT_EQ(break_cvar_group_apply_pending(NULL), BREAK_CVAR_INVALID);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(parse_set_and_console_style_text_reach_the_group) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_parse_set(r, "view.preset", "0", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(real_level_follows_the_members) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "view.wireframe", (BreakCVarValue){.boolean = true}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "view.speed", (BreakCVarValue){.number = 4.0}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_real_level(g, "view.preset"), 3);
    ASSERT_EQ(get_int(r, "view.preset"), 1);
    ASSERT_EQ(break_cvar_set(r, "view.speed", (BreakCVarValue){.number = 5.0}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_real_level(g, "view.preset"), -1);
    ASSERT_EQ(break_cvar_group_real_level(g, "no.such"), -1);
    ASSERT_EQ(break_cvar_group_real_level(NULL, "view.preset"), -1);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(level_zero_and_one_share_members_so_the_current_value_wins) {
    /* [1] and [2] are identical: real_level prefers the group's own value. */
    static const char text[] =
        "[default]\n= 2\nview.grid = true\n[1]\n[2]\n";
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "g.same", text, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_real_level(g, "g.same"), 2);
    ASSERT_EQ(set_int(r, "g.same", 1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_real_level(g, "g.same"), 1);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(keep_members_adopts_the_matching_level) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(break_cvar_set(r, "view.grid", (BreakCVarValue){.boolean = false}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "view.stats", (BreakCVarValue){.boolean = false}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "view.mode", (BreakCVarValue){.string = "flat"}, false),
              BREAK_CVAR_OK);
    g_changes = 0u;
    ASSERT_EQ(load(g, "view.preset", kPreset, BREAK_CVAR_GROUP_KEEP_MEMBERS, error,
                   sizeof(error)),
              BREAK_CVAR_OK);
    ASSERT_EQ(g_changes, 0u);
    ASSERT_EQ(get_int(r, "view.preset"), 0);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(keep_members_without_a_match_uses_the_initial_level_and_writes_nothing) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(break_cvar_set(r, "view.speed", (BreakCVarValue){.number = 9.0}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(load(g, "view.preset", kPreset, BREAK_CVAR_GROUP_KEEP_MEMBERS, error,
                   sizeof(error)),
              BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "view.preset"), 1);
    ASSERT_TRUE(get_float(r, "view.speed") == 9.0);
    ASSERT_EQ(break_cvar_group_real_level(g, "view.preset"), -1);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(initial_level_defaults_to_the_lowest) {
    static const char text[] = "[default]\nview.grid = true\n[2]\nview.grid = false\n[5]\n";
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    BreakCVarInfo info;
    ASSERT_EQ(load(g, "g.low", text, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.low"), 2);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_describe(r, "g.low", &info), BREAK_CVAR_OK);
    ASSERT_EQ(info.min_integer, 2);
    ASSERT_EQ(info.max_integer, 5);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

typedef struct BadGroup {
    const char *name;
    const char *text;
    BreakCVarStatus status;
    const char *error;
} BadGroup;

TEST(malformed_groups_are_rejected_without_side_effects) {
    static const BadGroup cases[] = {
        {"empty", "", BREAK_CVAR_INVALID, "line 1: missing [default]"},
        {"no default", "[0]\nview.grid = true\n", BREAK_CVAR_INVALID, "line 1: missing [default]"},
        {"default later", "# c\n\n[0]\n[default]\n", BREAK_CVAR_INVALID, "line 3: missing [default]"},
        {"member before default", "view.grid = true\n[default]\n", BREAK_CVAR_INVALID,
         "line 1: missing [default]"},
        {"nul in comment", NULL, BREAK_CVAR_INVALID, "line 1: bad line"},
        {"no level", "[default]\nview.grid = false\n", BREAK_CVAR_INVALID, "line 1: no level"},
        {"bad section", "[default]\nview.grid = false\n[high]\n", BREAK_CVAR_INVALID,
         "line 3: bad section"},
        {"level too high", "[default]\nview.grid = false\n[16]\n", BREAK_CVAR_INVALID,
         "line 3: bad section"},
        {"negative level", "[default]\nview.grid = false\n[-1]\n", BREAK_CVAR_INVALID,
         "line 3: bad section"},
        {"duplicate level", "[default]\nview.grid = false\n[1]\n[1]\n", BREAK_CVAR_INVALID,
         "line 4: duplicate level 1"},
        {"duplicate default", "[default]\n[default]\n[1]\n", BREAK_CVAR_INVALID,
         "line 2: bad section"},
        {"unknown member", "[default]\nno.such = 1\n[1]\n", BREAK_CVAR_FAILED,
         "line 2: unknown cvar no.such"},
        {"member not in default", "[default]\nview.grid = true\n[1]\nview.stats = false\n",
         BREAK_CVAR_INVALID, "line 4: view.stats is not in [default]"},
        {"duplicate key", "[default]\nview.grid = true\nview.grid = false\n[1]\n",
         BREAK_CVAR_INVALID, "line 3: duplicate view.grid"},
        {"bad bool", "[default]\nview.grid = yes\n[1]\n", BREAK_CVAR_INVALID,
         "line 2: bad value for view.grid"},
        {"malformed member name", "[default]\nview grid = true\n[1]\n", BREAK_CVAR_INVALID,
         "line 2: bad cvar name view grid"},
        {"member name starting with a digit", "[default]\n9view = true\n[1]\n",
         BREAK_CVAR_INVALID, "line 2: bad cvar name 9view"},
        {"float range", "[default]\nview.speed = 11\n[1]\n", BREAK_CVAR_INVALID,
         "line 2: bad value for view.speed"},
        {"initial outside levels", "[default]\n= 7\nview.grid = true\n[1]\n",
         BREAK_CVAR_INVALID, "line 2: initial level 7 is not between 1 and 1"},
        {"initial in level", "[default]\nview.grid = true\n[1]\n= 1\n", BREAK_CVAR_INVALID,
         "line 4: = only in [default]"},
        {"initial twice", "[default]\n= 1\n= 1\n[1]\n", BREAK_CVAR_INVALID,
         "line 3: duplicate initial level"},
        {"initial not a number", "[default]\n= x\n[1]\n", BREAK_CVAR_INVALID,
         "line 2: bad initial level"},
        {"no equals", "[default]\nview.grid\n[1]\n", BREAK_CVAR_INVALID, "line 2: bad line"},
        {"group as member", "[default]\nview.preset = 1\n[1]\n", BREAK_CVAR_INVALID,
         "line 2: a group cannot contain itself"},
    };
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    for (usize i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        char error[96];
        BreakCVarStatus status;
        g_changes = 0u;
        memset(error, 'x', sizeof(error));
        if (cases[i].text != NULL) {
            status = load(g, "view.preset", cases[i].text, 0u, error, sizeof(error));
        } else {
            static const char with_nul[] = "# a\0b\n[default]\n[1]\n";
            status = break_cvar_group_load_memory(g, "view.preset", with_nul,
                                                  sizeof(with_nul) - 1u, 0u, error,
                                                  sizeof(error));
        }
        if (status != cases[i].status || strcmp(error, cases[i].error) != 0)
            printf("    case %s: status %d error '%s'\n", cases[i].name, (int)status, error);
        ASSERT_EQ(status, cases[i].status);
        ASSERT_STR_EQ(error, cases[i].error);
        ASSERT_TRUE(!break_cvar_exists(r, "view.preset"));
        ASSERT_EQ(g_changes, 0u);
    }
    ASSERT_EQ(break_cvar_group_count(g), 0u);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(names_flags_and_registry_conflicts_are_checked) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "view.grid", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_REJECTED);
    ASSERT_STR_EQ(error, "view.grid is already a cvar");
    ASSERT_EQ(load(g, "Bad Name", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_INVALID);
    ASSERT_EQ(load(g, "view.preset", kPreset, 1u << 7, error, sizeof(error)),
              BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_group_load_memory(NULL, "a.b", kPreset, sizeof(kPreset) - 1u, 0u,
                                           error, sizeof(error)),
              BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_group_load_memory(g, "a.b", NULL, 4u, 0u, NULL, 0u),
              BREAK_CVAR_INVALID);
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, NULL, 0u), BREAK_CVAR_OK);
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_REJECTED);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(limits_are_enforced) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    char *big = (char *)malloc(BREAK_CVAR_GROUP_MAX_FILE_BYTES + 2u);
    ASSERT_TRUE(big != NULL);
    memset(big, '#', BREAK_CVAR_GROUP_MAX_FILE_BYTES + 1u);
    big[BREAK_CVAR_GROUP_MAX_FILE_BYTES + 1u] = '\0';
    ASSERT_EQ(break_cvar_group_load_memory(g, "g.big", big, BREAK_CVAR_GROUP_MAX_FILE_BYTES + 1u,
                                           0u, error, sizeof(error)),
              BREAK_CVAR_OVERLOAD);
    ASSERT_STR_EQ(error, "file too large");
    free(big);
    for (u32 i = 0u; i < BREAK_CVAR_GROUP_MAX_GROUPS; ++i) {
        char name[32];
        (void)snprintf(name, sizeof(name), "g.n%u", i);
        ASSERT_EQ(load(g, name, "[default]\nview.grid = true\n[1]\n", 0u, error, sizeof(error)),
                  BREAK_CVAR_OK);
    }
    ASSERT_EQ(load(g, "g.extra", "[default]\nview.grid = true\n[1]\n", 0u, error, sizeof(error)),
              BREAK_CVAR_OVERLOAD);
    ASSERT_STR_EQ(error, "too many groups");
    ASSERT_TRUE(!break_cvar_exists(r, "g.extra"));
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(too_many_members_is_rejected) {
    BreakCVarRegistry *r = break_cvar_create(64u);
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    char text[4096];
    usize used = (usize)snprintf(text, sizeof(text), "[default]\n");
    for (u32 i = 0u; i <= BREAK_CVAR_GROUP_MAX_MEMBERS; ++i) {
        BreakCVarDesc d;
        char name[32];
        memset(&d, 0, sizeof(d));
        (void)snprintf(name, sizeof(name), "m.v%u", i);
        d.name = name;
        d.type = BREAK_CVAR_BOOL;
        ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
        used += (usize)snprintf(text + used, sizeof(text) - used, "m.v%u = true\n", i);
    }
    (void)snprintf(text + used, sizeof(text) - used, "[1]\n");
    ASSERT_EQ(load(g, "g.wide", text, 0u, error, sizeof(error)), BREAK_CVAR_OVERLOAD);
    ASSERT_STR_EQ(error, "line 34: too many members");
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(a_member_that_refuses_its_value_does_not_stop_the_rest) {
    static const char text[] =
        "[default]\nview.locked = 2\nview.grid = true\n[0]\nview.locked = 5\nview.grid = false\n"
        "[1]\n";
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "g.locked", text, 0u, error, sizeof(error)), BREAK_CVAR_REJECTED);
    ASSERT_TRUE(break_cvar_exists(r, "g.locked"));
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(get_int(r, "view.locked"), 2);
    ASSERT_EQ(set_int(r, "g.locked", 1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_EQ(set_int(r, "g.locked", 0), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_REJECTED);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(load_reads_a_file) {
    char path[128];
    char error[96];
    FILE *file;
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    test_tmp(path, sizeof(path), "cvar_group.cfg");
    file = fopen(path, "wb");
    ASSERT_TRUE(file != NULL);
    ASSERT_EQ(fwrite(kPreset, 1u, sizeof(kPreset) - 1u, file), sizeof(kPreset) - 1u);
    ASSERT_EQ(fclose(file), 0);
    {
        BreakCVarStatus status = break_cvar_group_load(g, "view.preset", path, 0u, error,
                                                       sizeof(error));
        ASSERT_EQ(remove(path), 0);
        ASSERT_EQ(status, BREAK_CVAR_OK);
    }
    ASSERT_EQ(break_cvar_group_load(g, "g.gone", path, 0u, error, sizeof(error)),
              BREAK_CVAR_FAILED);
    ASSERT_TRUE(strncmp(error, "cannot read ", 12u) == 0);
    ASSERT_EQ(break_cvar_group_load(g, "g.gone", NULL, 0u, error, sizeof(error)),
              BREAK_CVAR_INVALID);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

static char g_order[256];

static void record_order(const char *name, void *user) {
    (void)user;
    usize used = strlen(g_order);
    (void)snprintf(g_order + used, sizeof(g_order) - used, "%s,", name);
}

/* Level members are written before the remaining [default] members, even
 * when [default] lists a default-only member first. */
TEST(level_members_are_written_before_the_remaining_defaults) {
    static const char text[] = "[default]\no.b = false\no.a = false\n[0]\n[1]\no.a = true\n"
                               "[2]\no.a = true\no.b = true\n";
    BreakCVarRegistry *r = break_cvar_create(8u);
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    BreakCVarDesc d;
    memset(&d, 0, sizeof(d));
    d.type = BREAK_CVAR_BOOL;
    d.changed = record_order;
    d.name = "o.a";
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    d.name = "o.b";
    d.default_value.boolean = true;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    ASSERT_EQ(load(g, "o.group", text, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    /* level 0 is empty: both members now hold their [default] false */
    ASSERT_EQ(break_cvar_set(r, "o.b", (BreakCVarValue){.boolean = true}, false), BREAK_CVAR_OK);
    g_order[0] = '\0';
    ASSERT_EQ(set_int(r, "o.group", 1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    /* o.a is level 1's member, o.b falls back to [default] afterwards */
    ASSERT_STR_EQ(g_order, "o.a,o.b,");
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

/* A group may list an earlier group as a member: one apply_pending call
 * settles both. */
TEST(nested_groups_settle_in_one_call) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "g.inner",
                   "[default]\n= 1\nview.grid = true\n[0]\nview.grid = false\n[1]\n", 0u,
                   error, sizeof(error)),
              BREAK_CVAR_OK);
    /* the outer group's initial level moves the inner group: load settles it */
    ASSERT_EQ(load(g, "g.outer", "[default]\n= 0\ng.inner = 1\n[0]\ng.inner = 0\n[1]\n", 0u,
                   error, sizeof(error)),
              BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.inner"), 0);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(set_int(r, "g.outer", 1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    /* group_apply settles the inner group too */
    ASSERT_EQ(set_int(r, "g.inner", 0), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_apply(g, "g.outer"), BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.inner"), 1);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_EQ(set_int(r, "g.outer", 0), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.inner"), 0);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_real_level(g, "g.outer"), 0);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

/* Only levels with a section are candidates for real_level and
 * KEEP_MEMBERS; a gap level still applies [default] when set. */
TEST(gap_levels_are_not_matched) {
    static const char text[] = "[default]\n= 3\nview.grid = true\n[0]\nview.grid = false\n[3]\n";
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "g.gap", text, BREAK_CVAR_GROUP_KEEP_MEMBERS, error, sizeof(error)),
              BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.gap"), 3);
    ASSERT_EQ(break_cvar_group_real_level(g, "g.gap"), 3);
    ASSERT_EQ(set_int(r, "g.gap", 1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    /* the group's own (gap) value still counts when the members match */
    ASSERT_EQ(break_cvar_group_real_level(g, "g.gap"), 1);
    ASSERT_EQ(set_int(r, "g.gap", 0), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_EQ(set_int(r, "g.gap", 2), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_real_level(g, "g.gap"), 2);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

/* [0] and [3] both turn the grid off; levels 1 and 2 are gaps that would
 * match [default] (grid on). Gaps must not be picked by the KEEP scan or by
 * real_level when the group's own value is a defined level. */
TEST(gap_levels_are_never_picked_by_a_scan) {
    static const char text[] =
        "[default]\n= 3\nview.grid = true\n[0]\nview.grid = false\n[3]\nview.grid = false\n";
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    /* members hold [default]: no defined level matches, keep the initial 3 */
    ASSERT_EQ(load(g, "g.scan", text, BREAK_CVAR_GROUP_KEEP_MEMBERS, error, sizeof(error)),
              BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.scan"), 3);
    ASSERT_EQ(break_cvar_group_real_level(g, "g.scan"), -1);
    ASSERT_EQ(set_int(r, "g.scan", 0), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "view.grid", (BreakCVarValue){.boolean = true}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_real_level(g, "g.scan"), -1);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

/* Setting the same value fires no changed callback, so nothing is pending;
 * break_cvar_group_apply rewrites the members anyway. */
TEST(apply_rewrites_the_current_level) {
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "view.preset", kPreset, 0u, error, sizeof(error)), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "view.grid", (BreakCVarValue){.boolean = false}, false),
              BREAK_CVAR_OK);
    ASSERT_EQ(set_int(r, "view.preset", 1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_group_apply_pending(g), BREAK_CVAR_OK);
    ASSERT_TRUE(!get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_apply(g, "view.preset"), BREAK_CVAR_OK);
    ASSERT_TRUE(get_bool(r, "view.grid"));
    ASSERT_EQ(break_cvar_group_apply(g, "no.such"), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_group_apply(NULL, "view.preset"), BREAK_CVAR_INVALID);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST(section_names_ignore_case_and_inner_spaces) {
    static const char text[] = "[DEFAULT]\nview.grid = true\n[ 1 ]\n[Default2]\n";
    BreakCVarRegistry *r = make_registry();
    BreakCVarGroupSet *g = break_cvar_group_set_create(r);
    char error[96];
    ASSERT_EQ(load(g, "g.case", text, 0u, error, sizeof(error)), BREAK_CVAR_INVALID);
    ASSERT_STR_EQ(error, "line 4: bad section");
    ASSERT_EQ(load(g, "g.case", "[DEFAULT]\nview.grid = true\n[ 1 ]\n", 0u, error,
                   sizeof(error)),
              BREAK_CVAR_OK);
    ASSERT_EQ(get_int(r, "g.case"), 1);
    break_cvar_group_set_destroy(g);
    break_cvar_destroy(r);
}

TEST_MAIN_BEGIN()
    RUN_TEST(load_registers_the_group_and_applies_the_initial_level);
    RUN_TEST(setting_a_level_writes_its_members_then_the_defaults);
    RUN_TEST(parse_set_and_console_style_text_reach_the_group);
    RUN_TEST(real_level_follows_the_members);
    RUN_TEST(level_zero_and_one_share_members_so_the_current_value_wins);
    RUN_TEST(keep_members_adopts_the_matching_level);
    RUN_TEST(keep_members_without_a_match_uses_the_initial_level_and_writes_nothing);
    RUN_TEST(initial_level_defaults_to_the_lowest);
    RUN_TEST(malformed_groups_are_rejected_without_side_effects);
    RUN_TEST(names_flags_and_registry_conflicts_are_checked);
    RUN_TEST(limits_are_enforced);
    RUN_TEST(too_many_members_is_rejected);
    RUN_TEST(a_member_that_refuses_its_value_does_not_stop_the_rest);
    RUN_TEST(load_reads_a_file);
    RUN_TEST(level_members_are_written_before_the_remaining_defaults);
    RUN_TEST(nested_groups_settle_in_one_call);
    RUN_TEST(gap_levels_are_not_matched);
    RUN_TEST(gap_levels_are_never_picked_by_a_scan);
    RUN_TEST(apply_rewrites_the_current_level);
    RUN_TEST(section_names_ignore_case_and_inner_spaces);
TEST_MAIN_END()
