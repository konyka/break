# Lua Module Path Value Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add bounded, read-only nested value lookup to the Lua module facade so a later core_app Shake entity can inspect `Shake.Properties` and read its numeric fields without script wrappers.

**Architecture:** Extend the existing protected module-operation dispatcher with one raw nested lookup operation. The public API returns a small type-tagged result (`NIL`, `NUMBER`, `TABLE`, or `OTHER`) and never exposes a Lua pointer or invokes a metatable/callback. This plan deliberately stops before changing core_app assets or scene entities; those belong to the later phase in `docs/superpowers/specs/2026-12-16-core-app-shake-entity-design.md`.

**Tech Stack:** C11, the vendored Lua already linked by `break_lua`, CMake/CTest, the existing `test_framework.h` and `break_lua_test` allocation hooks.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-16-core-app-shake-entity-design.md` Phase 1 exactly; do not add core_app scene behavior in this plan.
- Write and observe the new tests fail before adding the public types or implementation. Do not weaken a failing assertion to make it pass.
- Keep all Lua access inside the existing `break_lua_op_run` protected dispatch. Validate caller-owned path data before entering Lua and restore the Lua stack on every return.
- One through sixteen non-empty path components are accepted, each shorter than `BREAK_LUA_MAX_MODULE_NAME_BYTES` including its terminator, matching existing host-write validation. Missing/nil final values return `BREAK_LUA_PATH_NIL`; intermediate non-tables return `BREAK_LUA_INVALID`.
- `BreakLuaPathValue.number` is zero unless the result is `BREAK_LUA_PATH_NUMBER`. Errors reset the result to `NIL` and zero. `break_lua_runtime_check_owner` runs before module/path lookup.
- Do not add dependencies, global mutable state, a parallel entity registry, script wrappers, or new CMake targets. Preserve every existing test and API.
- Run commands from `/home/timeshift/opensource/break`. Use `build-predict` for normal tests and `build-cry-asan` for ASan+UBSan. Restore `BREAK_LUA_TEST_ALLOC_DISABLED` after every allocation-failure check.
- The archive-based contract reads `git archive HEAD`: create the local implementation commit before the full suite, and do not push until verification and independent review pass.

---

### Task 1: Protected nested Lua value lookup

**Files:**
- Modify: `engine/src/script/break_lua.h` near the host numeric write declarations at lines 247–261.
- Modify: `engine/src/script/break_lua_internal.h` near operation ids and `BreakLuaSetNumberOpCtx` at lines 118–161.
- Modify: `engine/src/script/break_lua_module.c` near `break_lua_set_number_impl`, the operation switch, and host numeric writes.
- Test: `engine/tests/test_break_lua_module.c` near `host_writes_module_globals_and_existing_table_fields` and `TEST_MAIN_BEGIN`.

**Interfaces:**
- Consumes: `break_lua_runtime_check_owner`, `break_lua_module_find`, `break_lua_name_len`, `break_lua_op_run`, and the live module environment reference.
- Produces:
  ```c
  typedef enum BreakLuaPathValueType {
      BREAK_LUA_PATH_NIL = 0,
      BREAK_LUA_PATH_NUMBER,
      BREAK_LUA_PATH_TABLE,
      BREAK_LUA_PATH_OTHER
  } BreakLuaPathValueType;

  typedef struct BreakLuaPathValue {
      BreakLuaPathValueType type;
      double number;
  } BreakLuaPathValue;

  BreakLuaError break_lua_runtime_get_module_path_value(
      BreakLuaRuntime *runtime, const char *module_name,
      const char *const path[], usize path_count, BreakLuaPathValue *out_value);
  ```

- [ ] **Step 1: Add two failing tests for values and the error contract**

Add `module_path_value_reads_nested_values_raw` with this fixture and assertions. The `tostring` call proves that script fallback works while the host lookup must remain raw:

```c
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
    ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", not_table, 2u, &value),
              BREAK_LUA_INVALID);
    ASSERT_EQ(value.type, BREAK_LUA_PATH_NIL);
    ASSERT_EQ(value.number, 0.0);
    ASSERT_EQ(lua_gettop(L), 0);
    break_lua_runtime_destroy(rt);
}
```

Add `module_path_value_enforces_admission_and_oom` using the same fixture. Cover every case below explicitly, resetting `value` to `{BREAK_LUA_PATH_OTHER, 99.0}` before each error and asserting it becomes `{BREAK_LUA_PATH_NIL, 0.0}`:

```c
static const char *radius[] = {"Shake", "Properties", "Radius"};
static const char *fresh[] = {"fresh"};
static const char *empty[] = {""};
static const char *null_component[] = {NULL};
const char *deep[17];
char longname[BREAK_LUA_MAX_MODULE_NAME_BYTES + 1u];
static const char *long_component[] = {longname};
memset(longname, 'x', sizeof(longname) - 1u);
longname[sizeof(longname) - 1u] = '\0';

