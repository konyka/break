# Lua scalar/path number canonical f32 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make scalar, module-path/setter and debug-local NUMBER values use the same canonical f32 representation as CryENGINE `ScriptAnyValue`, without changing Break's public ABI.

**Architecture:** Retain existing double-typed public fields and parameters. Convert at the five existing host/Lua boundaries only: scalar push/take, module number write/path read, and debug-local extraction. Leave raw VM probes, independent ECS/config protocols, frame `dt`, bounded-table storage and network code unchanged.

**Tech Stack:** C11, Lua 5.4, existing `break_lua` test hooks, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Implement `docs/superpowers/specs/2026-12-18-lua-scalar-number-f32-design.md`; evidence is source-derived plus executed tests, not dynamic Cry parity.
- Work from `/home/timeshift/opensource/break` on authorized `master`; no new worktree, PR, force-push or dependency.
- Keep all public field types, layouts, signatures and enum values. Use exact expectations `16777217.0 -> 16777216.0`, `0.1 -> 0.100000001490116119384765625`, `-16777219.0 -> -16777220.0`, never production-cast-generated expectations.
- Obtain behavioral RED before each conversion change. Do not weaken old tests, mutate raw VM test probes, or change unrelated numeric protocols.
- Preserve scalar return/userdata ownership, failure atomicity, path NIL/zero-on-error, owner checks, instruction budgets and empty Lua stacks.
- Use `build-predict` for ordinary tests and `build-aoi-asan` for Snowflake+ASan+UBSan. Snowflake remains pinned at `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`; do not modify its untracked files.
- Continue automatically under the user's standing implementation authorization; no interactive execution-choice prompt is required in auto permission mode.

## File structure

- `engine/tests/test_break_lua_value.c`: real scalar named/pinned calls and direct Lua-number fixtures.
- `engine/src/script/break_lua_value.c`: scalar argument and result conversion.
- `engine/tests/test_break_lua_module.c`: real global/table writes, raw-VM witnesses, path reads and failure preservation.
- `engine/src/script/break_lua_module.c`: module number write and path-read conversion.
- `engine/tests/test_break_lua_debug.c`: real paused-local numeric witness.
- `engine/src/script/break_lua_debug.c`: debug-local NUMBER extraction.
- `engine/src/script/break_lua.h`, `engine/src/script/break_lua_debug.h`: existing double-typed fields with canonical-f32 contracts.
- Existing design/status documents and this plan: current behavior, evidence and remaining boundaries; no new architecture or test scaffolding files.

---

### Task 1: Scalar NUMBER canonical representation

**Files:**
- Modify: `engine/tests/test_break_lua_value.c`
- Modify: `engine/src/script/break_lua_value.c:75-151`

**Interfaces:**
- Consumes: `BreakLuaValue`, `break_lua_runtime_call`, `break_lua_runtime_ref_function`, `break_lua_runtime_call_ref`, `break_lua_test_lua_state`.
- Produces: scalar `BREAK_LUA_VALUE_NUMBER` arguments and results whose `f64 as.n` is exactly `(f64)(f32)n`; no new API.

- [x] **Step 1: Add the failing real-call test**

Add a literal-returning module beside `kChunkEcho`:

```c
static const char kChunkNumberLiteral[] =
    "function literal(which)\n"
    "    if which == 1 then return 16777217 end\n"
    "    if which == 2 then return 0.1 end\n"
    "    return -16777219\n"
    "end\n";
```

Add this test after `call_round_trips_mixed_args_and_returns` and register it immediately after that test:

