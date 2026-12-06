#include "test_framework.h"

#include <system/break_cvar.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static u32 callback_count;
static char callback_last[BREAK_CVAR_NAME_CAPACITY];
static BreakCVarRegistry *callback_registry;

static void changed(const char *name, void *user) {
    u32 *counter = (u32 *)user;
    (*counter)++;
    callback_count++;
    snprintf(callback_last, sizeof(callback_last), "%s", name);
    if (callback_registry) {
        BreakCVarValue value = { .integer = 1 };
        ASSERT_EQ(break_cvar_set(callback_registry, name, value, true),
                  BREAK_CVAR_REJECTED);
    }
}

static BreakCVarDesc desc(const char *name, BreakCVarType type) {
    BreakCVarDesc d;
    memset(&d, 0, sizeof(d));
    d.name = name;
    d.type = type;
    d.min_number = -1000.0;
    d.max_number = 1000.0;
    d.min_integer = -1000;
    d.max_integer = 1000;
    return d;
}

static BreakCVarStatus add_int(BreakCVarRegistry *r, const char *name,
                               i64 initial, i64 min, i64 max, u32 flags,
                               u32 *counter) {
    BreakCVarDesc d = desc(name, BREAK_CVAR_INT);
    d.default_value.integer = initial;
    d.min_integer = min;
    d.max_integer = max;
    d.flags = flags;
    if (counter) {
        d.changed = changed;
        d.changed_user = counter;
    }
    return break_cvar_register(r, &d);
}

static BreakCVarStatus add_float(BreakCVarRegistry *r, const char *name,
                                 f64 initial) {
    BreakCVarDesc d = desc(name, BREAK_CVAR_FLOAT);
    d.default_value.number = initial;
    d.min_number = -2.0;
    d.max_number = 2.0;
    return break_cvar_register(r, &d);
}

static BreakCVarStatus add_bool(BreakCVarRegistry *r, const char *name,
                                bool initial) {
    BreakCVarDesc d = desc(name, BREAK_CVAR_BOOL);
    d.default_value.boolean = initial;
    return break_cvar_register(r, &d);
}

static BreakCVarStatus add_string(BreakCVarRegistry *r, const char *name,
                                  const char *initial, u32 flags) {
    BreakCVarDesc d = desc(name, BREAK_CVAR_STRING);
    d.default_value.string = initial;
    d.flags = flags;
    return break_cvar_register(r, &d);
}

static bool write_bytes(const char *path, const void *data, usize size) {
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL && (size == 0u || fwrite(data, 1u, size, file) == size);
    if (file && fclose(file) != 0) ok = false;
    return ok;
}

TEST(register_and_read_all_types) {
    BreakCVarRegistry *r = break_cvar_create(8u);
    BreakCVarValue value;
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "actor.speed", 10, 0, 20, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_float(r, "audio.volume", 0.5), BREAK_CVAR_OK);
    ASSERT_EQ(add_bool(r, "debug.draw", true), BREAK_CVAR_OK);
    ASSERT_EQ(add_string(r, "player.name", "Ada", 0u), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "actor.speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 10);
    ASSERT_EQ(break_cvar_get(r, "audio.volume", BREAK_CVAR_FLOAT, &value), BREAK_CVAR_OK);
    ASSERT_FLOAT_EQ(value.number, 0.5, 0.0);
    ASSERT_EQ(break_cvar_get(r, "debug.draw", BREAK_CVAR_BOOL, &value), BREAK_CVAR_OK);
    ASSERT_TRUE(value.boolean);
    ASSERT_EQ(break_cvar_get(r, "player.name", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "Ada");
    break_cvar_destroy(r);
}

TEST(registration_is_validated_and_capacity_is_fixed) {
    BreakCVarRegistry *r = break_cvar_create(2u);
    BreakCVarDesc d;
    char long_name[BREAK_CVAR_NAME_CAPACITY + 1u];
    char long_string[BREAK_CVAR_STRING_CAPACITY + 1u];
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "one", 1, 0, 2, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "one", 1, 0, 2, 0u, NULL), BREAK_CVAR_REJECTED);
    ASSERT_EQ(add_int(r, "bad name", 1, 0, 2, 0u, NULL), BREAK_CVAR_INVALID);
    ASSERT_EQ(add_int(r, "", 1, 0, 2, 0u, NULL), BREAK_CVAR_INVALID);
    memset(long_name, 'a', sizeof(long_name) - 1u);
    long_name[sizeof(long_name) - 1u] = '\0';
    ASSERT_EQ(add_int(r, long_name, 1, 0, 2, 0u, NULL), BREAK_CVAR_INVALID);
    ASSERT_EQ(add_int(r, "range", 3, 0, 2, 0u, NULL), BREAK_CVAR_INVALID);
    ASSERT_EQ(add_int(r, "inverted", 1, 2, 0, 0u, NULL), BREAK_CVAR_INVALID);
    memset(long_string, 's', sizeof(long_string) - 1u);
    long_string[sizeof(long_string) - 1u] = '\0';
    ASSERT_EQ(add_string(r, "long", long_string, 0u), BREAK_CVAR_INVALID);
    ASSERT_EQ(add_string(r, "utf8", "\xC0\x80", 0u), BREAK_CVAR_INVALID);
    d = desc("nan", BREAK_CVAR_FLOAT);
    d.default_value.number = NAN;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_INVALID);
    d = desc("flags", BREAK_CVAR_BOOL);
    d.default_value.boolean = false;
    d.flags = 4u;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_INVALID);
    ASSERT_EQ(add_int(r, "two", 2, 0, 2, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "three", 2, 0, 2, 0u, NULL), BREAK_CVAR_OVERLOAD);
    break_cvar_destroy(r);
    ASSERT_TRUE(break_cvar_create(0u) == NULL);
    ASSERT_TRUE(break_cvar_create(BREAK_CVAR_HARD_MAX + 1u) == NULL);
}

