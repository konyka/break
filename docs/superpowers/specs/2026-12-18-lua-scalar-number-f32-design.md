# Lua scalar/path number canonical f32 design

**Date:** 2026-12-18
**Status:** Delivered: tasks 1–3, sanitizer evidence, whole-slice review with its fix wave and scoped rereview, and complete gates on both the reviewed code HEAD and the final documentation HEAD; remote `master` verified under the continuing CryENGINE parity goal

## Context and purpose

The preceding table-number slice established canonical float storage for bounded table NUMBER values. Before this slice, the scalar and module surfaces preserved arbitrary host/Lua doubles, so equivalent values took different representations depending on the public entry point. The current representation is defined below; that earlier difference is retained here only as the design motivation.

The CryENGINE source snapshot at `~/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742` was checked directly:

- `CryCommon/IScriptSystem.h:101-124` stores `ScriptAnyValue::number` as `float`.
- `CryScriptSystem/ScriptSystem.cpp:1561-1563,1617-1621` converts `lua_tonumber` to `float` in both automatic and typed `ToAny` branches.
- `CryScriptSystem/ScriptSystem.cpp:1511-1513` pushes the stored float in `PushAny`.
- `CryScriptSystem/ScriptSystem.cpp:1771-1776` and `ScriptTable.cpp:137-179` route host global/table-any writes through `PushAny`.

This slice closes the corresponding scalar/module representation gap without changing public ABI. It does not claim that every direct typed C++ Lua overload in CryENGINE has float semantics, or that the whole Lua runtime is now identical.

## Approaches

### A. Canonicalize the existing public NUMBER boundaries (selected)

Keep `BreakLuaValue.as.n`, `BreakLuaDebugValue.as.n`, `BreakLuaPathValue.number`, and number-setter parameters as `f64`/`double`. At scalar push/take, module number writes/path reads, and debug-local extraction, store or push the exact widening of a single-precision conversion. The implementation uses the same explicit cast idiom as bounded table NUMBER storage.

This matches the `ScriptAnyValue` round trip in both directions, makes the existing public surfaces internally consistent, and leaves layouts, enum values, function signatures, error enums, and dispatch architecture unchanged.

### B. Convert only Lua-to-host extraction

This directly mirrors `ToAny` at return and path reads, but leaves host scalar arguments and module number writes with extra precision that `ScriptAnyValue` would not carry. It leaves a known two-way mismatch. Rejected for this slice.

### C. Change the public fields and parameters to `f32`

This makes the precision explicit but changes source/binary contracts and unrelated call sites. It is unnecessary because every finite f32 value is exactly representable by the existing double fields. Rejected.

## Architecture and data flow

The following five existing production conversion points perform an explicit C conversion, with no new helper API or dependency:

1. `break_lua_push_value` pushes `(lua_Number)(f32)value->as.n`. This covers host-built scalar NUMBER arguments to both named and pinned-function calls. Host input remains caller-owned and is not mutated.
2. `break_lua_take_value` stores `(f64)(f32)lua_tonumber(L, idx)`. This covers named and pinned-function scalar NUMBER results.
3. `break_lua_set_number_impl` pushes `(lua_Number)(f32)ctx->value` for both module-global and existing-module-table writes. Raw field lookup, protected dispatch, and failure behavior remain unchanged.
4. `break_lua_get_path_value_impl` stores `(double)(f32)lua_tonumber(L, -1)` for a final NUMBER. Intermediate traversal remains raw and table-only.
5. `break_lua_debug_local_value` stores `(f64)(f32)lua_tonumber(L, index)` for numeric debug locals. The local-inspection data retains the same canonical host representation rather than exposing a second arbitrary-double NUMBER representation. This is source-derived host representation alignment, not a claim that every Cry debugger formatting/API behavior is implemented.

The bounded table builder and table-return conversions are already canonical and are not rewritten. Their existing scalar fallback continues to use the shared scalar conversion functions.

## Error handling and preserved contracts

- No new finite/range check, clamp, error classification, allocation, or return buffer policy is introduced. The normal C float conversion applies, including existing handling of NaN, infinities, signed zero, and implementation behavior for values beyond finite float range; portable NaN payload/sign preservation is not claimed.
- Scalar admission, NIL prefill, supported/unsupported type behavior, partial-conversion and userdata rollback rules, instruction budgets, owner checks, protected `pcall`, and stack restoration are unchanged.
- Module setters retain raw lookup and existing INVALID/STALE/REJECTED/OOM outcomes. An unsuccessful write leaves the prior value untouched. Path errors still return NIL/zero, and non-number results retain zero `number`.
- Debug locals retain their existing type, capacities, callback-only inspection rule, and Lua value; only the host-reported numeric representation changes.
- `BreakLuaValue.as.n` and `BreakLuaDebugValue.as.n` remain `f64`, and `BreakLuaPathValue.number` remains `double`. Public enum values, struct layouts and function signatures do not change.

