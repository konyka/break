#include "test_framework.h"
#include <script/break_lua.h>
#include <script/break_lua_test_hooks.h>
#include <core/platform_thread.h>

#include <lua/lua.h>

#include <string.h>

/* Focused contract tests for the Stage 3 break_lua module registry
 * (Task 2: module load + versioned reload with old-version retention).
 * Links the test-only break_lua_test variant (BREAK_LUA_TESTING=1) for the
 * allocation budget hook and the module probe hooks; production break_lua
 * stays hook-free. No break_lua_runtime_call exists yet (Task 3): "old
 * version still serving" is asserted through the test-only registry probes
 * (live version/hash, module environment globals, persistent state table),
 * plus a successful later reload. */

/* Independent FNV-1a-64 so the tests cross-check the implementation's
 * hashes instead of trusting them. */
static u64 test_fnv1a64(const void *data, usize size)
{
    const unsigned char *p = (const unsigned char *)data;
    u64 h = UINT64_C(14695981039346656037);
    usize i;
    for (i = 0; i < size; i++) {
        h ^= (u64)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static usize chunk_len(const char *chunk)
{
    return strlen(chunk);
}

static const char kChunkV1[] =
    "marker = 1\n"                                             /* line 1 */
    "only_in_v1 = 100\n"                                       /* line 2 */
    "state.counter = (state.counter or 0) + 41\n"              /* line 3 */
    "function on_unload()\n"                                   /* line 4 */
    "    state.unload_count = (state.unload_count or 0) + 1\n" /* line 5 */
    "    state.unload_saw_marker = marker\n"                   /* line 6 */
    "end\n";                                                   /* line 7 */

static const char kChunkV2[] =
    "marker = 2\n"                                /* line 1 */
    "state.counter = (state.counter or 0) + 1\n"; /* line 2 */

static const char kChunkV3[] = "marker = 3\n";

static const char kChunkHookFails[] =
    "marker = 1\n"                 /* line 1 */
    "function on_unload()\n"       /* line 2 */
    "    error('unwilling')\n"     /* line 3 */
    "end\n";                       /* line 4 */

static const char kChunkSyntaxErr[] =
    "marker = 99\n"          /* line 1 */
    "this is broken (((\n";  /* line 2: syntax error here */

static const char kChunkRuntimeErr[] = "error('staged boom')\n";

static const char kChunkPartial[] =
    "state.counter = 99\n"      /* line 1: staged write happens */
    "error('late boom')\n";     /* line 2: then staging fails */

static const char kChunkLongErr[] = "error(string.rep('y', 300))\n";

static void assert_report_zeroed(const BreakLuaReloadReport *rep)
{
    ASSERT_EQ(rep->old_version, 0u);
    ASSERT_EQ(rep->new_version, 0u);
    ASSERT_EQ(rep->old_hash, UINT64_C(0));
    ASSERT_EQ(rep->new_hash, UINT64_C(0));
    ASSERT_FALSE(rep->committed);
    ASSERT_EQ(rep->error_line, 0u);
    ASSERT_EQ(rep->error[0], '\0');
}

TEST(load_basic_runs_in_module_env_with_persistent_state)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    lua_State *L;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);

    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_TRUE(st.loaded);
    ASSERT_EQ(st.version, 1u); /* first load starts at version 1 */
    ASSERT_EQ(st.hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
    ASSERT_EQ(break_lua_test_module_count(rt), 1u);

    /* Chunk globals live in the per-module environment. */
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 1.0);
    /* The state table exists separately from the chunk and was populated. */
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 41.0);
    /* Unknown module probes fail closed. */
    ASSERT_FALSE(break_lua_test_module_stat(rt, "ghost").loaded);
    ASSERT_FALSE(break_lua_test_module_env_number(rt, "ghost", "marker", &value));

    ASSERT_EQ(lua_gettop(L), 0); /* every exit path left the stack balanced */
    break_lua_runtime_destroy(rt);
}

TEST(load_duplicate_rejected_without_reload)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTestModuleStat st;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV2,
                                            chunk_len(kChunkV2)),
              BREAK_LUA_REJECTED);

    /* The rejected load changed nothing. */
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    ASSERT_EQ(st.hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
    ASSERT_EQ(break_lua_test_module_count(rt), 1u);
    {
        double value = 0.0;
        ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
        ASSERT_EQ(value, 1.0);
    }
    break_lua_runtime_destroy(rt);
}

TEST(load_oversize_source_bounded_overload)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    char big[128];
    char exact[64];

    memset(&cfg, 0, sizeof(cfg));
    cfg.max_module_bytes = 64u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);

    memset(big, 'x', sizeof(big)); /* contents never reach the parser */
    ASSERT_EQ(break_lua_runtime_load_module(rt, "big", big, sizeof(big)),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    ASSERT_FALSE(break_lua_test_module_stat(rt, "big").loaded);

    /* Exactly at the byte cap is admitted (the cap is inclusive). */
    memcpy(exact, "state.x=1 --", 12);
    memset(exact + 12, 'x', sizeof(exact) - 12u);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "exact", exact, sizeof(exact)),
              BREAK_LUA_OK);
    {
        double value = 0.0;
        ASSERT_TRUE(break_lua_test_module_state_number(rt, "exact", "x", &value));
        ASSERT_EQ(value, 1.0);
    }
    break_lua_runtime_destroy(rt);
}