```c
TEST(call_numbers_use_reference_float_representation)
{
    static const double inputs[] = {16777217.0, 0.1, -16777219.0};
    static const double expected[] = {
        16777216.0, 0.100000001490116119384765625, -16777220.0};
    BreakLuaRuntime *rt = break_lua_runtime_create(NULL);
    BreakLuaValue arg;
    BreakLuaValue ret;
    u32 echo_ref = UINT32_MAX;
    ASSERT_NOT_NULL(rt);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "e", kChunkEcho,
                                            chunk_len(kChunkEcho)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_load_module(rt, "n", kChunkNumberLiteral,
                                            chunk_len(kChunkNumberLiteral)),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_ref_function(rt, "e", "echo", &echo_ref),
              BREAK_LUA_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        arg = value_number(inputs[i]);
        memset(&ret, 0, sizeof(ret));
        ASSERT_EQ(break_lua_runtime_call(rt, "e", "echo", &arg, 1u, &ret, 1u),
                  BREAK_LUA_OK);
        ASSERT_EQ(ret.type, BREAK_LUA_VALUE_NUMBER);
        ASSERT_EQ(ret.as.n, expected[i]);
        memset(&ret, 0, sizeof(ret));
        ASSERT_EQ(break_lua_runtime_call_ref(rt, echo_ref, &arg, 1u, &ret, 1u),
                  BREAK_LUA_OK);
        ASSERT_EQ(ret.type, BREAK_LUA_VALUE_NUMBER);
        ASSERT_EQ(ret.as.n, expected[i]);
        arg = value_number((double)(i + 1u));
        memset(&ret, 0, sizeof(ret));
        ASSERT_EQ(break_lua_runtime_call(rt, "n", "literal", &arg, 1u, &ret, 1u),
                  BREAK_LUA_OK);
        ASSERT_EQ(ret.type, BREAK_LUA_VALUE_NUMBER);
        ASSERT_EQ(ret.as.n, expected[i]);
    }
    ASSERT_EQ(break_lua_runtime_unref_function(rt, echo_ref), BREAK_LUA_OK);
    assert_stack_balanced(rt);
    break_lua_runtime_destroy(rt);
}
```

- [x] **Step 2: Verify scalar behavioral RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_value && \
  ./build-predict/test_break_lua_value
```

Expected: compile/link succeeds, the one new test fails on the first unrounded result, and the existing 38 cases pass: **38 passed / 1 failed**. No public shape stub is needed.

- [x] **Step 3: Implement the two scalar conversions**

In `break_lua_push_value`, use the canonical float before the Lua push:

```c
case BREAK_LUA_VALUE_NUMBER:
    lua_pushnumber(L, (lua_Number)(f32)value->as.n);
    return BREAK_LUA_OK;
```

In `break_lua_take_value`, store its exact widening:

```c
case LUA_TNUMBER:
    out->type = BREAK_LUA_VALUE_NUMBER;
    out->as.n = (f64)(f32)lua_tonumber(L, idx);
    return BREAK_LUA_OK;