ASSERT_EQ(break_lua_runtime_get_module_path_value(NULL, "mod", radius, 3u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, NULL, radius, 3u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "", radius, 3u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, longname, radius, 3u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", NULL, 3u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", radius, 0u, &value),
          BREAK_LUA_INVALID);
assert_path_error(rt, "mod", deep, 17u, BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", radius, 3u, NULL),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", empty, 1u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", null_component, 1u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", long_component, 1u, &value),
          BREAK_LUA_INVALID);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "ghost", radius, 3u, &value),
          BREAK_LUA_STALE);

break_lua_test_set_alloc_budget(0u);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", fresh, 1u, &value),
          BREAK_LUA_OOM);
ASSERT_EQ(value.type, BREAK_LUA_PATH_NIL);
ASSERT_EQ(value.number, 0.0);
break_lua_test_set_alloc_budget(BREAK_LUA_TEST_ALLOC_DISABLED);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", radius, 3u, &value),
          BREAK_LUA_OK);
ASSERT_EQ(value.type, BREAK_LUA_PATH_NUMBER);
ASSERT_EQ(value.number, 30.0);
ASSERT_EQ(lua_gettop(L), 0);
```

Build the 17-level table used by `deep` in the second test rather than filling the path with null entries. Check every append against the remaining 512-byte chunk capacity, then load the resulting module:

```c
char chunk[512];
usize offset = 0u;
int written = snprintf(chunk, sizeof(chunk), "Shake = {Properties = {Radius = 30.0}}\n");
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
ASSERT_EQ(break_lua_runtime_load_module(rt, "mod", chunk, chunk_len(chunk)), BREAK_LUA_OK);
ASSERT_EQ(break_lua_runtime_get_module_path_value(rt, "mod", deep, 16u, &value),
          BREAK_LUA_OK);
