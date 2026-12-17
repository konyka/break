# Lua scalar/path number canonical f32 design

**Date:** 2026-12-18
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Context and purpose

The preceding table-number slice established canonical float storage for bounded table NUMBER values. The scalar and module surfaces still preserve arbitrary host/Lua doubles, so equivalent values take different representations depending on the public entry point.

The CryENGINE source snapshot at `~/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742` was checked directly:

- `CryScriptSystem/IScriptSystem.h:101-124` stores `ScriptAnyValue::number` as `float`.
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

1. Add a real scalar test that exercises named `echo`, pinned `echo`, and direct Lua number literals. Use exact hand-derived expectations: `16777217.0 -> 16777216.0`, `0.1 -> 0.100000001490116119384765625`, and `-16777219.0 -> -16777220.0`. Verify host-built argument -> push -> Lua -> extraction as well as direct literals, and an empty Lua stack. `0.1f` is `13421773 * 2^-27`; the two integers use ties-to-even at the f32 boundary. Expected values must be written as independent literals, not computed by the production conversion.
2. Add a real module test covering both global/table number setters, scalar call readback, raw-VM environment observation, path reads, the same three non-exact doubles, setter-failure preservation, and stack balance. Existing path type and NIL/zero-on-error coverage remains unchanged.
3. Add a debug-local test using a real paused `inner(value)` frame and host input `0.1`; require the exact widened float for the local and returned NUMBER, a valid call stack, and an empty stack after completion. The debug case must actually inspect the local.
4. Build and run the tests before production changes. Require exactly the new cases to fail behaviorally while the current value **38**, module **28**, table **14**, and debug **9** cases remain green. Expected GREEN counts are value **39/39**, module **29/29**, table **14/14**, debug **10/10**. Counts are acceptance targets, not prewritten results.
5. Implement only the five conversions and contract comments. Run the focused ordinary and Snowflake+ASan+UBSan suites, including handle, editor and core_app runtime regressions. Require no sanitizer/leak diagnostic and no test-only symbol in production libraries.
6. Request independent review of source fidelity, both marshalling directions, raw setter observation, debug coverage, exact expectations, ABI compatibility and excluded numeric protocols. Resolve Critical/Important findings through RED tests before delivery.
7. Run the full ordinary build and unfiltered CTest, then `test_core_app_contract_compat`, `test_core_app_naming_contract`, and `test_source_encoding`. Current expected registration is **684 with 4 configuration skips**; actual counts and any timing-sensitive failures must be reported rather than assumed. Repeat the full gate on the final documentation HEAD before pushing.

## Documentation and delivery

Update `break_lua.h`, the debug-local contract, `docs/design/lua_runtime.md`, `docs/design/lua_debug_binding.md`, `docs/design/cryengine_parity.md`, `docs/design/core_app_integration.md`, `docs/Implementation_Status.md`, this plan's execution record, and the project's existing SDD ledger if it tracks this slice. Replace historical statements that describe scalar/path values as arbitrary f64 with a dated distinction between historical behavior and the current canonical representation.

Commit the design and implementation in small steps on authorized `master`. Use no worktree, PR or force-push. After the final full gate, fetch `origin`, rebase only if required and reverify affected checks; push and require a clean tree, `0 0` ahead/behind and identical local/remote SHA. This is one bounded parity improvement, not completion of the overall CryENGINE goal.