TEST(load_module_count_cap_overload)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    static const char tiny[] = "marker=1\n";

    memset(&cfg, 0, sizeof(cfg));
    cfg.max_modules = 2u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "a", tiny, chunk_len(tiny)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "b", tiny, chunk_len(tiny)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "c", tiny, chunk_len(tiny)),
              BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_test_module_count(rt), 2u);

    /* A duplicate name is REJECTED even when the registry is full: the
     * duplicate check wins over the count check (reload is the escape). */
    ASSERT_EQ(break_lua_runtime_load_module(rt, "a", tiny, chunk_len(tiny)),
              BREAK_LUA_REJECTED);
    break_lua_runtime_destroy(rt);
}

TEST(load_invalid_args)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    char longname[200];
    static const char tiny[] = "marker=1\n";
    ASSERT_NOT_NULL(rt);

    memset(longname, 'a', sizeof(longname) - 1u);
    longname[sizeof(longname) - 1u] = '\0';

    ASSERT_EQ(break_lua_runtime_load_module(NULL, "m", tiny, chunk_len(tiny)),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_load_module(rt, NULL, tiny, chunk_len(tiny)),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "", tiny, chunk_len(tiny)),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_load_module(rt, longname, tiny, chunk_len(tiny)),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "m", NULL, chunk_len(tiny)),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "m", tiny, 0u),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "m", NULL, 0u),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    break_lua_runtime_destroy(rt);
}

TEST(load_syntax_error_fails_closed)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    lua_State *L;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "bad", kChunkSyntaxErr,
                                            chunk_len(kChunkSyntaxErr)),
              BREAK_LUA_FAILED);
    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    ASSERT_FALSE(break_lua_test_module_stat(rt, "bad").loaded);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

TEST(load_staging_runtime_error_fails_closed)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    lua_State *L;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "bad", kChunkRuntimeErr,
                                            chunk_len(kChunkRuntimeErr)),
              BREAK_LUA_FAILED);
    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    ASSERT_FALSE(break_lua_test_module_stat(rt, "bad").loaded);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

TEST(reload_success_commits_version_hash_and_preserved_state)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    lua_State *L;
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), &rep),
              BREAK_LUA_OK);

    /* Report fully populated on the success path. */
    ASSERT_TRUE(rep.committed);
    ASSERT_EQ(rep.old_version, 1u);
    ASSERT_EQ(rep.new_version, 2u);
    ASSERT_EQ(rep.old_hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
    ASSERT_EQ(rep.new_hash, test_fnv1a64(kChunkV2, chunk_len(kChunkV2)));
    ASSERT_EQ(rep.error_line, 0u);
    ASSERT_EQ(rep.error[0], '\0');

    /* Registry now serves version 2. */
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_TRUE(st.loaded);
    ASSERT_EQ(st.version, 2u);
    ASSERT_EQ(st.hash, test_fnv1a64(kChunkV2, chunk_len(kChunkV2)));
    ASSERT_EQ(break_lua_test_module_count(rt), 1u);

    /* New environment committed: new marker, old chunk's globals gone. */
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 2.0);
    ASSERT_FALSE(break_lua_test_module_env_number(rt, "mod", "only_in_v1", &value));

    /* State table survived the reload by identity: v1 stored 41, the staged
     * v2 chunk observed the preserved value and added 1. */
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 42.0);

    /* The old module's on_unload ran before commit: it still saw the OLD
     * environment (marker == 1) and ran exactly once. */
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "unload_count", &value));
    ASSERT_EQ(value, 1.0);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "unload_saw_marker", &value));
    ASSERT_EQ(value, 1.0);

    /* Second reload: version is monotonic; v2 defines no on_unload, so the
     * hook is optional and simply does not run. */
    memset(&rep, 0, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV3,
                                              chunk_len(kChunkV3), &rep),
              BREAK_LUA_OK);
    ASSERT_TRUE(rep.committed);
    ASSERT_EQ(rep.old_version, 2u);
    ASSERT_EQ(rep.new_version, 3u);
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 3u);
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 3.0);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 42.0); /* v3 does not touch state: v2's value persists */
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "unload_count", &value));
    ASSERT_EQ(value, 1.0); /* no hook on v2: count unchanged */

    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

TEST(reload_syntax_error_keeps_old_version_serving)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkSyntaxErr,
                                              chunk_len(kChunkSyntaxErr), &rep),
              BREAK_LUA_FAILED);

    /* Report fully populated on the failure path. */
    ASSERT_FALSE(rep.committed);
    ASSERT_EQ(rep.old_version, 1u);
    ASSERT_EQ(rep.new_version, 1u); /* no version consumed by a failed reload */
    ASSERT_EQ(rep.old_hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
    ASSERT_EQ(rep.new_hash,
              test_fnv1a64(kChunkSyntaxErr, chunk_len(kChunkSyntaxErr)));
    ASSERT_EQ(rep.error_line, 2u); /* the syntax error is on line 2 */
    ASSERT_TRUE(rep.error[0] != '\0');
    ASSERT_TRUE(strlen(rep.error) < sizeof(rep.error));

    /* The old version is fully intact and still serving. */
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    ASSERT_EQ(st.hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 1.0);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 41.0); /* the broken chunk never executed */

    /* And a later well-formed reload still commits. */
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), &rep),
              BREAK_LUA_OK);
    ASSERT_TRUE(rep.committed);
    ASSERT_EQ(rep.new_version, 2u);
    break_lua_runtime_destroy(rt);
}

TEST(reload_staging_runtime_error_keeps_old_version_serving)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);

    memset(&rep, 0, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkRuntimeErr,
                                              chunk_len(kChunkRuntimeErr), &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    ASSERT_EQ(rep.old_version, 1u);
    ASSERT_EQ(rep.new_version, 1u);
    ASSERT_EQ(rep.error_line, 1u); /* error() on line 1 carries its position */
    ASSERT_TRUE(strstr(rep.error, "staged boom") != NULL);

    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 1.0);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 41.0); /* error() fired before any state write */
    break_lua_runtime_destroy(rt);
}

