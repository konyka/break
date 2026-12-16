# Lua Table Number Float Representation Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

Reference `ScriptAnyValue` stores `ANY_TNUMBER` as `float` (`IScriptSystem.h:101-124`). Both automatic and typed `CScriptSystem::ToAny` number branches assign `(float)lua_tonumber(...)` (`ScriptSystem.cpp:1561-1563,1617-1621`), and `PushAny` pushes that stored float (`ScriptSystem.cpp:1511-1513`). Integer host constructors also explicitly convert to float.

Break's bounded table API exposes `f64 BreakLuaTableValue.as.n`, copies host doubles unchanged in `break_lua_table_add_node`, and extracts Lua numbers as double in `break_lua_table_take_children`. `docs/design/lua_debug_binding.md` therefore still lists table-number precision as a known difference. The separate scalar `BreakLuaValue` and module-path APIs are deliberately f64 and are not part of this gap.

## Approaches

### A. Canonicalize at both table entry points (selected)

Keep the public union member as f64, but store `(f64)(f32)value` when a host builder adds a number and when returned-table traversal extracts a Lua number. Every stored table number is therefore the exact widening of one float, matching the reference representation in both directions. No public layout, signature or enum changes.

### B. Convert only Lua results

This is the smallest change and directly matches `ToAny`, but host-provided doubles could still reach Lua without passing through the reference's float `ScriptAnyValue` representation. It leaves a known host-to-Lua difference. Rejected for this parity slice.

### C. Change the public member to f32

This makes the storage type explicit, but changes the public source contract and can affect callers, formatting and binary layout expectations. It is unnecessary because widening a canonical float back into the existing f64 member preserves the exact value. Rejected.

## Contract

- `BreakLuaTableValue.as.n` and the internal node union remain f64. Their stored NUMBER value is always `(f64)(f32)n`, not an arbitrary double.
- `break_lua_table_add_node` canonicalizes host NUMBER values before storage. Direct `break_lua_table_node` reads consequently return the widened float.
- `break_lua_table_take_children` canonicalizes every returned Lua NUMBER before adding it to scratch. Nested values use the same existing traversal path.
- `break_lua_table_push_node` continues to push the stored value. Because storage is canonical, host-to-Lua and Lua-to-host number representations agree with the reference.
- Conversion uses the same C floating conversion as the reference. No new finite/range validation, saturation, error code or allocation is introduced. This slice does not claim portable NaN payloads or new behavior for values outside float range.
- Integer and string table keys are unchanged. BOOL, STRING, TABLE, HOST_HANDLE, FUNCTION and LIGHTUSERDATA values, failure atomicity, instruction budgets and Lua stack discipline are unchanged.
- Scalar `BreakLuaValue`, `BreakLuaPathValue`, module number setters/getters, editor console values, protocols, production assets and Snowflake remain unchanged.

## TDD and verification

1. Add `table_builder_stores_reference_float_numbers`: insert `16777217.0` and `0.1` through the public builder and require direct node reads to return exactly `16777216.0` and `0.100000001490116119384765625`. These expected values are hand-derived, not computed by the production conversion.
2. Add `table_call_returns_reference_float_numbers`: a real Lua module returns `16777217`, `0.1` and `-16777219`; require `16777216.0`, the exact widened float for 0.1 and `-16777220.0`, plus an empty Lua stack. Run both before production changes and require two failures while the existing nine tests remain green.
3. Change only the two storage conversions and their public contract comment. Require table **11/11**, value **34/34**, module **28/28** in the ordinary and Snowflake+ASan+UBSan trees, without sanitizer/leak diagnostics.
4. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, followed by the existing **3/3** final contracts. Test-binary count stays within `test_break_lua_table`; CTest registration does not change.
5. Request independent review of both conversion directions, exact expected values, unchanged scalar behavior, failure atomicity and scope. Resolve Critical/Important findings before pushing `master`.

## Documentation and scope limits

Update `lua_debug_binding.md`, `lua_runtime.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`. Replace the current statement that table numbers retain extra double precision with the actual canonical-float contract; retain the separate scalar f64 distinction.

This closes only table NUMBER representation. It does not address arbitrary full userdata as script tables, partial traversal on conversion failure, dynamic Cry execution, native Windows/macOS or production assets. The overall CryENGINE parity goal remains active.