ASSERT_EQ(value.type, BREAK_LUA_PATH_TABLE);
assert_path_error(rt, "mod", deep, 17u, BREAK_LUA_INVALID);
```

Also create a 127-byte field with `break_lua_runtime_set_module_number`, require the same component to read successfully, and retain the 128-byte `long_component` rejection.

The `NULL` and `long_component` cases above check malformed components before any Lua access. The cap-removal and `>=16` mutations below prove that the real 16/17-component fixture protects both sides of the boundary. Extend `module_owner_probe_worker` with `g_owner_path_result` and a `g_owner_path_value` initialized to `OTHER/99`, call the new API with `{"marker"}`, and assert in `module_apis_reject_non_owner_threads` that it returns `BREAK_LUA_REJECTED` and resets the value. The owner check must happen before the module lookup because this worker runs before module `m` is loaded.

Register both new tests before `TEST_MAIN_END()`. The existing suite has 26 tests, so the completed count is 28.

- [ ] **Step 2: Compile the tests and verify RED**

Run:

```bash
make -C build-predict -j16 test_break_lua_module
```

Expected: compilation fails because `BreakLuaPathValue`, `BREAK_LUA_PATH_*`, and `break_lua_runtime_get_module_path_value` are not defined. Do not add the implementation before observing this failure.

- [ ] **Step 3: Implement the API and protected operation**

Add the public enum, result struct, declaration, and the exact result/error contract to `break_lua.h`. Add `BREAK_LUA_OP_GET_PATH_VALUE 11` and this context to `break_lua_internal.h`:

```c
typedef struct BreakLuaGetPathValueOpCtx {
    BreakLuaOpHeader hdr;
    int env_ref;
    const char *const *path;
    usize path_count;
    BreakLuaPathValue *out_value;
} BreakLuaGetPathValueOpCtx;
```

Add this handler near `break_lua_set_number_impl`, then dispatch `BREAK_LUA_OP_GET_PATH_VALUE` to it:

```c
static void break_lua_get_path_value_impl(lua_State *L, BreakLuaGetPathValueOpCtx *ctx)
{
    int base = lua_gettop(L);
    int type = LUA_TNIL;
    lua_rawgeti(L, LUA_REGISTRYINDEX, ctx->env_ref);
    for (usize i = 0u; i < ctx->path_count; ++i) {
        if (!lua_istable(L, -1)) {
            ctx->hdr.status = BREAK_LUA_INVALID;
            lua_settop(L, base);
            return;
        }
        lua_pushstring(L, ctx->path[i]);
        lua_rawget(L, -2);
        lua_remove(L, -2);
    }
    type = lua_type(L, -1);
    if (type == LUA_TNUMBER) {
        ctx->out_value->type = BREAK_LUA_PATH_NUMBER;
        ctx->out_value->number = (double)lua_tonumber(L, -1);
    } else if (type == LUA_TTABLE) {
        ctx->out_value->type = BREAK_LUA_PATH_TABLE;
    } else if (type != LUA_TNIL) {
        ctx->out_value->type = BREAK_LUA_PATH_OTHER;
    }
    ctx->hdr.status = BREAK_LUA_OK;
    lua_settop(L, base);
}
```

The public admission function must zero the result before owner/module lookup, reject null/malformed arguments and every null/empty/overlong component, use `break_lua_runtime_check_owner`, return `BREAK_LUA_STALE` for a missing module, and call `break_lua_op_run`. On a non-OK return it must reset the result again because an exception can bypass the normal stack cleanup in the handler:

```c
BreakLuaError break_lua_runtime_get_module_path_value(
    BreakLuaRuntime *runtime, const char *module_name,
    const char *const path[], usize path_count, BreakLuaPathValue *out_value)
{
    BreakLuaGetPathValueOpCtx ctx;
    BreakLuaModule *m;
    BreakLuaError err;
    err = break_lua_runtime_check_owner(runtime);
    if (err != BREAK_LUA_OK) {
        if (out_value) {
            out_value->type = BREAK_LUA_PATH_NIL;
            out_value->number = 0.0;
        }
        return err;
    }
    if (!out_value) return BREAK_LUA_INVALID;
    out_value->type = BREAK_LUA_PATH_NIL;
    out_value->number = 0.0;
    if (!module_name || !path || path_count == 0u || path_count > 16u) {
        return BREAK_LUA_INVALID;
    }
    if (break_lua_name_len(module_name, BREAK_LUA_MAX_MODULE_NAME_BYTES) == 0u ||
        break_lua_name_len(module_name, BREAK_LUA_MAX_MODULE_NAME_BYTES) >=
            BREAK_LUA_MAX_MODULE_NAME_BYTES) {
        return BREAK_LUA_INVALID;
    }
    for (usize i = 0u; i < path_count; ++i) {
        if (!path[i] || break_lua_name_len(path[i], BREAK_LUA_MAX_MODULE_NAME_BYTES) == 0u ||
            break_lua_name_len(path[i], BREAK_LUA_MAX_MODULE_NAME_BYTES) >=
                BREAK_LUA_MAX_MODULE_NAME_BYTES) {
            return BREAK_LUA_INVALID;
        }
    }
    m = break_lua_module_find(runtime, module_name);
    if (!m) return BREAK_LUA_STALE;
    memset(&ctx, 0, sizeof(ctx));
    ctx.hdr.op = BREAK_LUA_OP_GET_PATH_VALUE;
    ctx.env_ref = m->env_ref;
    ctx.path = path;
    ctx.path_count = path_count;
    ctx.out_value = out_value;
    err = break_lua_op_run(runtime, &ctx.hdr);
    if (err != BREAK_LUA_OK) {
        out_value->type = BREAK_LUA_PATH_NIL;
        out_value->number = 0.0;
    }
    return err;
}
```

Keep `BREAK_LUA_TESTING` operation ids unchanged. Do not access `runtime->L` in core_app or expose it through this API.

- [ ] **Step 4: Run normal and sanitizer tests, then mutation checks**

Run:

```bash
make -C build-predict -j16 test_break_lua_module
./build-predict/test_break_lua_module
make -C build-cry-asan -j16 test_break_lua_module
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
./build-cry-asan/test_break_lua_module
```

Expected: both report 28/28 with no sanitizer error and `lua_gettop(L) == 0` in the new tests.

Independently perform these temporary mutations, rebuild and run the normal test after each, require a failure, then restore the exact implementation and rerun green:

- Replace `lua_rawget(L, -2)` in the new handler with `lua_gettable(L, -2)`: the raw-fallback assertion must fail.
- Remove the intermediate `lua_istable` check: the `not_table` case must fail or be rejected by a sanitizer, never be accepted.
- Remove the public owner check: the non-owner assertion must fail.
- Change the final `LUA_TNIL` mapping to `BREAK_LUA_PATH_OTHER`: the missing-field result assertion must fail. The OOM test separately proves that the protected dispatcher resets the value and stack after an allocation exception.
- Remove the `path_count > 16u` guard: the valid 17-component path must be accepted by the mutation and fail the test. Change it to `>= 16`: the valid 16-component path must fail instead. Restore the exact `> 16` guard and rerun green after each.

Check `git diff --check` and ensure none of those temporary mutations remains.

- [ ] **Step 5: Commit the tested implementation**

```bash
git add engine/src/script/break_lua.h engine/src/script/break_lua_internal.h \
  engine/src/script/break_lua_module.c engine/tests/test_break_lua_module.c
