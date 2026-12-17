# Lua Table Number Float Representation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make every bounded-table NUMBER the exact widening of the float used by CryENGINE `ScriptAnyValue`, in both host-builder and Lua-result directions.

**Architecture:** Keep `BreakLuaTableValue.as.n` and internal node storage as f64. Canonicalize with `(f64)(f32)n` only when storing builder input and extracted Lua output; all other table, scalar and module behavior stays unchanged.

**Tech Stack:** C11, Lua 5.4, BreakLuaTable, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-lua-table-number-float-design.md`.
- Preserve public field types, layouts, signatures and enum values. Only canonicalize NUMBER storage at builder insertion and Lua-result extraction.
- Use exact hand-derived expectations: `16777217.0 -> 16777216.0`, `0.1 -> 0.100000001490116119384765625`, `-16777219.0 -> -16777220.0`.
- Do not change scalar `BreakLuaValue`, `BreakLuaPathValue`, module number APIs, table keys, other value types, protocols, production assets or Snowflake.
- Work on authorized `master` with TDD, documentation and independent review before pushing. Do not create a PR, new worktree or force-push.

---

### Task 1: Canonical table NUMBER representation

**Files:**
- Modify: `engine/tests/test_break_lua_table.c`
- Modify: `engine/src/script/break_lua_table.c`
- Modify: `engine/src/script/break_lua_table.h`

**Interfaces:**
- Consumes: `BreakLuaTableValue.as.n`, `number_value`, `named_child`, `break_lua_table_add`, `break_lua_table_node`, `break_lua_runtime_call_table` and `break_lua_test_lua_state`.
- Produces: builder and returned-table NUMBER nodes whose f64 value is exactly `(f64)(f32)n`; no new public function or type.

- [ ] **Step 1: Add the failing builder and Lua-result tests**

Add this module fixture near `kEcho`:

```c
static const char kNumbers[] =
    "function values()\n"
    "    return {large = 16777217, fraction = 0.1, negative = -16777219}\n"
    "end\n";
```

Add `table_builder_stores_reference_float_numbers` after `table_builder_enforces_depth_node_and_string_bounds_atomically`:

```c
TEST(table_builder_stores_reference_float_numbers)
{
    BreakLuaTable *table = break_lua_table_create(3u, 1u, 8u);
    BreakLuaTableValue value = number_value(16777217.0);
    BreakLuaTableNodeInfo info;
    u32 large = 0u;
    u32 fraction = 0u;
    ASSERT_NOT_NULL(table);
    ASSERT_EQ(break_lua_table_add(table, break_lua_table_root(table),
                                  "large", 5u, &value, &large), BREAK_LUA_OK);
    value = number_value(0.1);
    ASSERT_EQ(break_lua_table_add(table, break_lua_table_root(table),
                                  "fraction", 8u, &value, &fraction), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_node(table, large, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_EQ(info.value.as.n, 16777216.0);
    ASSERT_EQ(break_lua_table_node(table, fraction, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_EQ(info.value.as.n, 0.100000001490116119384765625);
    break_lua_table_destroy(table);
}
```

Add `table_call_returns_reference_float_numbers` after `table_call_round_trips_nested_values_keys_and_host_handle`:

```c
TEST(table_call_returns_reference_float_numbers)
{
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(4u, 1u, 8u);
    BreakLuaTableNodeInfo info;
    u32 node;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "numbers", kNumbers,
                                            strlen(kNumbers)), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "numbers", "values", input, output),
              BREAK_LUA_OK);
    node = named_child(output, break_lua_table_root(output), "large");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_EQ(info.value.as.n, 16777216.0);
    node = named_child(output, break_lua_table_root(output), "fraction");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.as.n, 0.100000001490116119384765625);
    node = named_child(output, break_lua_table_root(output), "negative");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.as.n, -16777220.0);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}
```

Register the builder test immediately after the existing builder-bounds test and the call test immediately after the existing nested round-trip test. Keep the exact double literals; do not compute expected values with the production cast.

- [ ] **Step 2: Verify behavioral RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_table && \
  ./build-predict/test_break_lua_table
```

Expected: compilation/link succeeds; exactly the two new tests FAIL because the builder and Lua result still contain unrounded doubles. The existing nine tests remain green: **9 passed, 2 failed, 11 total**.

- [ ] **Step 3: Implement the two storage conversions**

In `break_lua_table_add_node`, replace only the NUMBER assignment:

```c
case BREAK_LUA_TABLE_NUMBER:
    node->as.n = (f64)(f32)value->as.n;
    break;
```

In `break_lua_table_take_children`, replace only the NUMBER extraction assignment:

```c
case LUA_TNUMBER:
    value.type = BREAK_LUA_TABLE_NUMBER;
    value.as.n = (f64)(f32)lua_tonumber(L, -1);
    break;
```

Document the union member in `break_lua_table.h` without changing its type:

```c
        /* NUMBER is a canonical f32 value widened into this f64 member on
         * builder input and Lua-result extraction. */
        f64 n;
```

Do not alter `break_lua_table_push_node`, scalar `break_lua_push_value` or scalar `break_lua_take_value`.

- [ ] **Step 4: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_lua_table test_break_lua_value test_break_lua_module
./build-predict/test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_module
```

Expected: table **11/11**, value **34/34**, module **28/28**. Commit with `lua: match table numbers to Cry float`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/lua_runtime.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: the two canonical storage conversions and direct test evidence from Task 1.
- Produces: current public documentation, independent review and pushed `master`.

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

Require table **11/11**, value **34/34**, module **28/28**, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Replace the old statement that table numbers retain extra double precision. Record both conversion points, exact f32-to-f64 representation, unchanged public field and scalar f64 distinction, direct literals, RED/GREEN evidence and the remaining full-userdata/traversal boundaries. Do not imply that module path queries, scalar calls, production assets or Snowflake changed. Commit with `docs: record Lua table float numbers`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of both conversion directions, exact expected values, unchanged scalar behavior, failure atomicity and scope. Fix Critical/Important findings through failing tests before pushing.

Actual result: the full build succeeded. The first full CTest run had one failure in `test_core_app_network_remote_input_revive` (server=0, client=1, five requests pending at exit); its isolated rerun passed, and production source has no `break_lua_runtime_call_table` caller. A fresh full `-j16` run then completed **684 tests with 0 failures and 4 configuration skips in 202.90 seconds**, followed by **3/3** final contracts in 48.35 seconds. The timing-sensitive loopback is not declared fixed by this unrelated slice. Whole-slice reviewer `agent-860` returned **Ready to merge: Yes** with no Critical/Important/Minor findings.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