TEST(reload_staging_error_partial_state_writes_are_not_rolled_back)
{
    /* Documented semantics: only the environment/version commit is atomic.
     * The state table is the module's own data; a staged chunk that writes
     * to state and THEN fails leaves its partial writes behind. */
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    double value = 0.0;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkPartial,
                                              chunk_len(kChunkPartial), &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);

    /* Old environment still serves (marker 1), but the staged chunk's state
     * write is visible: state is shared, never rolled back. */
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 1.0);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 99.0);

    /* The next successful reload observes even that partial state. */
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), &rep),
              BREAK_LUA_OK);
    ASSERT_TRUE(rep.committed);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "counter", &value));
    ASSERT_EQ(value, 100.0); /* 99 (partial write) + 1 (v2 chunk) */
    break_lua_runtime_destroy(rt);
}

TEST(reload_unload_hook_error_keeps_old_version_serving)
{
    /* A failing on_unload vetoes the reload: the commit never happens, the
     * old environment/version stay live. (A module whose hook always errors
     * wedges itself at its current version by its own choice.) */
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkHookFails,
                                            chunk_len(kChunkHookFails)),
              BREAK_LUA_OK);

    memset(&rep, 0, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    ASSERT_EQ(rep.old_version, 1u);
    ASSERT_EQ(rep.new_version, 1u);
    ASSERT_EQ(rep.error_line, 3u); /* error() inside on_unload at line 3 */
    ASSERT_TRUE(strstr(rep.error, "unwilling") != NULL);

    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    ASSERT_EQ(st.hash, test_fnv1a64(kChunkHookFails, chunk_len(kChunkHookFails)));
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
    ASSERT_EQ(value, 1.0);
    ASSERT_EQ(break_lua_test_module_count(rt), 1u);

    /* The hook still vetoes a different candidate, too. */
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV3,
                                              chunk_len(kChunkV3), &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    break_lua_runtime_destroy(rt);
}

TEST(reload_unknown_module_is_stale)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    ASSERT_NOT_NULL(rt);

    memset(&rep, 0xFF, sizeof(rep));
    /* Contract: reload of a name that was never loaded is BREAK_LUA_STALE
     * (the name names no live object), never an implicit load. */
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "ghost", kChunkV1,
                                              chunk_len(kChunkV1), &rep),
              BREAK_LUA_STALE);
    assert_report_zeroed(&rep);
    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    break_lua_runtime_destroy(rt);
}

TEST(reload_oversize_overload_leaves_report_populated)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    BreakLuaReloadReport rep;
    char big[128];
    char exact[64];

    memset(&cfg, 0, sizeof(cfg));
    cfg.max_module_bytes = 64u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);

    memcpy(exact, "state.x=1 --", 12);
    memset(exact + 12, 'x', sizeof(exact) - 12u);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", exact, sizeof(exact)),
              BREAK_LUA_OK);

    memset(big, 'y', sizeof(big));
    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", big, sizeof(big), &rep),
              BREAK_LUA_OVERLOAD);
    ASSERT_FALSE(rep.committed);
    ASSERT_EQ(rep.old_version, 1u);
    ASSERT_EQ(rep.new_version, 1u);
    ASSERT_EQ(rep.old_hash, test_fnv1a64(exact, sizeof(exact)));
    ASSERT_EQ(rep.new_hash, UINT64_C(0)); /* rejected before hashing */
    ASSERT_EQ(rep.error_line, 0u);        /* not a Lua loader/runtime error */
    ASSERT_EQ(rep.error[0], '\0');

    /* Old version untouched. */
    {
        BreakLuaTestModuleStat st = break_lua_test_module_stat(rt, "mod");
        double value = 0.0;
        ASSERT_EQ(st.version, 1u);
        ASSERT_TRUE(break_lua_test_module_state_number(rt, "mod", "x", &value));
        ASSERT_EQ(value, 1.0);
    }
    break_lua_runtime_destroy(rt);
}

TEST(reload_report_null_is_allowed)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTestModuleStat st;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    /* The report is optional: NULL means "no details wanted". */
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), NULL),
              BREAK_LUA_OK);
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 2u);
    break_lua_runtime_destroy(rt);
}

TEST(reload_invalid_args_write_zeroed_report)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    static const char tiny[] = "marker=1\n";
    ASSERT_NOT_NULL(rt);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(NULL, "m", tiny, chunk_len(tiny), &rep),
              BREAK_LUA_INVALID);
    assert_report_zeroed(&rep);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, NULL, tiny, chunk_len(tiny), &rep),
              BREAK_LUA_INVALID);
    assert_report_zeroed(&rep);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "m", NULL, chunk_len(tiny), &rep),
              BREAK_LUA_INVALID);
    assert_report_zeroed(&rep);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "m", tiny, 0u, &rep),
              BREAK_LUA_INVALID);
    assert_report_zeroed(&rep);

    memset(&rep, 0xFF, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "", tiny, chunk_len(tiny), &rep),
              BREAK_LUA_INVALID);
    assert_report_zeroed(&rep);

    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    break_lua_runtime_destroy(rt);
}

TEST(reload_error_string_truncated_to_report_bounds)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaReloadReport rep;
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    memset(&rep, 0, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkLongErr,
                                              chunk_len(kChunkLongErr), &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    /* 300+ byte Lua error message truncated into the 128-byte field. */
    ASSERT_TRUE(strlen(rep.error) > 100u);
    ASSERT_TRUE(strlen(rep.error) <= sizeof(rep.error) - 1u);
    ASSERT_TRUE(strstr(rep.error, "yyy") != NULL);
    break_lua_runtime_destroy(rt);
}