```

Do not change frame `dt`, table code or raw VM probes.

- [x] **Step 4: Run scalar GREEN and table regression**

```bash
cmake --build build-predict -j16 --target test_break_lua_value test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_table
```

Expected: value **39/39**, table **14/14**.

- [x] **Step 5: Commit the tested scalar slice**

```bash
git add engine/tests/test_break_lua_value.c engine/src/script/break_lua_value.c
git commit -m "lua: match scalar numbers to Cry float"
```

### Task 2: Module setter/path NUMBER canonical representation

**Files:**
- Modify: `engine/tests/test_break_lua_module.c`
- Modify: `engine/src/script/break_lua_module.c:302-349`

**Interfaces:**
- Consumes: Task 1 scalar readback, `break_lua_runtime_set_module_number`, `break_lua_runtime_set_module_table_number`, `break_lua_runtime_get_module_path_value`, raw `break_lua_test_module_env_number`.
- Produces: `double BreakLuaPathValue.number` and both setter inputs carrying canonical f32; existing INVALID/STALE/REJECTED/OOM behavior.

- [x] **Step 1: Add the failing setter/path test**

Add this test after `module_path_value_reads_nested_values_raw` and register it after that test:

```c
TEST(module_number_writes_and_paths_use_reference_float_representation)
{
    static const char chunk[] =
        "number = 0.0\n"
        "settings = { nested = 0.0 }\n"
        "not_table = 3\n"
        "function read() return number, settings.nested end\n";
    static const char *global_path[] = {"number"};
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
```

The raw environment probe remains a raw-VM witness. Do not canonicalize its implementation.

- [x] **Step 2: Verify module behavioral RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_module && \
  ./build-predict/test_break_lua_module
```

Expected: existing 28 cases pass, new case fails at the first raw stored value: **28 passed / 1 failed**. Scalar readback alone cannot expose the setter defect after Task 1, so do not remove the raw witness.

- [x] **Step 3: Implement setter and path conversion**

In `break_lua_set_number_impl`, replace the value push:

```c
lua_pushnumber(L, (lua_Number)(f32)ctx->value);
```

In `break_lua_get_path_value_impl`, replace the NUMBER result assignment:

```c
ctx->out_value->number = (double)(f32)lua_tonumber(L, -1);
```

Retain the existing table checks, raw access, result initialization and protected dispatcher.

- [x] **Step 4: Run module/path GREEN**

```bash
cmake --build build-predict -j16 --target test_break_lua_module test_break_lua_value
./build-predict/test_break_lua_module
./build-predict/test_break_lua_value
```

Expected: module **29/29**, value **39/39**.

- [x] **Step 5: Commit the tested module slice**

```bash
git add engine/tests/test_break_lua_module.c engine/src/script/break_lua_module.c
git commit -m "lua: match module numbers to Cry float"
```

### Task 3: Debug-local NUMBER representation and public contracts

**Files:**
- Modify: `engine/tests/test_break_lua_debug.c`
- Modify: `engine/src/script/break_lua_debug.c:329-360`
- Modify: `engine/src/script/break_lua.h:250-310,460-484`
- Modify: `engine/src/script/break_lua_debug.h:39-58`

**Interfaces:**
- Consumes: `break_lua_debug_create`, `break_lua_debug_breakpoint_set`, `break_lua_debug_locals`, existing `pause_callback` and `DebugProbe`.
- Produces: canonical-f32 debug numeric locals; unchanged public struct layouts and scalar/module signatures.

- [x] **Step 1: Add the failing paused-local test**

Include the existing test-only state accessor and Lua stack API:

```c
#include <script/break_lua_test_hooks.h>
#include <lua/lua.h>
```

Add this test after `debug_is_default_off_then_breakpoint_exposes_stack_and_locals` and register it immediately after that test:

```c
TEST(debug_number_locals_use_reference_float_representation)
{
    BreakLuaRuntime *runtime = make_runtime(0u);
    BreakLuaDebug *debug;
    DebugProbe probe;
    BreakLuaValue argument = number_value(0.1);
    BreakLuaValue result;
    u32 id = 0u;
    ASSERT_NOT_NULL(runtime);
    memset(&probe, 0, sizeof(probe));
    probe.inspect = true;
    debug = break_lua_debug_create(runtime, pause_callback, &probe);
    ASSERT_NOT_NULL(debug);
    ASSERT_EQ(break_lua_debug_breakpoint_set(debug, "debuggee", 2u, &id),
              BREAK_LUA_OK);
    ASSERT_EQ(break_lua_debug_set_enabled(debug, true), BREAK_LUA_OK);
    ASSERT_EQ(break_lua_runtime_call(runtime, "debuggee", "outer",
                                     &argument, 1u, &result, 1u),
              BREAK_LUA_OK);
    ASSERT_EQ(result.type, BREAK_LUA_VALUE_NUMBER);
    ASSERT_EQ(result.as.n, 3.2000000476837158203125);
    ASSERT_EQ(probe.hits, 1u);
    ASSERT_EQ(probe.locals_error, BREAK_LUA_OK);
    ASSERT_TRUE(probe.found_local);
    ASSERT_EQ(probe.local_value, 0.100000001490116119384765625);
    ASSERT_TRUE(probe.stack_count >= 2u);
    ASSERT_EQ(lua_gettop((lua_State *)break_lua_test_lua_state(runtime)), 0);
    break_lua_debug_destroy(debug);
    break_lua_runtime_destroy(runtime);
}
```

- [x] **Step 2: Verify debug behavioral RED**

```bash
cmake --build build-predict -j16 --target test_break_lua_debug && \
  ./build-predict/test_break_lua_debug
```

Expected: existing 9 cases pass, the new case fails because the local remains `0.1`: **9 passed / 1 failed**.

- [x] **Step 3: Implement debug extraction and document the ABI-preserving contract**

Use the same canonical conversion in `break_lua_debug_local_value`:

```c
case LUA_TNUMBER:
    out->type = BREAK_LUA_DEBUG_VALUE_NUMBER;
    out->as.n = (f64)(f32)lua_tonumber(L, index);
    break;
```

In `break_lua.h`, keep `f64 n` and `double` APIs, but document that scalar NUMBER push/take and path NUMBER values are canonical f32 widened into those existing fields. Change the model phrase `nil, bool, f64 number` to `nil, bool, canonical-f32 number stored exactly in f64`; replace the enum's `/* f64 */` with `/* canonical f32, exactly widened to f64 */`. In `break_lua_debug.h`, add the corresponding `as.n` comment without changing the union. Do not claim the field is a 32-bit layout or that frame `dt` changed.

- [x] **Step 4: Run GREEN and focused ordinary regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module \
  test_break_lua_debug test_break_lua_handle test_editor_lua test_core_app_runtime
./build-predict/test_break_lua_value
./build-predict/test_break_lua_table
./build-predict/test_break_lua_module
./build-predict/test_break_lua_debug
./build-predict/test_break_lua_handle
./build-predict/test_editor_lua
./build-predict/test_core_app_runtime
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_break_lua_value|test_break_lua_table|test_break_lua_module|test_break_lua_debug|test_break_lua_handle|test_editor_lua|test_core_app_runtime)$'
```

Expected: value **39/39**, table **14/14**, module **29/29**, debug **10/10**, handle **4/4**, editor **40/40**, core_app runtime **149/149**, focused CTest **7/7**. These are targets to verify, not results to prefill.

- [x] **Step 5: Commit the tested debug and public-contract slice**

```bash
git add engine/tests/test_break_lua_debug.c engine/src/script/break_lua_debug.c \
  engine/src/script/break_lua.h engine/src/script/break_lua_debug.h
