# Lua Fractional Table Number Keys Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Match CryENGINE's finite fractional number-key truncation while preserving Break's existing integer keys and providing safe failure for non-finite/out-of-range keys.

**Architecture:** Keep the `lua_isinteger` path. For other numeric keys, require finite C `int` range, cast to `i32`, widen to `i64`, and use the existing integer-key node insertion.

**Tech Stack:** C11, Lua 5.4, BreakLuaTable, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-lua-fractional-table-keys-design.md`.
- Accepted non-integer numeric keys must be finite and within `[-2147483648, 2147483647]`; truncate toward zero. Existing Lua integer subtype conversion to i64 is unchanged.
- NaN/Inf and out-of-range keys fail atomically. Other key/value types, thread early termination, canonical f32 values and rollback behavior remain unchanged.
- Work on authorized `master` with TDD, documentation and independent review before pushing; no PR, new worktree or force-push.

---

### Task 1: Bounded fractional number-key conversion

**Files:**
- Modify: `engine/tests/test_break_lua_table.c`
- Modify: `engine/src/script/break_lua_table.c`
- Modify: `engine/src/script/break_lua_table.h`

**Interfaces:**
- Consumes: `lua_type`, `lua_isinteger`, `lua_tonumber`, `BreakLuaTableNodeInfo.integer_key`, `break_lua_table_add_index` and existing scratch commit/rollback.
- Produces: successful finite fractional-key conversion and safe non-finite/out-of-range rejection.

- [ ] **Step 1: Add the failing fractional-key test and fixtures**

In `kBadReturns`, replace `unsupported` with:

```c
    "function fractional()\n"
    "    return {[1.5] = 1, [-1.5] = 2}\n"
    "end\n"
    "function infinite()\n"
    "    return {[1/0] = 1}\n"
    "end\n"
    "function too_large()\n"
    "    return {[1e20] = 1}\n"
    "end\n";
```

Remove the old `break_lua_runtime_call_table(rt, "bad", "unsupported", ...)` failure/marker/stack block from `table_output_limits_and_cycles_preserve_previous_output`.

Add immediately after `named_child`:

```c
static u32 integer_child(const BreakLuaTable *table, u32 parent, i64 wanted)
{
    BreakLuaTableNodeInfo info;
    u32 id;
    if (break_lua_table_node(table, parent, &info) != BREAK_LUA_OK) {
        return UINT32_MAX;
    }
    id = info.first_child;
    while (id != UINT32_MAX) {
        if (break_lua_table_node(table, id, &info) != BREAK_LUA_OK) {
            return UINT32_MAX;
        }
        if (info.key_is_integer && info.integer_key == wanted) {
            return id;
        }
        id = info.next_sibling;
    }
    return UINT32_MAX;
}
```

Add immediately after `table_output_limits_and_cycles_preserve_previous_output`:

```c
TEST(table_call_converts_fractional_number_keys)
{
    static const char *const rejected[] = {"infinite", "too_large"};
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaTable *input = break_lua_table_create(1u, 1u, 1u);
    BreakLuaTable *output = break_lua_table_create(8u, 1u, 8u);
    BreakLuaTableValue marker = number_value(99.0);
    BreakLuaTableNodeInfo info;
    u32 marker_id = 0u;
    u32 node;
    usize i;
    ASSERT_NOT_NULL(rt);
    ASSERT_NOT_NULL(input);
    ASSERT_NOT_NULL(output);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "bad", kBadReturns,
                                            strlen(kBadReturns)), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "marker", 6u, &marker, &marker_id), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", "fractional", input, output),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 3u);
    node = integer_child(output, break_lua_table_root(output), 1);
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 1.0, 0.0);
    node = integer_child(output, break_lua_table_root(output), -1);
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 2.0, 0.0);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);

    break_lua_table_clear(output);
    ASSERT_EQ(break_lua_table_add(output, break_lua_table_root(output),
                                  "marker", 6u, &marker, &marker_id), BREAK_LUA_OK);
    for (i = 0u; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        ASSERT_EQ(break_lua_runtime_call_table(rt, "bad", rejected[i], input, output),
                  BREAK_LUA_FAILED);
        ASSERT_EQ(break_lua_table_count(output), 2u);
        ASSERT_EQ(break_lua_table_node(output, marker_id, &info), BREAK_LUA_OK);
        ASSERT_FLOAT_EQ(info.value.as.n, 99.0, 1e-12);
        ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(rt)), 0);
    }
    break_lua_table_destroy(output);
    break_lua_table_destroy(input);
    break_lua_runtime_destroy(rt);
}
```

Register it immediately after `table_output_limits_and_cycles_preserve_previous_output`.

- [ ] **Step 2: Verify behavioral RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_table && \
  ./build-predict/test_break_lua_table
```

Expected: compilation/link succeeds; `fractional` still returns `BREAK_LUA_FAILED`, so exactly the new test fails. Result **11 passed, 1 failed, 12 total**.

- [ ] **Step 3: Implement bounded numeric-key conversion**

Add `#include <math.h>` to `break_lua_table.c`. Replace the numeric-key condition and its body with:

```c
        } else if (lua_type(L, -2) == LUA_TNUMBER && lua_isinteger(L, -2)) {
            key_is_integer = true;
            integer_key = (i64)lua_tointeger(L, -2);
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
            f64 number = (f64)lua_tonumber(L, -2);
            if (!isfinite(number) || number < -2147483648.0 ||
                number > 2147483647.0) {
                lua_pop(L, 1);
                return BREAK_LUA_FAILED;
            }
            key_is_integer = true;
            integer_key = (i64)(i32)number;
        } else {
```

Do not alter the existing integer-subtype path, non-number failure or value handling. Append before the public call comment's closing `*/`:

```c
 * Finite non-integer numeric keys in C int range are truncated toward zero
 * and widened to i64. NaN, infinity and out-of-range numeric keys fail
 * atomically; existing Lua integer-subtype keys retain their i64 values.
```

- [ ] **Step 4: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_lua_table test_break_lua_value test_break_lua_module
./build-predict/test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_module
```

Expected: table **12/12**, value **34/34**, module **28/28**. Commit with `lua: accept fractional table number keys`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/lua_runtime.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: bounded numeric-key conversion and direct success/rejection evidence.
- Produces: current documentation, independent review and pushed `master`.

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

Require table **12/12**, value **34/34**, module **28/28**, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Document the reference `(int)lua_tonumber` cast, truncation `1.5 -> 1` and `-1.5 -> -1`, unchanged integer subtype conversion, finite C `int` range, non-finite/out-of-range rollback, sibling-order-independent assertions and empty stacks. Do not imply other key types or arbitrary full userdata changed. Commit with `docs: record Lua fractional table keys`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of truncation, range boundaries, sibling-order independence and unchanged rollback. Fix Critical/Important findings through failing tests before pushing.

Actual result: the new fractional-key test first produced **11 passed/1 failed**, then reached table **12/12**, value **34/34**, module **28/28** in ordinary and Snowflake+ASan+UBSan runs without sanitizer/leak diagnostics. Direct follow-up coverage verifies negative infinity and negative out-of-range rejection with the same totals. The full build succeeded; CTest completed **684 tests with 0 failures and 4 configuration skips in 234.32 seconds**, followed by **3/3** final contracts in 49.72 seconds. Whole-slice reviewer `agent-876` returned **Ready to merge: Yes** with no Critical/Important/Minor findings.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