static BreakLuaRuntime *g_owner_rt;
static BreakLuaError g_owner_load_result;
static BreakLuaError g_owner_reload_result;
static BreakLuaError g_owner_set_result;
static BreakLuaError g_owner_set_table_result;
static BreakLuaError g_owner_path_result;
static BreakLuaError g_owner_path_null_result;
static BreakLuaPathValue g_owner_path_value;
static BreakLuaReloadReport g_owner_report;

static PLATFORM_THREAD_RET module_owner_probe_worker(PLATFORM_THREAD_ARG arg)
{
    static const char tiny[] = "marker=1\n";
    static const char *path[] = {"marker"};
    (void)arg;
    memset(&g_owner_report, 0xFF, sizeof(g_owner_report));
    g_owner_load_result = break_lua_runtime_load_module(
        g_owner_rt, "m", tiny, chunk_len(tiny));
    g_owner_reload_result = break_lua_runtime_reload_module(
        g_owner_rt, "m", tiny, chunk_len(tiny), &g_owner_report);
    g_owner_set_result = break_lua_runtime_set_module_number(g_owner_rt, "m", "x", 1.0);
    g_owner_set_table_result = break_lua_runtime_set_module_table_number(
        g_owner_rt, "m", "state", "x", 1.0);
    g_owner_path_value.type = BREAK_LUA_PATH_OTHER;
    g_owner_path_value.number = 99.0;
    g_owner_path_result = break_lua_runtime_get_module_path_value(
        g_owner_rt, "m", path, 1u, &g_owner_path_value);
    g_owner_path_null_result = break_lua_runtime_get_module_path_value(
        g_owner_rt, "m", path, 1u, NULL);
    return PLATFORM_THREAD_RETURN;
}

TEST(module_apis_reject_non_owner_threads)
{
    PlatformThread t;
    BreakLuaTestModuleStat st;

    g_owner_rt = break_lua_runtime_create(NULL);
    ASSERT_NOT_NULL(g_owner_rt);

    ASSERT_TRUE(platform_thread_create(&t, module_owner_probe_worker, NULL));
    platform_thread_join(t);
    ASSERT_EQ(g_owner_load_result, BREAK_LUA_REJECTED);
    ASSERT_EQ(g_owner_reload_result, BREAK_LUA_REJECTED);
    ASSERT_EQ(g_owner_set_result, BREAK_LUA_REJECTED);
    ASSERT_EQ(g_owner_set_table_result, BREAK_LUA_REJECTED);
    ASSERT_EQ(g_owner_path_result, BREAK_LUA_REJECTED);
    ASSERT_EQ(g_owner_path_null_result, BREAK_LUA_REJECTED);
    ASSERT_EQ(g_owner_path_value.type, BREAK_LUA_PATH_NIL);
    ASSERT_EQ(g_owner_path_value.number, 0.0);
    assert_report_zeroed(&g_owner_report);
    ASSERT_EQ(break_lua_test_module_count(g_owner_rt), 0u);

    /* The owner thread itself is unaffected. */
    ASSERT_EQ(break_lua_runtime_load_module(g_owner_rt, "m", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    st = break_lua_test_module_stat(g_owner_rt, "m");
    ASSERT_EQ(st.version, 1u);

    break_lua_runtime_destroy(g_owner_rt);
    g_owner_rt = NULL;
}

TEST(oom_injection_on_load_and_reload_is_bounded)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTestModuleStat st;
    u64 budget;
    ASSERT_NOT_NULL(rt);

    /* Every under-budget load fails OOM (Lua allocator or C-side copy) and
     * registers nothing; the ASan lane proves the cleanup leak-free. */
    for (budget = 0u; budget <= 7u; budget++) {
        break_lua_test_set_alloc_budget(budget);
        ASSERT_EQ(break_lua_runtime_load_module(rt, "oom_mod", kChunkV1,
                                                chunk_len(kChunkV1)),
                  BREAK_LUA_OOM);
        ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    }
    budget = 8u;
    for (;;) {
        BreakLuaError err;
        break_lua_test_set_alloc_budget(budget);
        err = break_lua_runtime_load_module(rt, "oom_mod", kChunkV1,
                                            chunk_len(kChunkV1));
        if (err == BREAK_LUA_OK) {
            break;
        }
        ASSERT_EQ(err, BREAK_LUA_OOM);
        ASSERT_EQ(break_lua_test_module_count(rt), 0u);
        ASSERT_TRUE(budget <= (u64)(1u << 20));
        budget *= 2u;
    }
    break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
    ASSERT_EQ(break_lua_test_module_count(rt), 1u);

    /* Reload with an exhausted budget: bounded OOM, old version retained. */
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    break_lua_test_set_alloc_budget(0u);
    {
        BreakLuaReloadReport rep;
        memset(&rep, 0xFF, sizeof(rep));
        ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                                  chunk_len(kChunkV2), &rep),
                  BREAK_LUA_OOM);
        ASSERT_FALSE(rep.committed);
        ASSERT_EQ(rep.old_version, 1u);
        ASSERT_EQ(rep.new_version, 1u);
        ASSERT_EQ(rep.old_hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
        ASSERT_EQ(rep.new_hash, test_fnv1a64(kChunkV2, chunk_len(kChunkV2)));
    }
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    {
        double value = 0.0;
        ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "marker", &value));
        ASSERT_EQ(value, 1.0);
    }

    /* Budget lifted: the same reload commits. */
    break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
    {
        BreakLuaReloadReport rep;
        ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                                  chunk_len(kChunkV2), &rep),
                  BREAK_LUA_OK);
        ASSERT_TRUE(rep.committed);
        ASSERT_EQ(rep.new_version, 2u);
    }
    break_lua_runtime_destroy(rt);
}