git commit -m "lua: match debug numbers to Cry float"
```

### Task 4: Sanitizer, review, documentation and delivery

**Files:**
- Modify: `docs/design/lua_runtime.md`
- Modify: `docs/design/lua_debug_binding.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-18-lua-scalar-number-f32.md`

**Interfaces:**
- Consumes: the three committed RED/GREEN tasks and five production conversion points.
- Produces: sanitizer evidence, independent acceptance, current documentation, final full gate and remote `master` identity.

- [x] **Step 1: Run Snowflake+ASan+UBSan focused verification**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module \
  test_break_lua_debug test_break_lua_handle test_editor_lua test_core_app_runtime
for test in test_break_lua_value test_break_lua_table test_break_lua_module \
            test_break_lua_debug test_break_lua_handle test_editor_lua \
            test_core_app_runtime; do
  ASAN_OPTIONS=detect_leaks=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "./build-aoi-asan/$test" || exit 1
done
```

Require the same case counts as Task 3 Step 4 and no sanitizer/leak diagnostics. Verify production `libbreak_lua.a` has no `break_lua_test_lua_state` or `break_lua_test_userdata_ref_count` symbol, and do not change Snowflake or network code.

- [x] **Step 2: Synchronize documentation and record only executed evidence**

Append a dated scalar/path/debug canonical-f32 section to the runtime, debug-binding, parity, integration and implementation-status documents. Include the five conversions, unchanged ABI/raw-probe/protocol/frame-dt boundaries, exact expectations and actual RED/GREEN counts. Correct earlier current-state statements that scalar/path values retain arbitrary double precision while preserving their dated historical context. Mark only completed steps in this plan and record actual commands, counts and failures. Leave the independent-review, full-gate and delivery steps explicitly pending until they have actually run; never prefill an unrun result.

```bash
git diff --check
git add docs/design/lua_runtime.md docs/design/lua_debug_binding.md \
  docs/design/cryengine_parity.md docs/design/core_app_integration.md \
  docs/Implementation_Status.md \
  docs/superpowers/plans/2026-12-18-lua-scalar-number-f32.md
git commit -m "docs: record Lua scalar float numbers"
```

- [x] **Step 3: Request independent whole-slice review and resolve findings**

Dispatch a fresh `coder` reviewer with the spec, plan and exact changed-file list. Request source-fidelity review of both marshalling directions, the raw setter witness, actual paused-local coverage, exact expected values, unchanged public layout, raw-probe/test-only isolation and excluded numeric protocols. Run `git diff --stat 2676320c185e728601347b6d166ffb11bd4ac7a1..HEAD` and review all code changes, not only the last commit. Resolve each Critical/Important with a new failing regression and focused GREEN before continuing; obtain a scoped rereview for each fix wave. Minor observations may be explicitly deferred with rationale, but cannot be silently dropped.

- [x] **Step 4: Run the final full gate on the exact final HEAD**