git commit -m "lua: read nested module values"
```

### Task 2: Documentation, independent review, and integration

**Files:**
- Modify: `docs/design/lua_debug_binding.md`.
- Modify: `docs/Implementation_Status.md`.
- Modify: `docs/superpowers/specs/2026-12-16-core-app-shake-entity-design.md` only to mark Phase 1 delivered after the tests pass.

**Interfaces:**
- Consumes: `break_lua_runtime_get_module_path_value` and `BreakLuaPathValue` from Task 1.
- Produces: documentation that later Shake scene work can rely on; no new runtime interface.

- [ ] **Step 1: Record the delivered API and exact evidence**

Document the raw lookup, result types, 16-component cap, owner/error behavior, protected allocation failure handling, and stack guarantee. State that no core_app asset, scene, runtime state, or checkpoint behavior changed. Record normal and ASan+UBSan `test_break_lua_module` counts, mutation results, and explicitly keep the formal Shake scene entity listed as not yet delivered.

- [ ] **Step 2: Run the complete verification suite**

With the Task 1 commit present so archive tests see it, run:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
```

Expected: all registered tests pass, with only the existing configuration-dependent skips. Run the focused lifecycle/runtime tests only if the change or a reviewer identifies a shared-code path affecting them; do not claim those unrelated features were reimplemented.

- [ ] **Step 3: Request an independent read-only review**

Give the reviewer the Task 1 commit range and the design path. Require inspection of owner checks, path validation, raw traversal, stack cleanup on normal/error/OOM paths, output reset semantics, non-owner behavior, and whether tests exercise real Lua rather than mocks. Fix every Critical or Important finding with a failing regression test first, rerun affected tests and the full suite as appropriate, then request a focused re-review.

- [ ] **Step 4: Record final results and push the approved commits**

Update the two status documents with the actual full-suite result and review verdict. Commit the documentation with a message such as `docs: record nested lua value lookup`. Fetch `origin`; if `origin/master` has moved, rebase and rerun the verification required by any changed code. Run the archive/naming/source-encoding contracts against the final HEAD if the documentation commit follows the full suite:

```bash
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)$' \
  --output-on-failure
```

Push only with a clean tree and green evidence:

```bash
git push origin master
git fetch origin
git status --short --branch
git rev-parse HEAD origin/master
```

Expected: both SHAs are equal and the worktree is clean. Do not claim the formal Shake scene entity, GPU/Windows/macOS acceptance, or the entire CryENGINE parity goal is complete.