/* Counts module environments pinned in the registry: tables whose raw
 * `state` field is a table (the shape staging gives every env). Call with
 * the allocation budget disabled (the key push may allocate). */
static int count_registry_envs(lua_State *L)
{
    int count = 0;
    lua_pushliteral(L, "state");                    /* [key] */
    lua_pushnil(L);                                 /* [key nil] */
    while (lua_next(L, LUA_REGISTRYINDEX) != 0) {   /* [key k v] */
        if (lua_istable(L, -1)) {
            lua_pushvalue(L, -3);                   /* [key k v key] */
            lua_rawget(L, -2);                      /* [key k v state?] */
            if (lua_istable(L, -1)) {
                count++;
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);                              /* [key k] */
    }
    lua_pop(L, 1);
    return count;
}

TEST(oom_failed_reload_commit_releases_staged_env)
{
    /* No on_unload in the source: the commit op must intern "on_unload"
     * for its lookup, so some budget lets staging finish (taking the
     * staged env ref) and then fails the commit on that allocation. Every
     * failed reload must leave exactly the live env pinned. */
    static const char kNoHook[] = "marker = 7\n";
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    lua_State *L;
    u64 budget;
    bool committed = false;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kNoHook,
                                            chunk_len(kNoHook)),
              BREAK_LUA_OK);
    lua_gc(L, LUA_GCCOLLECT);
    ASSERT_EQ(count_registry_envs(L), 1);

    for (budget = 0u; budget <= 4096u && !committed; budget++) {
        BreakLuaReloadReport rep;
        BreakLuaError err;
        break_lua_test_set_alloc_budget(budget);
        err = break_lua_runtime_reload_module(rt, "mod", kNoHook,
                                              chunk_len(kNoHook), &rep);
        break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
        ASSERT_EQ(lua_gettop(L), 0);
        if (err == BREAK_LUA_OK) {
            ASSERT_TRUE(rep.committed);
            committed = true;
        } else {
            ASSERT_EQ(err, BREAK_LUA_OOM);
            ASSERT_FALSE(rep.committed);
            ASSERT_EQ(break_lua_test_module_stat(rt, "mod").version, 1u);
        }
        lua_gc(L, LUA_GCCOLLECT);
        ASSERT_EQ(count_registry_envs(L), 1);
    }
    ASSERT_TRUE(committed);
    ASSERT_EQ(break_lua_test_module_stat(rt, "mod").version, 2u);
    break_lua_runtime_destroy(rt);
}

/* ------------------------------------------------------------------ */
/* Instruction budget over module code executed OUTSIDE frame hooks     */
/* (staging chunk runs + the on_unload commit hook).                    */
/* ------------------------------------------------------------------ */

static const char kChunkStageSpin[] =
    "local i = 0\n"
    "while true do i = i + 1 end\n";

static const char kChunkStageLoopBounded[] =
    "local s = 0\n"
    "for i = 1, 1000 do s = s + i end\n"
    "state.staged_sum = s\n";

static const char kChunkOnUnloadSpin[] =
    "marker = 1\n"
    "function on_unload()\n"
    "    while true do end\n"
    "end\n";

/* NEW-C4 (fix round 4): a script-level pcall must NOT catch the staging
 * trip — the sandboxed pcall re-raises the host-owned sentinel value, so
 * the chunk dies before writing state. */
static const char kChunkStagePcallSpin[] =
    "local ok, err = pcall(function() while true do end end)\n"
    "state.caught = 1\n"; /* never reached: the trip is uncatchable */

/* A load whose chunk top level spins forever must ABORT bounded when the
 * runtime has an instruction budget: the staging execution is armed with
 * the same per-invocation count hook as frame hooks. */
TEST(staging_budget_trip_on_load_is_bounded)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    memset(&cfg, 0, sizeof(cfg));
    cfg.instruction_budget = 100000u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);

    ASSERT_EQ(break_lua_runtime_load_module(rt, "spin", kChunkStageSpin,
                                            chunk_len(kChunkStageSpin)),
              BREAK_LUA_FAILED);
    /* Nothing registered; the runtime is unaffected and reusable. */
    ASSERT_EQ(break_lua_test_module_count(rt), 0u);
    ASSERT_FALSE(break_lua_test_module_hooks_disabled(rt, "spin"));
    ASSERT_EQ(break_lua_runtime_load_module(rt, "ok", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_test_module_count(rt), 1u);

    break_lua_runtime_destroy(rt);
}

/* Same trip during a reload's staging: bounded failure, the live version
 * keeps serving (no mark — the runaway policy governs frame hooks; a failed
 * staging leaves the old version fully live per the MODULES contract). */
TEST(staging_budget_trip_on_reload_keeps_old_version_serving)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    memset(&cfg, 0, sizeof(cfg));
    cfg.instruction_budget = 100000u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);

    memset(&rep, 0, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkStageSpin,
                                              chunk_len(kChunkStageSpin),
                                              &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    ASSERT_EQ(rep.old_version, 1u);
    ASSERT_EQ(rep.new_version, 1u); /* a failed reload consumes no version */
    ASSERT_TRUE(strstr(rep.error, "instruction budget exceeded") != NULL);
    /* The trip raises a bare sentinel VALUE via lua_error (fix round 4,
     * NEW-C4): it never carries a position prefix — even for a trip inside
     * a Lua function called from the chunk — so no line parses. Consumers
     * handle the position-less canonical text (the console logs it
     * verbatim, bounded). */
    ASSERT_EQ(rep.error_line, 0u);

    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_TRUE(st.loaded);
    ASSERT_EQ(st.version, 1u);
    ASSERT_EQ(st.hash, test_fnv1a64(kChunkV1, chunk_len(kChunkV1)));
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "only_in_v1",
                                                 &value));
    ASSERT_EQ(value, 100.0);
    ASSERT_FALSE(break_lua_test_module_hooks_disabled(rt, "mod"));

    /* The runtime stays fully usable: an ordinary reload commits. */
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), &rep),
              BREAK_LUA_OK);
    ASSERT_TRUE(rep.committed);
    ASSERT_EQ(rep.new_version, 2u);

    break_lua_runtime_destroy(rt);
}

