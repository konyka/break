# Lua Full Userdata Table References Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Preserve arbitrary full userdata as bounded, caller-owned registry references with identity round-trip, stale rejection and failure rollback, matching Cry's attached-object representation without exposing raw pointers.

**Architecture:** Append a USERDATA table type and separate 16-slot registry-reference table. Returned arbitrary full userdata is pinned with `luaL_ref`; arguments resolve used slots to the original object. Valid host handles remain on their existing path.

**Tech Stack:** C11, Lua 5.4, BreakLuaTable, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-lua-full-userdata-table-design.md`.
- Append `BREAK_LUA_TABLE_USERDATA` after LIGHTUSERDATA and use `BREAK_LUA_MAX_USERDATA_REFS = 16u`, independent of function and Actor-handle slots.
- Arbitrary full userdata must never be stored as a raw pointer or downgraded to an Actor handle. Host-metatable stale identities still fail.
- Preserve scalar rejection, thread early termination, canonical f32 values, lightuserdata, existing failure rollback and empty stacks. No script constructor, new metatable, public `lua_State`, protocol, asset or Snowflake change.
- Work on authorized `master` with TDD, documentation and independent review before pushing; no PR, new worktree or force-push.

---

### Task 1: USERDATA reference representation and lifecycle

**Files:**
- Modify: `engine/src/script/break_lua.h`
- Modify: `engine/src/script/break_lua_internal.h`
- Modify: `engine/src/script/break_lua_table.h`
- Modify: `engine/src/script/break_lua_table.c`
- Modify: `engine/src/script/break_lua_module.c`
- Modify: `engine/src/script/break_lua_test_hooks.h`
- Test: `engine/tests/test_break_lua_table.c`

**Interfaces:**
- Consumes: `luaL_ref`/`luaL_unref`, `BreakLuaFnRefOpCtx`, existing scratch commit/rollback and test-only environment injection.
- Produces: `BREAK_LUA_TABLE_USERDATA`, `u32 userdata_ref`, `break_lua_runtime_unref_userdata` and test-only `break_lua_test_userdata_ref_count`.

- [ ] **Step 1: Change the direct full-userdata test before production code**

Add to `kEcho`:

```c
    "function same(value)\n"
    "    return {same = value.a == value.b}\n"
    "end\n";
```

Rename `table_call_rejects_full_userdata_and_stops_at_threads` to `table_call_preserves_full_userdata_and_stops_at_threads`. Replace its full-userdata `BREAK_LUA_FAILED` block with:

```c
    u32 full_ref;
    BreakLuaTableValue value;
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "make_full_userdata",
                                           input, output), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 2u);
    u32 node = named_child(output, break_lua_table_root(output), "v");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_USERDATA);
    full_ref = info.value.as.userdata_ref;
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 1u);

    break_lua_table_clear(input);
    memset(&value, 0, sizeof(value));
    value.type = BREAK_LUA_TABLE_USERDATA;
    value.as.userdata_ref = full_ref;
    ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input),
                                  "a", 1u, &value, &node), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input),
                                  "b", 1u, &value, &node), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "same", input, output),
              BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "same");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_BOOL);
    ASSERT_TRUE(info.value.as.b);
    ASSERT_EQ(break_lua_runtime_unref_userdata(rt, full_ref), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
    ASSERT_EQ(break_lua_runtime_unref_userdata(rt, full_ref), BREAK_LUA_INVALID);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "echo", input, output),
              BREAK_LUA_INVALID);
    node = named_child(output, break_lua_table_root(output), "same");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_BOOL);
    ASSERT_TRUE(info.value.as.b);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_table_clear(input);
```

Remove the now-unused marker setup and add `node` as a declaration at function scope instead of the snippet's local declaration. Keep every top-level/nested thread assertion unchanged after the final `break_lua_table_clear(input)`.

- [ ] **Step 2: Verify compile RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_table
```

Expected failure: `BREAK_LUA_TABLE_USERDATA`, `as.userdata_ref`, `break_lua_runtime_unref_userdata` and `break_lua_test_userdata_ref_count` do not exist.

- [ ] **Step 3: Implement the independent reference table and table conversions**

