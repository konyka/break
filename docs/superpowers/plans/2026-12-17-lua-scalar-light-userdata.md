# Lua Scalar Light Userdata Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Preserve an opaque lightuserdata pointer through scalar `break_lua_runtime_call`, matching Cry's `ANY_THANDLE` representation without adding ownership or pointer capabilities.

**Architecture:** Append one scalar enum and `void *` union member. Push with `lua_pushlightuserdata` and extract with `lua_touserdata`; no allocation or registry.

**Tech Stack:** C11, Lua 5.4, BreakLuaValue, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-lua-scalar-light-userdata-design.md`.
- Append `BREAK_LUA_VALUE_LIGHTUSERDATA` after `BREAK_LUA_VALUE_HOST_HANDLE`; preserve existing enum values and Actor-handle behavior.
- Preserve exact pointer identity without dereferencing, ownership, registry or script constructor. Hosts supply only non-sensitive values and own pointee lifetimes.
- Arbitrary full userdata and threads remain scalar failures. Table-specific references, canonical f32 values, thread early termination and existing rollback behavior remain unchanged.
- Work on authorized `master` with TDD, documentation and independent review before pushing; no PR, new worktree or force-push.

---

### Task 1: Scalar lightuserdata representation

**Files:**
- Modify: `engine/src/script/break_lua.h`
- Modify: `engine/src/script/break_lua_value.c`
- Test: `engine/tests/test_break_lua_value.c`

**Interfaces:**
- Consumes: `BreakLuaValue.as`, `break_lua_push_value`, `break_lua_take_value`, real scalar `echo` and `assert_stack_balanced`.
- Produces: `BREAK_LUA_VALUE_LIGHTUSERDATA` with exact pointer identity.

- [ ] **Step 1: Add the failing scalar round-trip test**

Add and register after `call_round_trips_mixed_args_and_returns`:

```c
TEST(call_round_trips_light_userdata)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaValue arg;
    BreakLuaValue ret;
    int token = 0;
    ASSERT_NOT_NULL(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "e", kChunkEcho,
                                            chunk_len(kChunkEcho)), BREAK_LUA_OK);
    memset(&arg, 0, sizeof(arg));
    memset(&ret, 0, sizeof(ret));
    arg.type = BREAK_LUA_VALUE_LIGHTUSERDATA;
    arg.as.light_userdata = &token;
    ASSERT_EQ(break_lua_runtime_call(rt, "e", "echo", &arg, 1u, &ret, 1u),
              BREAK_LUA_OK);
    ASSERT_EQ(ret.type, BREAK_LUA_VALUE_LIGHTUSERDATA);
    ASSERT_TRUE(ret.as.light_userdata == &token);
    assert_stack_balanced(rt);
    break_lua_runtime_destroy(rt);
}
```

- [ ] **Step 2: Verify compilation RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_value
```

Expected failure: `BREAK_LUA_VALUE_LIGHTUSERDATA` and `as.light_userdata` do not exist.

- [ ] **Step 3: Implement scalar push/take conversion**

Append the enum after `BREAK_LUA_VALUE_HOST_HANDLE` and add `void *light_userdata` to the union. Document non-owning opaque identity, trusted-host non-sensitive values, comparison/address stringification and host lifetime responsibility.

In `break_lua_push_value`:

```c
    case BREAK_LUA_VALUE_LIGHTUSERDATA:
        lua_pushlightuserdata(L, value->as.light_userdata);
        return BREAK_LUA_OK;
```

In `break_lua_take_value`, before `LUA_TUSERDATA`:

```c
    case LUA_TLIGHTUSERDATA:
        out->type = BREAK_LUA_VALUE_LIGHTUSERDATA;
        out->as.light_userdata = lua_touserdata(L, idx);
        return BREAK_LUA_OK;
```

Do not route through the full-userdata registry or alter host handles, scalar numbers, arbitrary full userdata/thread rejection, table references or budget sentinel behavior.

- [ ] **Step 4: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module
./build-predict/test_break_lua_value
./build-predict/test_break_lua_table
./build-predict/test_break_lua_module
```

Expected: value **35/35**, table **13/13**, module **28/28**. Commit with `lua: preserve scalar light userdata`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/lua_runtime.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: scalar pointer-preserving implementation and direct echo evidence.
- Produces: documented semantics, independent review and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan focused verification**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_value
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_table
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_module
```

Require value **35/35**, table **13/13**, module **28/28**, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Document `ANY_THANDLE` mapping, exact pointer identity, enum append, non-owning lifetime, trusted-host address visibility, builder/push/extraction symmetry, scalar-vs-table boundaries and unchanged full-userdata/thread rejection. Commit with `docs: record Lua scalar light userdata`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of pointer identity/lifetime, enum compatibility, scalar-vs-table boundaries and unchanged failure paths. Fix Critical/Important findings through failing tests before pushing.

Actual result: ordinary and Snowflake+ASan+UBSan runs reached value **35/35**, table **13/13**, module **28/28** (**76/76**) and editor **39/39**, with no sanitizer/leak diagnostics. The editor result switch groups the new enum with HOST_HANDLE and emits the existing bounded not-representable line without formatting an address. The full build succeeded; CTest completed **684 tests with 0 failures and 4 configuration skips in 216.46 seconds**, followed by **3/3** final contracts in 48.85 seconds. Whole-slice reviewer `agent-884` returned **Ready to merge: Yes** with no Critical/Important findings; its only Minor stale test comment was corrected without changing the assertion.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