/* A staging run that fits the budget completes normally (the budget bounds
 * staging execution, it does not forbid it). */
TEST(staging_within_budget_runs_normally)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    double value = 0.0;
    memset(&cfg, 0, sizeof(cfg));
    cfg.instruction_budget = 1000000u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "loop", kChunkStageLoopBounded,
                                            chunk_len(kChunkStageLoopBounded)),
              BREAK_LUA_OK);
    ASSERT_TRUE(break_lua_test_module_state_number(rt, "loop", "staged_sum",
                                                   &value));
    ASSERT_EQ(value, 500500.0);
    break_lua_runtime_destroy(rt);
}

/* The commit-path on_unload hook is armed too: an on_unload that spins
 * forever vetoes the reload BOUNDED (the wedge stays the module's own
 * policy choice — it just can no longer hang the host). */
TEST(on_unload_budget_trip_vetoes_reload_bounded)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    memset(&cfg, 0, sizeof(cfg));
    cfg.instruction_budget = 100000u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkOnUnloadSpin,
                                            chunk_len(kChunkOnUnloadSpin)),
              BREAK_LUA_OK);

    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkV2,
                                              chunk_len(kChunkV2), &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    ASSERT_EQ(rep.new_version, 1u);
    ASSERT_TRUE(strstr(rep.error, "instruction budget exceeded") != NULL);
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u); /* old version retained */

    break_lua_runtime_destroy(rt);
}

/* NEW-C4: the sandboxed pcall is budget-transparent, so a chunk top level
 * cannot pcall-shield an infinite loop through staging. */
TEST(staging_budget_trip_is_uncatchable_by_script_pcall)
{
    BreakLuaRuntimeConfig cfg;
    BreakLuaRuntime *rt;
    BreakLuaReloadReport rep;
    BreakLuaTestModuleStat st;
    double value = 0.0;
    memset(&cfg, 0, sizeof(cfg));
    cfg.instruction_budget = 100000u;
    rt = break_lua_runtime_create(&cfg);
    ASSERT_NOT_NULL(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", kChunkV1,
                                            chunk_len(kChunkV1)),
              BREAK_LUA_OK);

    memset(&rep, 0, sizeof(rep));
    ASSERT_EQ(break_lua_runtime_reload_module(rt, "mod", kChunkStagePcallSpin,
                                              chunk_len(kChunkStagePcallSpin),
                                              &rep),
              BREAK_LUA_FAILED);
    ASSERT_FALSE(rep.committed);
    ASSERT_TRUE(strstr(rep.error, "instruction budget exceeded") != NULL);
    /* The sentinel is bare (raised via lua_error): no position prefix. */
    ASSERT_EQ(rep.error_line, 0u);
    /* The script's catch point never ran; the old version keeps serving. */
    ASSERT_FALSE(break_lua_test_module_state_number(rt, "mod", "caught",
                                                    &value));
    st = break_lua_test_module_stat(rt, "mod");
    ASSERT_EQ(st.version, 1u);
    ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "only_in_v1",
                                                 &value));

    break_lua_runtime_destroy(rt);
}

/* Host writes use raw module-environment access: a global is created or
 * replaced, while a table write requires an existing table and never falls
 * through the sandbox metatable. Calls run through the protected op
 * dispatcher, including allocation failure. */
TEST(host_writes_module_globals_and_existing_table_fields)
{
    static const char chunk[] =
        "movie_speed = 1\n"
        "settings = { nested = 2 }\n"
        "not_table = 3\n"
        "function read()\n"
        "    return movie_speed, settings.nested, settings.added\n"
        "end\n";
    char longname[BREAK_LUA_MAX_MODULE_NAME_BYTES + 1u];
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaValue rets[3];
    lua_State *L;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", chunk, chunk_len(chunk)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "mod", "movie_speed", 2.5),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_set_module_table_number(rt, "mod", "settings",
                                                        "nested", 4.25),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_set_module_table_number(rt, "mod", "settings",
                                                        "added", 6.5),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call(rt, "mod", "read", NULL, 0u, rets, 3u),
              BREAK_LUA_OK);
    ASSERT_EQ(rets[0].type, BREAK_LUA_VALUE_NUMBER);
    ASSERT_EQ(rets[1].type, BREAK_LUA_VALUE_NUMBER);
    ASSERT_EQ(rets[2].type, BREAK_LUA_VALUE_NUMBER);
    ASSERT_EQ(rets[0].as.n, 2.5);
    ASSERT_EQ(rets[1].as.n, 4.25);
    ASSERT_EQ(rets[2].as.n, 6.5);

    ASSERT_EQ(break_lua_runtime_set_module_table_number(rt, "mod", "missing", "x", 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_table_number(rt, "mod", "not_table", "x", 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "ghost", "x", 1.0),
              BREAK_LUA_STALE);
    ASSERT_EQ(break_lua_runtime_set_module_number(NULL, "mod", "x", 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, NULL, "x", 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "mod", NULL, 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "mod", "", 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_table_number(rt, "mod", "settings", NULL, 1.0),
              BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_table_number(rt, "mod", "settings", "", 1.0),
              BREAK_LUA_INVALID);
    memset(longname, 'x', sizeof(longname) - 1u);
    longname[sizeof(longname) - 1u] = '\0';
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "mod", longname, 1.0),
              BREAK_LUA_INVALID);

    break_lua_test_set_alloc_budget(0u);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "mod", "fresh_value", 9.0),
              BREAK_LUA_OOM);
    break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
    rets[0].as.n = 0.0;
    ASSERT_EQ(break_lua_runtime_call(rt, "mod", "read", NULL, 0u, rets, 1u),
              BREAK_LUA_OK);
    ASSERT_EQ(rets[0].as.n, 2.5);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