TEST(set_enforces_type_range_permissions_and_callback) {
    BreakCVarRegistry *r = break_cvar_create(5u);
    BreakCVarValue value;
    u32 speed_changes = 0u;
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "speed", 10, 0, 20, 0u, &speed_changes), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "locked", 4, 0, 20, BREAK_CVAR_READONLY, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "god", 0, 0, 1, BREAK_CVAR_CHEAT, NULL), BREAK_CVAR_OK);
    value.integer = 11;
    ASSERT_EQ(break_cvar_set(r, "speed", value, false), BREAK_CVAR_OK);
    ASSERT_EQ(speed_changes, 1u);
    ASSERT_EQ(callback_count, 1u);
    ASSERT_STR_EQ(callback_last, "speed");
    ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 11);
    value.integer = 21;
    ASSERT_EQ(break_cvar_set(r, "speed", value, false), BREAK_CVAR_OVERLOAD);
    ASSERT_EQ(speed_changes, 1u);
    ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 11);
    ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_FLOAT, &value), BREAK_CVAR_INVALID);
    value.integer = 2;
    ASSERT_EQ(break_cvar_set(r, "locked", value, true), BREAK_CVAR_REJECTED);
    value.integer = 1;
    ASSERT_EQ(break_cvar_set(r, "god", value, false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_set(r, "god", value, true), BREAK_CVAR_OK);
    value.integer = 99;
    ASSERT_EQ(break_cvar_set(r, "missing", value, true), BREAK_CVAR_FAILED);
    break_cvar_destroy(r);
}

TEST(callbacks_cannot_reenter_mutation) {
    BreakCVarRegistry *r = break_cvar_create(1u);
    BreakCVarValue value = { .integer = 1 };
    u32 count = 0u;
    ASSERT_NOT_NULL(r);
    callback_registry = r;
    ASSERT_EQ(add_int(r, "reentrant", 0, 0, 2, 0u, &count), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "reentrant", value, false), BREAK_CVAR_OK);
    ASSERT_EQ(count, 1u);
    callback_registry = NULL;
    break_cvar_destroy(r);
}