```bash
git status --short
git diff --check
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j3
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require a clean committed tree and **684 registered, 0 failures, 4 configuration skips**, followed by **3/3** contracts. The use of `-j3` reflects existing network timing sensitivity, not a claim that concurrency issues are fixed. If registration or behavior changes, report the actual cause and result rather than forcing the expected count. Do not substitute an isolated retry for a green full run.

After this first complete gate, append its actual result, exact reviewed base SHA, independent-review outcome and any timing observation to the plan and current status/parity documents, check off only completed steps, and commit that evidence. Then rerun this entire step's build, unfiltered CTest and three contracts on that final documentation HEAD. Do not edit the committed documentation afterward merely to describe the last repeated gate; the next slice may record its final identity.

- [x] **Step 5: Push and verify remote identity**

```bash
git fetch origin
git status --short
git rev-list --left-right --count HEAD...origin/master
```

If behind, rebase `origin/master` with no force-push and rerun affected checks plus the final full gate before delivery. Then run:

```bash
git push origin master
git fetch origin
git status --short
git rev-parse HEAD
git rev-parse origin/master
git rev-list --left-right --count HEAD...origin/master
```

Require a clean tree, identical local/remote SHA and left/right **0 0**. Record the actual delivery commit in the plan/status documentation only if that documentation update is followed by the required final full gate and another push. Do not mark the overall CryENGINE parity goal complete: full engine behavior, dynamic Cry, native Windows/macOS, real GPU and remote-machine acceptance remain outside this slice.


---

## Actual execution record through Task 4 Stage A (2026-12-18)

### Tasks 1–3

- **Task 1:** `0da34ef10b045a517785af662fd640285fc4bda4` (`lua: match scalar numbers to Cry float`). The real named/pinned echo and direct-literal test produced **38 passed / 1 failed** before the two scalar conversions, then value **39/39** and table **14/14**. Exact independent expectations were `16777216.0`, `0.100000001490116119384765625`, and `-16777220.0`; `0.1f = 13421773 * 2^-27`, with ties-to-even for the integer cases and no second rounding on f64 widening.
- **Task 2:** `cee81909759cbca9a440766c2c8281c785cbb47f` (`lua: match module numbers to Cry float`). Raw setter observation produced **28/1 RED**, followed by module **29/29** and value **39/39**. Review found that setter-written paths could mask a missing path-read conversion. Fix round `c77de1ea45bebeb919b709183e1ade12b8e22a7e` (`test: isolate Lua path number conversion`) added raw chunk `literal_fraction = 0.1`, read through the public path API before setters; removing only the path cast produced **28/1**, and exact restoration returned to **29/29** and **39/39**. Raw VM probe implementations were not canonicalized or otherwise changed.
- **Task 3:** `6bace1e1596cb4be04309041f8cbfce2a3f2ad9f` (`lua: match debug numbers to Cry float`). The initially specified paused `inner(value)` host-input `0.1` fixture unexpectedly passed **10/10** on the old debug implementation because Task 1 had already canonicalized the argument at scalar push; it was therefore invalid as behavioral RED. The controller-authorized correction calls chunk-defined `raw_number` with no host arguments, breaks on `return value` after raw `local value = 0.1` has executed, and inspects that real local. This produced **9/1 RED**, then ordinary direct GREEN: value **39/39**, table **14/14**, module **29/29**, debug **10/10**, handle **4/4**, editor **40/40**, core_app_runtime **149/149**, and focused CTest **7/7**. Public f64/double layouts and signatures remained unchanged.
- Task-scoped reviews accepted Tasks 1–3. They do not substitute for the pending Task 4 whole-slice review.

### Task 4 Step 1: focused Snowflake ASan+UBSan verification

The actual build used `BREAK_ENABLE_SNOWFLAKE=ON`, Snowflake HEAD `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`, and `CMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer`:

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module \
  test_break_lua_debug test_break_lua_handle test_editor_lua test_core_app_runtime
for test in test_break_lua_value test_break_lua_table test_break_lua_module \
            test_break_lua_debug test_break_lua_handle test_editor_lua \
            test_core_app_runtime; do
  ASAN_OPTIONS=detect_leaks=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "./build-aoi-asan/$test" || exit 1
done
```

The build and every executable exited 0. Actual results were value **39/39**, table **14/14**, module **29/29**, debug **10/10**, handle **4/4**, editor **40/40**, and core_app_runtime **149/149**: **285/285 total**, with no AddressSanitizer, LeakSanitizer, UBSan, or leak diagnostics. Expected test diagnostics in passing negative cases were not sanitizer failures.

Production/test symbol isolation was checked with `nm -A -g --defined-only`. Production `build-aoi-asan/libbreak_lua.a` defined neither `break_lua_test_lua_state` nor `break_lua_test_userdata_ref_count`. The positive control `build-aoi-asan/libbreak_lua_test.a` exported:

```text
break_lua_runtime.c.o: T break_lua_test_lua_state
break_lua_table.c.o: T break_lua_test_userdata_ref_count
```

The existing vendored-Lua `tmpnam` linker warning observed in the earlier focused links remains pre-existing and out of scope; no Lua or linker change was made. Snowflake, network code, production assets, and production numeric protocols were not edited.

### Task 4 Step 2 and remaining gates