TEST(module_path_value_reads_nested_values_raw)
{
    static const char chunk[] =
        "Shake = {Properties = {Radius = 30.0, Shake = 0.05, Enabled = true}}\n"
        "not_table = 3\n"
        "fallback_seen = tostring(7)\n";
    static const char *radius[] = {"Shake", "Properties", "Radius"};
    static const char *properties[] = {"Shake", "Properties"};
    static const char *missing[] = {"Shake", "Properties", "Missing"};
    static const char *other[] = {"Shake", "Properties", "Enabled"};
    static const char *fallback[] = {"tostring"};
    static const char *fallback_seen[] = {"fallback_seen"};
    static const char *not_table[] = {"not_table", "x"};
    BreakLuaPathValue value;
    lua_State *L;
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", chunk, chunk_len(chunk)),
              BREAK_LUA_OK);

    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", radius, 3u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NUMBER);
    ASSERT_EQ(value.number, 30.0);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", properties, 2u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_TABLE);
    ASSERT_EQ(value.number, 0.0);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", missing, 3u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NIL);
    ASSERT_EQ(value.number, 0.0);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", other, 3u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_OTHER);
    ASSERT_EQ(value.number, 0.0);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", fallback, 1u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NIL);
    ASSERT_EQ(value.number, 0.0);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", fallback_seen, 1u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_OTHER);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", not_table, 2u, &value),
              BREAK_LUA_INVALID);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NIL);
    ASSERT_EQ(value.number, 0.0);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

TEST(module_number_writes_and_paths_use_reference_float_representation)
{
    static const char chunk[] =
        "number = 0.0\n"
        "literal_fraction = 0.1\n"
        "settings = { nested = 0.0 }\n"
        "not_table = 3\n"
        "function read() return number, settings.nested end\n";
    static const char *global_path[] = {"number"};
    static const char *literal_fraction_path[] = {"literal_fraction"};
    static const char *nested_path[] = {"settings", "nested"};
    static const double inputs[] = {16777217.0, 0.1, -16777219.0};
    static const double expected[] = {
        16777216.0, 0.100000001490116119384765625, -16777220.0};
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaPathValue path_value;
    BreakLuaValue rets[2];
    double raw = 0.0;
    lua_State *L;
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", chunk, chunk_len(chunk)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(
                  rt, "mod", literal_fraction_path, 1u, &path_value), BREAK_LUA_OK);
    ASSERT_EQ(path_value.type, BREAK_LUA_PATH_NUMBER);
    ASSERT_EQ(path_value.number, 0.100000001490116119384765625);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(break_lua_runtime_set_module_number(
                      rt, "mod", "number", inputs[i]), BREAK_LUA_OK);
        ASSERT_EQ(break_lua_runtime_set_module_table_number(
                      rt, "mod", "settings", "nested", inputs[i]), BREAK_LUA_OK);
        ASSERT_TRUE(break_lua_test_module_env_number(rt, "mod", "number", &raw));
        ASSERT_EQ(raw, expected[i]);
        ASSERT_EQ(break_lua_runtime_call(rt, "mod", "read", NULL, 0u, rets, 2u),
                  BREAK_LUA_OK);
        ASSERT_EQ(rets[0].type, BREAK_LUA_VALUE_NUMBER);
        ASSERT_EQ(rets[1].type, BREAK_LUA_VALUE_NUMBER);
        ASSERT_EQ(rets[0].as.n, expected[i]);
        ASSERT_EQ(rets[1].as.n, expected[i]);
        ASSERT_EQ(break_lua_runtime_get_module_path_value(
                      rt, "mod", global_path, 1u, &path_value), BREAK_LUA_OK);
        ASSERT_EQ(path_value.type, BREAK_LUA_PATH_NUMBER);
        ASSERT_EQ(path_value.number, expected[i]);
        ASSERT_EQ(break_lua_runtime_get_module_path_value(
                      rt, "mod", nested_path, 2u, &path_value), BREAK_LUA_OK);
        ASSERT_EQ(path_value.type, BREAK_LUA_PATH_NUMBER);
        ASSERT_EQ(path_value.number, expected[i]);
    }
    ASSERT_EQ(break_lua_runtime_set_module_table_number(
                  rt, "mod", "not_table", "nested", 1.0), BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(
                  rt, "mod", nested_path, 2u, &path_value), BREAK_LUA_OK);
    ASSERT_EQ(path_value.number, -16777220.0);
    ASSERT_EQ(break_lua_runtime_set_module_number(
                  rt, "ghost", "number", 1.0), BREAK_LUA_STALE);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(
                  rt, "mod", global_path, 1u, &path_value), BREAK_LUA_OK);
    ASSERT_EQ(path_value.number, -16777220.0);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

static void assert_path_error(BreakLuaRuntime *rt, const char *module,
                              const char *const path[], usize path_count,
                              BreakLuaError expected)
{
    BreakLuaPathValue value = {BREAK_LUA_PATH_OTHER, 99.0};
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, module, path, path_count, &value),
              expected);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NIL);
    ASSERT_EQ(value.number, 0.0);
}

