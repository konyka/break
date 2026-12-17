# Lua Thread Table Iteration Termination Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Match CryENGINE's current-table early iteration termination for thread values while preserving valid prefixes and all unrelated failure behavior.

**Architecture:** Add one `LUA_TTHREAD` branch that pops the value and its current iteration key, then returns OK from the current traversal. The existing scratch commit publishes the prefix; nested parent traversal resumes with the existing pop discipline.

**Tech Stack:** C11, Lua 5.4, BreakLuaTable, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-lua-thread-table-iteration-design.md`.
- Only `LUA_TTHREAD` becomes normal early termination. Arbitrary full userdata, invalid keys, stale handles, capacity/OOM/budget/Lua errors and scalar `BreakLuaValue` thread rejection remain unchanged.
- Preserve the arbitrary-full-userdata `BREAK_LUA_FAILED`, marker preservation and empty-stack assertions verbatim.
- No coroutine/thread constructor, new public function, protocol, production asset or Snowflake change. Work on authorized `master` with TDD, documentation and independent review before pushing; no PR, new worktree or force-push.

---

### Task 1: Early thread termination with valid prefixes

**Files:**
- Modify: `engine/tests/test_break_lua_table.c`
- Modify: `engine/src/script/break_lua_table.c`
- Modify: `engine/src/script/break_lua_table.h`

**Interfaces:**
- Consumes: test-only `thread_userdata` injection, `break_lua_table_take_children`, existing scratch commit, `named_child` and `break_lua_test_lua_state`.
- Produces: successful top-level/nested thread prefixes and unchanged full-userdata failure atomicity.

- [ ] **Step 1: Change the direct thread test before production code**

In `kEcho`, replace `make_thread_userdata` with:

```c
    "function thread_prefix()\n"
    "    return {[1] = 1, [2] = thread_userdata, [3] = 3, [4] = 4}\n"
    "end\n"
    "function thread_nested()\n"
    "    return {first = 7, child = {[1] = 1, [2] = thread_userdata, [3] = 3}, last = 8}\n"
    "end\n";
```

Rename `table_call_rejects_full_userdata_and_threads_atomically` to `table_call_rejects_full_userdata_and_stops_at_threads` in both its definition and registration. Change its output table to `break_lua_table_create(8u, 1u, 8u)` so the nested root plus four children fits. Add `u32 node = 0u;` and `u32 child = 0u;` declarations. Keep all assertions through the full-userdata `FAILED`, marker and empty-stack checks unchanged, then replace the old `make_thread_userdata` block with:

```c
    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "thread_prefix",
                                           input, output), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 3u);
    ASSERT_EQ(break_lua_table_node(output, break_lua_table_root(output), &info),
              BREAK_LUA_OK);
    node = info.first_child;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 3);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 3.0, 0.0);
    node = info.next_sibling;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 1);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 1.0, 0.0);
    ASSERT_EQ(info.next_sibling, BREAK_LUA_TABLE_NONE);
    ASSERT_EQ(lua_gettop(L), 0);

    ASSERT_EQ(break_lua_runtime_call_table(rt, "tables", "thread_nested",
                                           input, output), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_table_count(output), 6u);
    node = named_child(output, break_lua_table_root(output), "first");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 7.0, 0.0);
    child = named_child(output, break_lua_table_root(output), "child");
    ASSERT_TRUE(child != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, child, &info), BREAK_LUA_OK);
    node = info.first_child;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 3);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 3.0, 0.0);
    node = info.next_sibling;
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_TRUE(info.key_is_integer);
    ASSERT_EQ(info.integer_key, 1);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 1.0, 0.0);
    ASSERT_EQ(info.next_sibling, BREAK_LUA_TABLE_NONE);
    node = named_child(output, break_lua_table_root(output), "last");
    ASSERT_TRUE(node != UINT32_MAX);
    ASSERT_EQ(break_lua_table_node(output, node, &info), BREAK_LUA_OK);
    ASSERT_EQ(info.value.type, BREAK_LUA_TABLE_NUMBER);
    ASSERT_FLOAT_EQ(info.value.as.n, 8.0, 0.0);
    ASSERT_EQ(lua_gettop(L), 0);
```

- [ ] **Step 2: Verify behavioral RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_table && \
  ./build-predict/test_break_lua_table
```

Expected: compilation/link succeeds; `thread_prefix` returns `BREAK_LUA_FAILED` instead of the required OK, so exactly the renamed test fails. Result **10 passed, 1 failed, 11 total**.

- [ ] **Step 3: Implement only the thread branch**

In `break_lua_table_take_children`, immediately before the `default` branch add:

```c
        case LUA_TTHREAD:
            lua_pop(L, 2);
            return BREAK_LUA_OK;
```

Do not alter the `default`, full-userdata, key-validation, overflow, pinning or rollback paths. Insert immediately before the public `break_lua_runtime_call_table` comment's closing `*/`:

```c
 * A thread ends only the current table's iteration and commits its valid
 * prefix; later siblings in that table are skipped, while a parent table
 * continues normally. This is successful early termination, not an error.
```

- [ ] **Step 4: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_lua_table test_break_lua_value test_break_lua_module
./build-predict/test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_module
```

Expected: table **11/11**, value **34/34**, module **28/28**. Commit with `lua: stop table iteration at threads`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/lua_runtime.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: dedicated thread early termination and direct top-level/nested evidence.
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

Require table **11/11**, value **34/34**, module **28/28**, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Document `MoveNext`/`EndIteration` evidence, successful prefix replacement, nested-parent continuation, empty-stack behavior, scalar rejection, unchanged arbitrary-full-userdata failure and other rollback paths. Remove blanket statements that table calls reject thread without distinguishing scalar conversion. Commit with `docs: record Lua thread table iteration`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of early termination, nested stack behavior, successful-prefix ownership and unchanged failure paths. Fix Critical/Important findings through failing tests before pushing.

Actual result: the original implementation produced **10 passed/1 failed**; the one-pop branch also failed nested traversal with `invalid key to 'next'`, and the corrected two-pop implementation reached table **11/11**, value **34/34**, module **28/28**. The raw post-thread witness and continuation mutation distinguish early termination from skip-and-continue. The full build succeeded; CTest completed **684 tests with 0 failures and 4 configuration skips in 226.70 seconds**, followed by **3/3** final contracts in 47.78 seconds. Whole-slice reviewer `agent-872` returned **Ready to merge: Yes** with no Critical/Important/Minor findings.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