## Explicit boundaries

- Do not change ECS/config binding records, the legacy `script_lua` compatibility API, table keys, vector conversions, raw diagnostic formatting, or other internal f64 protocols merely because they read a Lua number. Each needs its own Cry call-site evidence.
- Do not change `break_lua_test_module_env_number` or `break_lua_test_module_state_number`: these are test-only raw-VM probes, not production `ScriptAnyValue` conversion points. The environment probe is used to observe the value actually stored by a setter.
- Do not change frame `delta_seconds` or other raw Lua-number paths that do not pass through `ScriptAnyValue`; the frame contract currently says `dt` is delivered verbatim.
- Do not change Snowflake, network wire protocols, production assets, core_app scene/physics values, editor ownership, table NUMBER storage, or userdata references.
- Direct typed Cry overloads, native Lua arithmetic, integer subtype behavior, debugger text formatting, dynamic Cry execution, and native Windows/macOS verification remain outside this slice's evidence.

## TDD and acceptance criteria

1. Add a real scalar test that exercises named `echo`, pinned `echo`, and direct Lua number literals. Use exact hand-derived expectations: `16777217.0 -> 16777216.0`, `0.1 -> 0.100000001490116119384765625`, and `-16777219.0 -> -16777220.0`. Verify host-built argument -> push -> Lua -> extraction as well as direct literals, and an empty Lua stack. `0.1f` is `13421773 * 2^-27`; the two integers use ties-to-even at the f32 boundary. Expected values must be written as independent literals, not computed by the production conversion. Named and pinned argument pushes must also be observed raw: a chunk `capture(value)` function stores the argument in its module environment and the unchanged raw VM probe reads it, because result extraction alone would canonicalize a missing push conversion.
2. Add a real module test covering both global/table number setters, scalar call readback, raw-VM environment observation, path reads, the same three non-exact doubles, setter-failure preservation, and stack balance. Existing path type and NIL/zero-on-error coverage remains unchanged.
3. Add a debug-local test using the real chunk-defined `raw_number` function. Its raw Lua statement `local value = 0.1` must execute before a breakpoint on the following `return value`; call it with no host arguments and inspect the actual paused `value` local. Require `0.100000001490116119384765625` for both the local's host representation and the returned NUMBER, a valid call stack, and an empty Lua stack after completion. The initial proposed paused `inner(value)` fixture with host input `0.1` was invalid for behavioral RED: Task 1's scalar push had already canonicalized that argument before the pause, so the old debug extraction passed 10/10 and could not expose a missing debug conversion. The raw chunk local remains noncanonical until debug extraction; the corrected fixture produced the required 9 passed / 1 failed RED.
4. Build and run the tests before production changes. Require exactly the new cases to fail behaviorally while the pre-slice baseline value **38**, module **28**, table **14**, and debug **9** cases remain green. Expected GREEN counts are value **39/39**, module **29/29**, table **14/14**, debug **10/10**. Counts are acceptance targets, not prewritten results; actual results are recorded below.
5. Implement only the five conversions and contract comments. Run the focused ordinary and Snowflake+ASan+UBSan suites, including handle, editor and core_app runtime regressions. Require no sanitizer/leak diagnostic and no test-only symbol in production libraries.
6. Request independent review of source fidelity, both marshalling directions, raw setter observation, debug coverage, exact expectations, ABI compatibility and excluded numeric protocols. Resolve Critical/Important findings through RED tests before delivery.
7. Run the full ordinary build and unfiltered CTest, then `test_core_app_contract_compat`, `test_core_app_naming_contract`, and `test_source_encoding`. Current expected registration is **684 with 4 configuration skips**; actual counts and any timing-sensitive failures must be reported rather than assumed. Repeat the full gate on the final documentation HEAD before pushing.

## Documentation and delivery

Update `break_lua.h`, the debug-local contract, `docs/design/lua_runtime.md`, `docs/design/lua_debug_binding.md`, `docs/design/cryengine_parity.md`, `docs/design/core_app_integration.md`, `docs/Implementation_Status.md`, this plan's execution record, and the project's existing SDD ledger if it tracks this slice. Replace historical statements that describe scalar/path values as arbitrary f64 with a dated distinction between historical behavior and the current canonical representation.

Commit the design and implementation in small steps on authorized `master`. Use no worktree, PR or force-push. After the final full gate, fetch `origin`, rebase only if required and reverify affected checks; push and require a clean tree, `0 0` ahead/behind and identical local/remote SHA. This is one bounded parity improvement, not completion of the overall CryENGINE goal.