TEST(module_path_value_enforces_admission_and_oom)
{
    static const char *radius[] = {"Shake", "Properties", "Radius"};
    static const char *fresh[] = {"fresh"};
    static const char *empty[] = {""};
    static const char *null_component[] = {NULL};
    const char *deep[17];
    char chunk[512];
    char longname[BREAK_LUA_MAX_MODULE_NAME_BYTES + 1u];
    char accepted_name[BREAK_LUA_MAX_MODULE_NAME_BYTES];
    const char *long_component[] = {longname};
    const char *accepted_path[] = {accepted_name};
    BreakLuaPathValue value;
    lua_State *L;
    usize offset;
    int written;
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    ASSERT_NOT_NULL(rt);
    L = (lua_State *)break_lua_test_lua_state(rt);
    written = snprintf(chunk, sizeof(chunk), "Shake = {Properties = {Radius = 30.0}}\n");
    ASSERT_TRUE(written > 0 && (usize)written < sizeof(chunk));
    offset = (usize)written;
    for (u32 i = 0u; i < 17u; ++i) {
        deep[i] = "a";
        written = snprintf(chunk + offset, sizeof(chunk) - offset, "a={");
        ASSERT_TRUE(written > 0 && (usize)written < sizeof(chunk) - offset);
        offset += (usize)written;
    }
    written = snprintf(chunk + offset, sizeof(chunk) - offset, "17");
    ASSERT_TRUE(written > 0 && (usize)written < sizeof(chunk) - offset);
    offset += (usize)written;
    for (u32 i = 0u; i < 17u; ++i) {
        written = snprintf(chunk + offset, sizeof(chunk) - offset, "}");
        ASSERT_TRUE(written > 0 && (usize)written < sizeof(chunk) - offset);
        offset += (usize)written;
    }
    ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", chunk, chunk_len(chunk)),
              BREAK_LUA_OK);
    memset(longname, 'x', sizeof(longname) - 1u);
    longname[sizeof(longname) - 1u] = '\0';
    memset(accepted_name, 'y', sizeof(accepted_name) - 1u);
    accepted_name[sizeof(accepted_name) - 1u] = '\0';

    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", deep, 16u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_TABLE);
    ASSERT_EQ(value.number, 0.0);
    assert_path_error(rt, "mod", deep, 17u, BREAK_LUA_INVALID);

    assert_path_error(NULL, "mod", radius, 3u, BREAK_LUA_INVALID);
    assert_path_error(rt, NULL, radius, 3u, BREAK_LUA_INVALID);
    assert_path_error(rt, "", radius, 3u, BREAK_LUA_INVALID);
    assert_path_error(rt, longname, radius, 3u, BREAK_LUA_INVALID);
    assert_path_error(rt, "mod", NULL, 3u, BREAK_LUA_INVALID);
    assert_path_error(rt, "mod", radius, 0u, BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", radius, 3u, NULL),
              BREAK_LUA_INVALID);
    assert_path_error(rt, "mod", empty, 1u, BREAK_LUA_INVALID);
    assert_path_error(rt, "mod", null_component, 1u, BREAK_LUA_INVALID);
    assert_path_error(rt, "mod", long_component, 1u, BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_set_module_number(rt, "mod", accepted_name, 7.0),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", accepted_path, 1u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NUMBER);
    ASSERT_EQ(value.number, 7.0);
    assert_path_error(rt, "ghost", radius, 3u, BREAK_LUA_STALE);

    break_lua_test_set_alloc_budget(0u);
    assert_path_error(rt, "mod", fresh, 1u, BREAK_LUA_OOM);
    break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", radius, 3u, &value),
              BREAK_LUA_OK);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NUMBER);
    ASSERT_EQ(value.number, 30.0);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}

TEST_MAIN_BEGIN()
    RUN_TEST(load_basic_runs_in_module_env_with_persistent_state);
    RUN_TEST(load_duplicate_rejected_without_reload);
    RUN_TEST(load_oversize_source_bounded_overload);
    RUN_TEST(load_module_count_cap_overload);
    RUN_TEST(load_invalid_args);
    RUN_TEST(load_syntax_error_fails_closed);
    RUN_TEST(load_staging_runtime_error_fails_closed);
    RUN_TEST(reload_success_commits_version_hash_and_preserved_state);
    RUN_TEST(reload_syntax_error_keeps_old_version_serving);
    RUN_TEST(reload_staging_runtime_error_keeps_old_version_serving);
    RUN_TEST(reload_staging_error_partial_state_writes_are_not_rolled_back);
    RUN_TEST(reload_unload_hook_error_keeps_old_version_serving);
    RUN_TEST(reload_unknown_module_is_stale);
    RUN_TEST(reload_oversize_overload_leaves_report_populated);
    RUN_TEST(reload_report_null_is_allowed);
    RUN_TEST(reload_invalid_args_write_zeroed_report);
    RUN_TEST(reload_error_string_truncated_to_report_bounds);
    RUN_TEST(module_apis_reject_non_owner_threads);
    RUN_TEST(oom_injection_on_load_and_reload_is_bounded);
    RUN_TEST(oom_failed_reload_commit_releases_staged_env);
    RUN_TEST(staging_budget_trip_on_load_is_bounded);
    RUN_TEST(staging_budget_trip_on_reload_keeps_old_version_serving);
    RUN_TEST(staging_within_budget_runs_normally);
    RUN_TEST(on_unload_budget_trip_vetoes_reload_bounded);
    RUN_TEST(staging_budget_trip_is_uncatchable_by_script_pcall);
    RUN_TEST(host_writes_module_globals_and_existing_table_fields);
    RUN_TEST(module_path_value_reads_nested_values_raw);
    RUN_TEST(module_number_writes_and_paths_use_reference_float_representation);
    RUN_TEST(module_path_value_enforces_admission_and_oom);
TEST_MAIN_END()