Public API:
- Add `#define BREAK_LUA_MAX_USERDATA_REFS 16u` beside `BREAK_LUA_MAX_FN_REFS` and declare `BreakLuaError break_lua_runtime_unref_userdata(BreakLuaRuntime *runtime, u32 ref);` beside `break_lua_runtime_unref_function`.
- Append `BREAK_LUA_TABLE_USERDATA` after LIGHTUSERDATA, with `u32 userdata_ref` in public/internal unions. Update the builder upper bound to that enum.
- Add `int user_refs[BREAK_LUA_MAX_USERDATA_REFS]` and `bool user_ref_used[BREAK_LUA_MAX_USERDATA_REFS]` to `BreakLuaRuntime`, plus separate `userdata_pinned`/`userdata_pinned_count` to `BreakLuaTableOpCtx`.

Implement `break_lua_runtime_unref_userdata` in `break_lua_module.c` using the existing `BREAK_LUA_OP_UNREF_FN` and `BreakLuaFnRefOpCtx`:

```c
BreakLuaError break_lua_runtime_unref_userdata(BreakLuaRuntime *runtime, u32 ref)
{
    BreakLuaFnRefOpCtx ctx;
    BreakLuaError owner = break_lua_runtime_check_owner(runtime);
    BreakLuaError err;
    if (owner != BREAK_LUA_OK) return owner;
    if (ref >= BREAK_LUA_MAX_USERDATA_REFS || !runtime->user_ref_used[ref]) {
        return BREAK_LUA_INVALID;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.hdr.op = BREAK_LUA_OP_UNREF_FN;
    ctx.lua_ref = runtime->user_refs[ref];
    err = break_lua_op_run(runtime, &ctx.hdr);
    if (err == BREAK_LUA_OK) {
        runtime->user_ref_used[ref] = false;
        runtime->user_refs[ref] = LUA_NOREF;
    }
    return err;
}
```

Add a table pin helper mirroring the function-ref allocation pattern but using `user_refs`, `user_ref_used`, `BREAK_LUA_MAX_USERDATA_REFS` and `ctx->userdata_pinned`:

```c
static BreakLuaError break_lua_table_pin_userdata(lua_State *L,
                                                   BreakLuaTableOpCtx *ctx,
                                                   u32 *out_ref)
{
    BreakLuaRuntime *runtime = *(BreakLuaRuntime **)lua_getextraspace(L);
    u32 slot;
    for (slot = 0u; slot < BREAK_LUA_MAX_USERDATA_REFS; ++slot) {
        if (!runtime->user_ref_used[slot]) break;
    }
    if (slot == BREAK_LUA_MAX_USERDATA_REFS) return BREAK_LUA_OVERLOAD;
    lua_pushvalue(L, -1);
    runtime->user_refs[slot] = luaL_ref(L, LUA_REGISTRYINDEX);
    runtime->user_ref_used[slot] = true;
    ctx->userdata_pinned[ctx->userdata_pinned_count++] = slot;
    *out_ref = slot;
    return BREAK_LUA_OK;
}
```

In `break_lua_table_take_children`, keep valid host handles on their existing branch. For arbitrary full userdata, propagate every error other than `BREAK_LUA_FAILED` (including stale host identities); otherwise pin with the helper and tag `BREAK_LUA_TABLE_USERDATA`. In `break_lua_table_push_node`, resolve a used `userdata_ref` with `lua_rawgeti` and return `BREAK_LUA_INVALID` for a released/out-of-range ref. Copy `userdata_ref` in add/node accessors.

On failed calls, release `ctx->userdata_pinned` with the same `BREAK_LUA_OP_UNREF_FN`, mark those slots free and set `LUA_NOREF`, while retaining existing output restoration and function-ref cleanup.

Add the test-only counter in `break_lua_table.c` under `BREAK_LUA_TESTING` and declaration in `break_lua_test_hooks.h`:

```c
u32 break_lua_test_userdata_ref_count(BreakLuaRuntime *runtime)
{
    u32 count = 0u;
    if (!runtime) return 0u;
    for (u32 i = 0u; i < BREAK_LUA_MAX_USERDATA_REFS; ++i) {
        if (runtime->user_ref_used[i]) ++count;
    }
    return count;
}
```

- [ ] **Step 4: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_lua_table test_break_lua_value test_break_lua_module
./build-predict/test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_module
```

Expected: table **12/12**, value **34/34**, module **28/28**. Commit with `lua: preserve full userdata table refs`.

### Task 2: Capacity/OOM rollback, documentation and delivery

**Files:**
- Test: `engine/tests/test_break_lua_table.c`
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/lua_runtime.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: independent reference slots and `break_lua_test_userdata_ref_count`.
- Produces: direct capacity/OOM rollback evidence, current documentation, independent review and pushed `master`.

- [ ] **Step 1: Add capacity and allocation-failure regression**

Inject `u0` through `u16` with distinct `lua_newuserdatauv` objects and add to `kEcho`:

```c
    "function many_userdata()\n"
    "    return {u0=u0,u1=u1,u2=u2,u3=u3,u4=u4,u5=u5,u6=u6,u7=u7,\n"
    "            u8=u8,u9=u9,u10=u10,u11=u11,u12=u12,u13=u13,u14=u14,u15=u15,\n"
    "            u16=u16}\n"
    "end\n";