## Execution record: Tasks 1–3 and Task 4 Stage A (2026-12-18)

The implementation commits are `0da34ef10b045a517785af662fd640285fc4bda4` (scalar), `cee81909759cbca9a440766c2c8281c785cbb47f` (module setter/path), `c77de1ea45bebeb919b709183e1ade12b8e22a7e` (Task 2 raw-path test isolation), and `6bace1e1596cb4be04309041f8cbfce2a3f2ad9f` (debug/public contracts). Actual behavioral RED/GREEN evidence is: Task 1 **38 passed / 1 failed**, then value **39/39** and table **14/14**; Task 2 **28/1**, then module **29/29** and value **39/39**; the Task 2 path-only mutation again produced **28/1**, followed by **29/29** and **39/39** after exact restoration. The raw chunk-defined `literal_fraction = 0.1` path is read before any setter, and the raw VM probe implementations remain unchanged.

For Task 3, the initial masked host-input fixture unexpectedly passed **10/10** before the debug change and was invalid for the reason corrected in acceptance criterion 3. The actual raw `raw_number` local fixture produced **9/1 RED**, then ordinary direct GREEN counts of value **39/39**, table **14/14**, module **29/29**, debug **10/10**, handle **4/4**, editor **40/40**, and core_app_runtime **149/149**, plus focused CTest **7/7**. The exact independent literals are `16777216.0`, `0.100000001490116119384765625`, and `-16777220.0` for the three specified inputs; `0.1f = 13421773 * 2^-27`, and widening to the unchanged public f64/double fields does not round again.

Task 4 Step 1 rebuilt all seven targets in `build-aoi-asan` with Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` and actual C flags containing `-fsanitize=address,undefined`. Sequential execution with `ASAN_OPTIONS=detect_leaks=1` and `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` produced the same seven counts, **285/285 total**, with no sanitizer or leak diagnostics. `nm -A -g --defined-only` showed neither `break_lua_test_lua_state` nor `break_lua_test_userdata_ref_count` in production `libbreak_lua.a`; the test archive positive control exports both. The existing vendored-Lua `tmpnam` linker warning is pre-existing.

The five conversion points and all ABI/raw-probe/protocol/frame-`dt` boundaries remain exactly those stated above.

Whole-slice review (2026-12-20): a fresh reviewer returned **With fixes**, with no Critical finding, one Important and one Minor. The Important finding was that named/pinned `echo` results are canonicalized by result extraction, so removing only the scalar push conversion left the test green. The fix adds a chunk `capture(value)` function to the existing scalar test and observes the argument Lua actually received, for named and pinned calls, through the unchanged raw VM probe. Removing only the push cast then produced **38 passed / 1 failed** at the raw captured value; the production file was restored byte-identically (SHA-256 `85df5ae0e7e16106c73bce0bf58cdf50bcdcc438891938c536262930a245f32c`) and the suite returned to value **39/39** and table **14/14**. The targeted Snowflake+ASan+UBSan value binary was rebuilt and passed **39/39** with no sanitizer or leak diagnostics; the earlier seven-binary **285/285** run was not repeated for this test-only change. The Minor finding corrected two new citations from `CryScriptSystem/IScriptSystem.h` to the verified `CryCommon/IScriptSystem.h`. The fix wave contains no production change. A fresh independent reviewer (`agent-926`) scoped rereview judged both findings **ADDRESSED** with no new Critical/Important breakage and no production, raw-probe or existing-assertion change; it verified the mechanism structurally and did not itself execute the push-only mutation, so the 38/1 RED remains the controller's own executed evidence. The complete gate on the reviewed code HEAD `1a04f1afc5ea8a38f05bc9736e8c58b147260b3a` actually passed: full build exit 0, unfiltered CTest **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（485.59 秒，`-j3`）**；四个 skip 精确为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。随后 `test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（47.21 秒）**；build、ctest、contracts 退出码均为 0，`git diff --check` 与 `git status --short` 干净。 A first run of the same commands was not accepted because the background pipeline truncated the outer summary. The same gate was then repeated on the final documentation HEAD `2b47fb9a34b154fcc4e65c68f399f4f328ca9534`: build, unfiltered CTest and the three contracts all exited 0, with **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL (459.35 seconds)** and **3/3 contracts (46.57 seconds)**. `origin/master` was fast-forwarded from `2676320c` to `2b47fb9a`; after a re-fetch the tree was clean, both SHAs were identical and the left/right count was **0 0**. The repeated-gate result is recorded here because this delivery note changes the documentation HEAD again, so the complete gate is run once more on the resulting commit before the next push.