TEST(config_roundtrip_preserves_types_and_notifies_changes_once) {
    char path[256];
    char loaded_path[256];
    BreakCVarRegistry *source = break_cvar_create(8u);
    BreakCVarRegistry *loaded = break_cvar_create(8u);
    BreakCVarValue value;
    u32 speed_changes = 0u;
    test_tmp(path, sizeof(path), "cvar_roundtrip.cfg");
    test_tmp(loaded_path, sizeof(loaded_path), "cvar_roundtrip_saved.cfg");
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(add_int(source, "speed", 10, 0, 20, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_float(source, "volume", 0.5), BREAK_CVAR_OK);
    ASSERT_EQ(add_bool(source, "draw", false), BREAK_CVAR_OK);
    ASSERT_EQ(add_string(source, "name", "Ada", 0u), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(source, "god", 0, 0, 1, BREAK_CVAR_CHEAT, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(source, "fixed", 7, 0, 7, BREAK_CVAR_READONLY, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(loaded, "speed", 0, 0, 20, 0u, &speed_changes), BREAK_CVAR_OK);
    ASSERT_EQ(add_float(loaded, "volume", 0.0), BREAK_CVAR_OK);
    ASSERT_EQ(add_bool(loaded, "draw", false), BREAK_CVAR_OK);
    ASSERT_EQ(add_string(loaded, "name", "", 0u), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(loaded, "god", 0, 0, 1, BREAK_CVAR_CHEAT, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(loaded, "fixed", 7, 0, 7, BREAK_CVAR_READONLY, NULL), BREAK_CVAR_OK);
    {
        const char *config = "speed=11\nvolume=1.25\ndraw=true\nname=Grace Hopper\ngod=1\nfixed=7\n";
        ASSERT_TRUE(write_bytes(path, config, strlen(config)));
    }
    ASSERT_EQ(break_cvar_load(loaded, path, false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_load(loaded, path, true), BREAK_CVAR_OK);
    ASSERT_EQ(speed_changes, 1u);
    ASSERT_EQ(break_cvar_get(loaded, "speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 11);
    ASSERT_EQ(break_cvar_get(loaded, "volume", BREAK_CVAR_FLOAT, &value), BREAK_CVAR_OK);
    ASSERT_FLOAT_EQ(value.number, 1.25, 0.0);
    ASSERT_EQ(break_cvar_get(loaded, "draw", BREAK_CVAR_BOOL, &value), BREAK_CVAR_OK);
    ASSERT_TRUE(value.boolean);
    ASSERT_EQ(break_cvar_get(loaded, "name", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "Grace Hopper");
    ASSERT_EQ(break_cvar_save(loaded, loaded_path), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_load(source, loaded_path, true), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(source, "speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 11);
    ASSERT_EQ(break_cvar_get(source, "name", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "Grace Hopper");
    break_cvar_destroy(source);
    break_cvar_destroy(loaded);
    remove(path);
    remove(loaded_path);
}

TEST(failed_config_load_is_atomic) {
    char path[256];
    BreakCVarRegistry *r = break_cvar_create(4u);
    BreakCVarValue value;
    u32 speed_changes = 0u;
    const char *bad_documents[] = {
        "speed=20\nvolume=not-a-number\n",
        "speed=20\nspeed=12\n",
        "speed=20\nunknown=1\n",
        "speed=20\nlocked=8\n",
        "speed 20\n",
        "speed=21\n"
    };
    const BreakCVarStatus expected[] = {
        BREAK_CVAR_INVALID, BREAK_CVAR_INVALID, BREAK_CVAR_FAILED,
        BREAK_CVAR_REJECTED, BREAK_CVAR_INVALID, BREAK_CVAR_OVERLOAD
    };
    test_tmp(path, sizeof(path), "cvar_atomic.cfg");
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "speed", 10, 0, 20, 0u, &speed_changes), BREAK_CVAR_OK);
    ASSERT_EQ(add_float(r, "volume", 0.5), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "locked", 7, 0, 7, BREAK_CVAR_READONLY, NULL), BREAK_CVAR_OK);
    value.integer = 11;
    ASSERT_EQ(break_cvar_set(r, "speed", value, false), BREAK_CVAR_OK);
    ASSERT_EQ(speed_changes, 1u);
    for (u32 i = 0u; i < sizeof(bad_documents) / sizeof(bad_documents[0]); i++) {
        ASSERT_TRUE(write_bytes(path, bad_documents[i], strlen(bad_documents[i])));
        ASSERT_EQ(break_cvar_load(r, path, false), expected[i]);
        ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
        ASSERT_EQ(value.integer, 11);
        ASSERT_EQ(speed_changes, 1u);
    }
    break_cvar_destroy(r);
    remove(path);
}

TEST(config_rejects_nul_and_excessive_size) {
    char path[256];
    BreakCVarRegistry *r = break_cvar_create(1u);
    const char nul_document[] = { 's', 'p', 'e', 'e', 'd', '=', '1', '\0', '\n' };
    char *large;
    test_tmp(path, sizeof(path), "cvar_bounded.cfg");
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "speed", 1, 0, 20, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_TRUE(write_bytes(path, nul_document, sizeof(nul_document)));
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_INVALID);
    large = (char *)malloc(BREAK_CVAR_CONFIG_MAX_BYTES + 1u);
    ASSERT_NOT_NULL(large);
    memset(large, '#', BREAK_CVAR_CONFIG_MAX_BYTES + 1u);
    ASSERT_TRUE(write_bytes(path, large, BREAK_CVAR_CONFIG_MAX_BYTES + 1u));
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_OVERLOAD);
    free(large);
    break_cvar_destroy(r);
    remove(path);
}

TEST(config_io_failures_do_not_replace_values) {
    char path[256];
    BreakCVarRegistry *r = break_cvar_create(1u);
    test_tmp(path, sizeof(path), "cvar_missing.cfg");
    remove(path);
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "speed", 1, 0, 20, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_save(r, "/definitely/not/a/real/directory/config.cfg"),
              BREAK_CVAR_FAILED);
    break_cvar_destroy(r);
}

TEST(string_roundtrip_preserves_empty_and_internal_spaces) {
    char path[256];
    BreakCVarRegistry *source = break_cvar_create(3u);
    BreakCVarRegistry *loaded = break_cvar_create(3u);
    BreakCVarValue value;
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(loaded);
    ASSERT_EQ(add_string(source, "leading", " leading", 0u), BREAK_CVAR_INVALID);
    ASSERT_EQ(add_string(source, "empty", "", 0u), BREAK_CVAR_OK);
    ASSERT_EQ(add_string(source, "spaced", "two words", 0u), BREAK_CVAR_OK);
    value.string = "trailing ";
    ASSERT_EQ(break_cvar_set(source, "spaced", value, false), BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_get(source, "spaced", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "two words");
    ASSERT_EQ(add_string(loaded, "empty", "not empty", 0u), BREAK_CVAR_OK);
    ASSERT_EQ(add_string(loaded, "spaced", "different", 0u), BREAK_CVAR_OK);
    test_tmp(path, sizeof(path), "cvar_string_roundtrip.cfg");
    ASSERT_EQ(break_cvar_save(source, path), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_load(loaded, path, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(loaded, "empty", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "");
    ASSERT_EQ(break_cvar_get(loaded, "spaced", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "two words");
    break_cvar_destroy(source);
    break_cvar_destroy(loaded);
    remove(path);
}

TEST(string_set_accepts_pointer_into_current_value) {
    BreakCVarRegistry *r = break_cvar_create(1u);
    BreakCVarValue value;
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_string(r, "name", "abcdef", 0u), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "name", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    value.string += 2;
    ASSERT_EQ(break_cvar_set(r, "name", value, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "name", BREAK_CVAR_STRING, &value), BREAK_CVAR_OK);
    ASSERT_STR_EQ(value.string, "cdef");
    break_cvar_destroy(r);
}

static void destroy_changed(const char *name, void *user) {
    (void)name;
    break_cvar_destroy((BreakCVarRegistry *)user);
}

TEST(set_callback_can_defer_destroy_until_notification_ends) {
    BreakCVarRegistry *r = break_cvar_create(1u);
    BreakCVarDesc d = desc("speed", BREAK_CVAR_INT);
    BreakCVarValue value = { .integer = 1 };
    ASSERT_NOT_NULL(r);
    d.default_value.integer = 0;
    d.min_integer = 0;
    d.max_integer = 2;
    d.changed = destroy_changed;
    d.changed_user = r;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "speed", value, false), BREAK_CVAR_OK);
}

TEST(load_callback_destroy_still_finishes_outer_notification) {
    char path[256];
    BreakCVarRegistry *r = break_cvar_create(2u);
    BreakCVarDesc first = desc("first", BREAK_CVAR_INT);
    BreakCVarDesc second = desc("second", BREAK_CVAR_INT);
    u32 second_calls = 0u;
    const char *config = "first=1\nsecond=2\n";
    ASSERT_NOT_NULL(r);
    first.default_value.integer = 0;
    first.min_integer = 0;
    first.max_integer = 2;
    first.changed = destroy_changed;
    first.changed_user = r;
    second.default_value.integer = 0;
    second.min_integer = 0;
    second.max_integer = 2;
    second.changed = changed;
    second.changed_user = &second_calls;
    ASSERT_EQ(break_cvar_register(r, &first), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_register(r, &second), BREAK_CVAR_OK);
    test_tmp(path, sizeof(path), "cvar_callback_destroy.cfg");
    ASSERT_TRUE(write_bytes(path, config, strlen(config)));
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_OK);
    ASSERT_EQ(second_calls, 1u);
    remove(path);
}

TEST(archive_flag_limits_save_archived) {
    char path[512];
    BreakCVarRegistry *r = break_cvar_create(4u);
    BreakCVarDesc d = desc("keep", BREAK_CVAR_INT);
    ASSERT_NOT_NULL(r);
    d.flags = BREAK_CVAR_ARCHIVE;
    d.default_value.integer = 7;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "skip", 3, 0, 10, 0u, NULL), BREAK_CVAR_OK);
    test_tmp(path, sizeof(path), "cvar_archive.cfg");
    ASSERT_EQ(break_cvar_save_archived(r, path), BREAK_CVAR_OK);
    {
        FILE *f = fopen(path, "rb");
        char text[128] = {0};
        ASSERT_NOT_NULL(f);
        (void)fread(text, 1u, sizeof(text) - 1u, f);
        fclose(f);
        ASSERT_STR_EQ(text, "keep=7\n");
    }
    remove(path);
    break_cvar_destroy(r);
}

TEST(require_restart_rejected_after_lock_and_load_stays_atomic) {
    char path[512];
    BreakCVarValue v = { .integer = 5 };
    BreakCVarValue out;
    BreakCVarRegistry *r = break_cvar_create(4u);
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "restart", 1, 0, 10, BREAK_CVAR_REQUIRE_RESTART, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "live", 1, 0, 10, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_set(r, "restart", v, false), BREAK_CVAR_OK);
    ASSERT_FALSE(break_cvar_startup_locked(r));
    break_cvar_lock_startup(r);
    ASSERT_TRUE(break_cvar_startup_locked(r));
    v.integer = 6;
    ASSERT_EQ(break_cvar_set(r, "restart", v, false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_reset(r, "restart", false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_parse_set(r, "restart", "6", false), BREAK_CVAR_REJECTED);
    test_tmp(path, sizeof(path), "cvar_restart.cfg");
    {
        FILE *f = fopen(path, "wb");
        ASSERT_NOT_NULL(f);
        fputs("live=9\nrestart=8\n", f);
        fclose(f);
    }
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_REJECTED);
    ASSERT_EQ(break_cvar_get(r, "live", BREAK_CVAR_INT, &out), BREAK_CVAR_OK);
    ASSERT_EQ(out.integer, 1);
    ASSERT_EQ(break_cvar_get(r, "restart", BREAK_CVAR_INT, &out), BREAK_CVAR_OK);
    ASSERT_EQ(out.integer, 5);
    remove(path);
    break_cvar_destroy(r);
}

TEST(help_describe_reset_and_exists) {
    BreakCVarInfo info;
    BreakCVarValue v = { .integer = 9 };
    BreakCVarValue out;
    char long_help[200];
    BreakCVarRegistry *r = break_cvar_create(4u);
    BreakCVarDesc d = desc("speed", BREAK_CVAR_INT);
    ASSERT_NOT_NULL(r);
    d.default_value.integer = 2;
    d.min_integer = 0;
    d.max_integer = 10;
    d.help = "movement speed";
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_OK);
    ASSERT_TRUE(break_cvar_exists(r, "speed"));
    ASSERT_FALSE(break_cvar_exists(r, "nope"));
    ASSERT_EQ(break_cvar_describe(r, "speed", &info), BREAK_CVAR_OK);
    ASSERT_STR_EQ(info.name, "speed");
    ASSERT_STR_EQ(info.help, "movement speed");
    ASSERT_EQ(info.type, BREAK_CVAR_INT);
    ASSERT_EQ(info.max_integer, 10);
    ASSERT_EQ(break_cvar_describe(r, "nope", &info), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_set(r, "speed", v, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_reset(r, "speed", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_INT, &out), BREAK_CVAR_OK);
    ASSERT_EQ(out.integer, 2);
    memset(long_help, 'h', sizeof(long_help) - 1u);
    long_help[sizeof(long_help) - 1u] = '\0';
    d = desc("other", BREAK_CVAR_INT);
    d.help = long_help;
    ASSERT_EQ(break_cvar_register(r, &d), BREAK_CVAR_INVALID);
    break_cvar_destroy(r);
}

TEST(format_and_parse_set_roundtrip_every_type) {
    char text[BREAK_CVAR_FORMAT_CAPACITY];
    char tiny[3];
    BreakCVarValue out;
    BreakCVarRegistry *r = break_cvar_create(8u);
    BreakCVarDesc b = desc("flag", BREAK_CVAR_BOOL);
    BreakCVarDesc s = desc("label", BREAK_CVAR_STRING);
    ASSERT_NOT_NULL(r);
    s.default_value.string = "two words";
    ASSERT_EQ(break_cvar_register(r, &b), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_register(r, &s), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "count", 3, -5, 500, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_float(r, "ratio", 0.1), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_format(r, "flag", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "false");
    ASSERT_EQ(break_cvar_parse_set(r, "flag", "1", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_format(r, "flag", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "true");
    ASSERT_EQ(break_cvar_parse_set(r, "count", "-4", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_format(r, "count", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "-4");
    ASSERT_EQ(break_cvar_format(r, "ratio", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "0.1");
    ASSERT_EQ(break_cvar_parse_set(r, "ratio", text, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "ratio", BREAK_CVAR_FLOAT, &out), BREAK_CVAR_OK);
    ASSERT_TRUE(out.number == 0.1);
    ASSERT_EQ(break_cvar_format(r, "label", text, sizeof(text)), BREAK_CVAR_OK);
    ASSERT_STR_EQ(text, "two words");
    ASSERT_EQ(break_cvar_format(r, "label", tiny, sizeof(tiny)), BREAK_CVAR_OVERLOAD);
    ASSERT_EQ(break_cvar_format(r, "missing", text, sizeof(text)), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_parse_set(r, "count", "4x", false), BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_parse_set(r, "count", "501", false), BREAK_CVAR_OVERLOAD);
    ASSERT_EQ(break_cvar_parse_set(r, "flag", "yes", false), BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_parse_set(r, "missing", "1", false), BREAK_CVAR_FAILED);
    break_cvar_destroy(r);
}

TEST(config_bools_accept_only_true_and_false) {
    char path[256];
    BreakCVarRegistry *r = break_cvar_create(4u);
    BreakCVarValue value;
    u32 speed_changes = 0u;
    const char *bad_documents[] = { "speed=12\nflag=1\n", "speed=12\nflag=0\n" };
    test_tmp(path, sizeof(path), "cvar_bool_digits.cfg");
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_bool(r, "flag", true), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "speed", 10, 0, 20, 0u, &speed_changes), BREAK_CVAR_OK);
    for (u32 i = 0u; i < 2u; i++) {
        ASSERT_TRUE(write_bytes(path, bad_documents[i], strlen(bad_documents[i])));
        ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_INVALID);
        ASSERT_EQ(break_cvar_get(r, "speed", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
        ASSERT_EQ(value.integer, 10);
        ASSERT_EQ(speed_changes, 0u);
    }
    ASSERT_TRUE(write_bytes(path, "flag=false\n", 11u));
    ASSERT_EQ(break_cvar_load(r, path, false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "flag", BREAK_CVAR_BOOL, &value), BREAK_CVAR_OK);
    ASSERT_FALSE(value.boolean);
    ASSERT_EQ(break_cvar_parse_set(r, "flag", "1", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "flag", BREAK_CVAR_BOOL, &value), BREAK_CVAR_OK);
    ASSERT_TRUE(value.boolean);
    ASSERT_EQ(break_cvar_parse_set(r, "flag", "0", false), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_get(r, "flag", BREAK_CVAR_BOOL, &value), BREAK_CVAR_OK);
    ASSERT_FALSE(value.boolean);
    break_cvar_destroy(r);
    remove(path);
}

typedef struct VisitLog { char names[8][BREAK_CVAR_NAME_CAPACITY]; u32 count; u32 stop_after; } VisitLog;
static bool visit_record(const char *name, void *user) {
    VisitLog *log = (VisitLog *)user;
    if (log->count < 8u) snprintf(log->names[log->count], BREAK_CVAR_NAME_CAPACITY, "%s", name);
    log->count++;
    return log->stop_after == 0u || log->count < log->stop_after;
}

TEST(enumerate_is_sorted_filtered_and_counts_all_matches) {
    VisitLog log;
    BreakCVarRegistry *r = break_cvar_create(8u);
    ASSERT_NOT_NULL(r);
    ASSERT_EQ(add_int(r, "net.b", 0, 0, 1, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "app.z", 0, 0, 1, 0u, NULL), BREAK_CVAR_OK);
    ASSERT_EQ(add_int(r, "net.a", 0, 0, 1, 0u, NULL), BREAK_CVAR_OK);
    memset(&log, 0, sizeof(log));
    ASSERT_EQ(break_cvar_enumerate(r, "net.", visit_record, &log), 2u);
    ASSERT_EQ(log.count, 2u);
    ASSERT_STR_EQ(log.names[0], "net.a");
    ASSERT_STR_EQ(log.names[1], "net.b");
    memset(&log, 0, sizeof(log));
    log.stop_after = 1u;
    ASSERT_EQ(break_cvar_enumerate(r, NULL, visit_record, &log), 3u);
    ASSERT_EQ(log.count, 1u);
    ASSERT_STR_EQ(log.names[0], "app.z");
    break_cvar_destroy(r);
}

TEST(check_text_validates_without_setting) {
    BreakCVarRegistry *r = break_cvar_create(8u);
    u32 counter = 0u;
    bool matches = true;
    ASSERT_EQ(add_int(r, "app.n", 3, 0, 9, 0u, &counter), BREAK_CVAR_OK);
    ASSERT_EQ(break_cvar_check_text(r, "app.n", "3", &matches), BREAK_CVAR_OK);
    ASSERT_TRUE(matches);
    ASSERT_EQ(break_cvar_check_text(r, "app.n", "4", &matches), BREAK_CVAR_OK);
    ASSERT_TRUE(!matches);
    ASSERT_EQ(break_cvar_check_text(r, "app.n", "10", &matches), BREAK_CVAR_OVERLOAD);
    ASSERT_TRUE(!matches);
    ASSERT_EQ(break_cvar_check_text(r, "app.n", "x", NULL), BREAK_CVAR_INVALID);
    ASSERT_EQ(break_cvar_check_text(r, "app.none", "1", NULL), BREAK_CVAR_FAILED);
    ASSERT_EQ(break_cvar_check_text(r, "app.n", NULL, NULL), BREAK_CVAR_INVALID);
    ASSERT_EQ(counter, 0u);
    {
        BreakCVarValue v;
        ASSERT_EQ(break_cvar_get(r, "app.n", BREAK_CVAR_INT, &v), BREAK_CVAR_OK);
        ASSERT_EQ(v.integer, 3);
    }
    break_cvar_destroy(r);
}

TEST_MAIN_BEGIN()
    callback_count = 0u;
    RUN_TEST(register_and_read_all_types);
    RUN_TEST(registration_is_validated_and_capacity_is_fixed);
    RUN_TEST(set_enforces_type_range_permissions_and_callback);
    RUN_TEST(callbacks_cannot_reenter_mutation);
    RUN_TEST(config_roundtrip_preserves_types_and_notifies_changes_once);
    RUN_TEST(failed_config_load_is_atomic);
    RUN_TEST(config_rejects_nul_and_excessive_size);
    RUN_TEST(config_io_failures_do_not_replace_values);
    RUN_TEST(string_roundtrip_preserves_empty_and_internal_spaces);
    RUN_TEST(string_set_accepts_pointer_into_current_value);
    RUN_TEST(set_callback_can_defer_destroy_until_notification_ends);
    RUN_TEST(load_callback_destroy_still_finishes_outer_notification);
    RUN_TEST(archive_flag_limits_save_archived);
    RUN_TEST(require_restart_rejected_after_lock_and_load_stays_atomic);
    RUN_TEST(help_describe_reset_and_exists);
    RUN_TEST(format_and_parse_set_roundtrip_every_type);
    RUN_TEST(config_bools_accept_only_true_and_false);
    RUN_TEST(enumerate_is_sorted_filtered_and_counts_all_matches);
    RUN_TEST(check_text_validates_without_setting);
TEST_MAIN_END()