```

Add and register this complete test:

```c
TEST(table_full_userdata_ref_capacity_and_oom_roll_back)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(32u, 1u, 8u);
    BreakLuaTableValue marker = number_value(99.0);
    BreakLuaTableNodeInfo info;
    u32 marker_id = 0u;
    u32 node;
    u32 full_ref;
    lua_State *L;
    u64 budget;
    bool saw_oom = false;
    bool saw_ok = false;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "marker", 6u, &marker, &marker_id), BREAK_LUA_OK);
    L = (lua_State *)break_lua_test_lua_state(rt);
    lua_rawgeti(L, LUA_REGISTRYINDEX, rt->modules[0].env_ref);
    for (u32 i = 0u; i <= 16u; ++i) {
        char name[4];
        ASSERT_TRUE(snprintf(name, sizeof(name), "u%u", i) > 0);
        lua_pushstring(L, name);
        lua_newuserdatauv(L, 0u, 0u);
        lua_settable(L, -3);
    }
    lua_pop(L, 1);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "many_userdata",
                                           input, output), BREAK_LUA_OVERLOAD);
    ASSERT_EQ(break_lua_table_count(output), 2u);
    ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
    ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
    ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
    ASSERT_EQ(lua_gettop(L), 0);

    for (budget = 0u; budget < 64u && !saw_ok; ++budget) {
        BreakLuaError err;
        break_lua_test_set_alloc_budget(budget);
        err = break_lua_runtime_call_table(rt, "tables", "make_full_userdata",
                                           input, output);
        break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
        if (err == BREAK_LUA_OK) {
            saw_ok = true;
            node = named_child(output, break_lua_table_root(output), "v");
            ASSERT_TRUE(node != UINT32_MAX);
            ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
            ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_USERDATA);
            full_ref = info.value.as.userdata_ref;
            ASSERT_EQ(break_lua_runtime_unref_userdata(rt, full_ref), BREAK_LUA_OK);
            ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
            break;
        }
        ASSERT_EQ(err, BREAK_LUA_OOM);
        saw_oom = true;
        ASSERT_EQ(break_lua_table_count(output), 2u);
        ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
        ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
        ASSERT_EQ(break_lua_test_userdata_ref_count(rt), 0u);
        ASSERT_EQ(lua_gettop(L), 0);
    }
    ASSERT_TRUE(saw_oom);
    ASSERT_TRUE(saw_ok);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}
```

Register it after `table_call_preserves_full_userdata_and_stops_at_threads`. Run ordinary table/value/module, requiring **13/13**, **34/34**, **28/28**. Commit with `test: cover full userdata ref rollback`.

- [ ] **Step 2: Run sanitizer and production-symbol verification**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_lua_table test_break_lua_value test_break_lua_module
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_table
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_value
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_module
! nm -g build-predict/libbreak_lua.a | grep -q break_lua_test_userdata_ref_count
```

Require table **13/13**, value **34/34**, module **28/28**, no sanitizer/leak diagnostics and no production test-hook symbol.

- [ ] **Step 3: Synchronize documentation**

Document reference-backed identity/lifetime, separate slots, valid vs stale host handles, release/stale behavior, capacity/OOM rollback, successful-prefix ownership, test-hook isolation and scalar rejection. Do not claim all `IScriptTable` methods or script constructors. Commit with `docs: record Lua full userdata table refs`.

- [ ] **Step 4: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of identity/lifetime, stale-host handling, slot reuse, rollback, GC safety and test-hook isolation. Fix Critical/Important findings through failing tests before pushing.

Actual result: ordinary and Snowflake+ASan+UBSan runs reached table **13/13**, value **34/34**, module **28/28** (**75/75**), with no sanitizer/leak diagnostics and correct production/test symbol isolation. The full build succeeded; CTest completed **684 tests with 0 failures and 4 configuration skips in 231.72 seconds**, followed by **3/3** final contracts in 49.17 seconds. Whole-slice reviewer `agent-880` found no implementation issues; the only Minor arithmetic error in the external evidence ledger was corrected from 74/74 to **75/75** and confirmed ADDRESSED, with a final **Ready to merge: Yes** verdict.

- [ ] **Step 5: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
