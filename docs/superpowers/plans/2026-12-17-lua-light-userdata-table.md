# Lua Light Userdata Table Binding Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Preserve opaque lightuserdata pointers through the bounded table builder, Lua call and returned-table extraction, matching the reference representation without adding pointer capabilities.

**Architecture:** Append one table-value enum and union pointer. Existing host handles and function references remain separate. Push with `lua_pushlightuserdata` and extract with `lua_touserdata`; never dereference or own the pointee.

**Tech Stack:** C11, Lua, BreakLuaTable, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-lua-light-userdata-table-design.md`.
- Append `BREAK_LUA_TABLE_LIGHTUSERDATA` after `BREAK_LUA_TABLE_FUNCTION`; do not renumber existing types or reuse `BreakLuaHostHandle`.
- Preserve exact pointer identity without dereferencing, ownership, a registry or a script constructor. Trusted-host injection permits Lua comparison and address stringification; address-sensitive values are forbidden and the host owns all pointee lifetimes. Arbitrary full userdata and coroutine/thread rejection stay unchanged.
- Do not change scalar `BreakLuaValue`, protocols or production assets. Work on authorized `master` with TDD, documentation and independent review before pushing.

---

### Task 1: Lightuserdata table representation

**Files:**
- Modify: `engine/src/script/break_lua_table.h`
- Modify: `engine/src/script/break_lua_table.c`
- Modify: `engine/src/script/break_lua.h`
- Test: `engine/tests/test_break_lua_table.c`

**Interfaces:**
- Consumes: existing `BreakLuaTableValue.as`, `break_lua_table_add_node`, `break_lua_table_node`, `break_lua_table_push_node`, `break_lua_table_take_children` and the real `echo` module.
- Produces: `BREAK_LUA_TABLE_LIGHTUSERDATA` with `void *light_userdata` preserved exactly.

- [ ] **Step 1: Add the failing round-trip test**

Add `table_call_round_trips_light_userdata` and register it after `table_call_round_trips_nested_values_keys_and_host_handle`:

```c
BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
BreakLuaTable *input = break_lua_table_create(4u, 1u, 8u);
BreakLuaTable *output = break_lua_table_create(4u, 1u, 8u);
int token = 0;
BreakLuaTableValue value;
BreakLuaTableNodeInfo info;
u32 node = 0u;
ASSERT_NOT_NULL(rt);
ASSERT_NOT_NULL(input);
ASSERT_NOT_NULL(output);
ASSERT_EQ(break_lua_runtime_load_module(rt, "tables", kEcho, strlen(kEcho)), BREAK_LUA_OK);
memset(&value, 0, sizeof(value));
value.type = BREAK_LUA_TABLE_LIGHTUSERDATA;
value.as.light_userdata = &token;
ASSERT_EQ(break_lua_table_add(input, break_lua_table_root(input),
                              "opaque", 6u, &value, &node), BREAK_LUA_OK);
ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "echo", input, output), BREAK_LUA_OK);
node = named_child(output, break_lua_table_root(output), "opaque");
ASSERT_TRUE(node != UINT32_MAX);
ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_LIGHTUSERDATA);
ASSERT_TRUE(info.value.as.light_userdata == &token);
ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
break_lua_table_destroy(output);
break_lua_table_destroy(input);
break_lua_runtime_destroy(rt);
```

Do not add a release call for the pointer: it remains host-owned.

- [ ] **Step 2: Verify compilation RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_table
```

Expected failure: `BREAK_LUA_TABLE_LIGHTUSERDATA` and `as.light_userdata` do not exist.

- [ ] **Step 3: Implement the pointer representation**

Append the enum after `BREAK_LUA_TABLE_FUNCTION` and `void *light_userdata` to the union. Document non-owning opaque identity. Update the builder's upper-type validation to permit the new last enum, then copy it in `break_lua_table_add_node` and `break_lua_table_node` exactly like the existing handle case.

Add to `break_lua_table_push_node`:

```c
case BREAK_LUA_TABLE_LIGHTUSERDATA:
    lua_pushlightuserdata(L, source->as.light_userdata);
    break;
```

Add to `break_lua_table_take_children`:

```c
case LUA_TLIGHTUSERDATA:
    value.type = BREAK_LUA_TABLE_LIGHTUSERDATA;
    value.as.light_userdata = lua_touserdata(L, -1);
    break;
```

Do not route this through `break_lua_take_value`, whose full-userdata host-handle checks do not apply. Update the scalar model comment in `break_lua.h` to distinguish that scalar restriction from bounded-table lightuserdata preservation.

- [ ] **Step 4: Run GREEN and related regressions**

```bash
./build-predict/test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_module
```

Expected: table **9/9**, value **34/34**, module **28/28**, including unchanged full-userdata and failure-atomicity behavior. Commit with `lua: preserve lightuserdata in tables`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: pointer-preserving implementation and direct table evidence.
- Produces: documented semantics, independent review and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan focused verification**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_lua_table test_break_lua_value test_break_lua_module
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_table
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_value
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_lua_module
```

Require table **9/9**, value **34/34**, module **28/28**, with no sanitizer/leak diagnostics. The direct rejection test injects arbitrary full userdata and a thread through the test-only module environment and requires `FAILED`, preserved marker output and an empty Lua stack. The lightuserdata inspection verifies `type(value) == "userdata"` and address visibility through `tostring`; its output string budget must accommodate Lua's `userdata: %p` representation.

- [ ] **Step 2: Synchronize documentation**

Document the reference `ANY_THANDLE` mapping, exact pointer identity, enum append, non-owning lifetime, builder/extraction symmetry, full-userdata and thread boundaries, and absence of any script pointer constructor. Update all four documents. Commit with `docs: record Lua light userdata tables`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of pointer identity/lifetime, enum compatibility, extraction symmetry and sandbox boundaries. Fix Critical/Important findings through failing tests before pushing.

Actual result: the full build succeeded; CTest completed **684 tests with 0 failures and 4 configuration skips in 200.18 seconds**, and the final contracts passed **3/3**. Reviewer `agent-856` marked the original address-contract and direct-rejection findings ADDRESSED. Its two follow-up Minor findings (blanket sentinel wording and a nonportable `0x` assumption) were fixed in `0d3952ca`; final scoped re-review marked both ADDRESSED with no new breakage or out-of-scope observations.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