The runtime, debug-binding, parity, core-app integration, implementation-status, design-spec, and this plan's current-state documentation were synchronized in this documentation commit. Earlier table-number statements about arbitrary scalar/path f64 precision are explicitly time-bounded history. The five conversion points, canonical representation, exact literals, fixture corrections, actual counts, raw-probe isolation, unchanged ABI/raw-probe/protocol/frame-`dt` boundaries, and the sanitizer/nm evidence are recorded without a full-gate or delivery claim.

Step 5 has since executed; see the delivery record below.

### Task 4 Step 3: whole-slice review and fix wave (2026-12-20)

A fresh whole-slice reviewer (`agent-925`) reviewed the complete `2676320c..f2646e4a` change set and returned **With fixes**: no Critical, one Important, one Minor. The Important finding was that the named/pinned `echo` assertions are canonicalized by result extraction, so removing only the scalar push conversion left the test green. The Minor finding was that two new references named `CryScriptSystem/IScriptSystem.h` instead of the verified `CryCommon/IScriptSystem.h`.

The fix wave is test-and-documentation only. The existing scalar test gained a chunk `capture(value)` function; named and pinned calls pass each non-exact input to it, and the unchanged raw VM probe `break_lua_test_module_env_number` reads the module-environment value Lua actually received. Removing only the push cast (`(lua_Number)value->as.n`) produced **38 passed / 1 failed** at the raw captured value; restoring `(lua_Number)(f32)value->as.n` left `engine/src/script/break_lua_value.c` byte-identical (SHA-256 `85df5ae0e7e16106c73bce0bf58cdf50bcdcc438891938c536262930a245f32c`) and returned value **39/39** and table **14/14**. The Snowflake+ASan+UBSan `test_break_lua_value` target was rebuilt and passed **39/39** with `detect_leaks=1` and UBSan halt-on-error; the earlier seven-binary **285/285** run was not repeated for this test-only change. Both citation paths were corrected. Because the fix was implemented by the controller after two implementer subagent infrastructure failures, a scoped rereview was mandatory. The reviewer session that produced the findings could not be resumed, so a fresh independent reviewer (`agent-926`) examined the fix diff and judged both findings **ADDRESSED**, with no new Critical/Important breakage, no production or raw-probe change, no weakened assertion and unchanged test count. The reviewer verified the mechanism structurally and did not itself execute the push-only mutation; the **38/1** RED remains the controller's own executed evidence. One out-of-scope observation, the pre-existing bare `IScriptSystem.h:101-124` citation at `docs/design/cryengine_parity.md:973`, is deferred as a Minor outside this slice.

### Task 4 Step 4: complete gate on reviewed code HEAD `1a04f1af` (2026-12-20)

Commands actually executed, with full output captured to files and exit codes checked:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j3
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Result on clean committed HEAD `1a04f1afc5ea8a38f05bc9736e8c58b147260b3a`: build exit 0; unfiltered CTest **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL (485.59 seconds, `-j3`)**, with the four skips `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, `test_core_app_nm_symbol_missing_unsupported`; the three contracts **3/3 PASS (47.21 seconds)**; `git diff --check` and `git status --short` clean. An earlier run of the same commands (502.72 seconds, same four skips) was **not** accepted as gate evidence because its background pipeline printed only `tail -25` and dropped the outer summary and exit code; `LastTest.log` then held only the nested one-test record. This run is the complete gate on the reviewed code HEAD, not the final documentation-HEAD repetition, which follows after this evidence is committed.

### Task 4 Step 5: final documentation-HEAD gate and remote delivery (2026-12-20)

The complete gate was repeated on clean committed HEAD `2b47fb9a34b154fcc4e65c68f399f4f328ca9534` with the same three commands and captured exit codes:

- Build: exit 0.
- Unfiltered CTest `-j3`: **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL (459.35 seconds)**, same four skips.
- Contracts: **3/3 PASS (46.57 seconds)**, exit 0.
- HEAD was unchanged after the gate.

Remote identity: `git fetch origin` showed 10 commits ahead and 0 behind; `git push origin master` exited 0 (`2676320c..2b47fb9a`); after a re-fetch the tree was clean, local and `origin/master` were both `2b47fb9a34b154fcc4e65c68f399f4f328ca9534`, and the left/right count was **0 0**.

This record, the corrected status lines and the corrected bare citation at `docs/design/cryengine_parity.md:973` change the documentation HEAD again. The complete gate is therefore run once more on the resulting commit before the next push; the overall CryENGINE parity goal remains active.
