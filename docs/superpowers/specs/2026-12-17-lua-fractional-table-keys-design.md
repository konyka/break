# Lua Fractional Table Number Keys Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

Reference `CScriptTable::MoveNext` accepts every `LUA_TNUMBER` key and assigns `iter.nKey = (int)lua_tonumber(L, -1)` (`ScriptTable.cpp:451-455`). Thus a finite fractional key is truncated toward zero; it is not rejected merely for being fractional.

Break currently accepts a numeric key only when `lua_isinteger` is true and otherwise returns `BREAK_LUA_FAILED`. The existing `[1.5]` fixture proves that failure but leaves this number-key representation difference unresolved.

## Approaches

### A. Convert non-integer numeric keys within C `int` range (selected)

Keep the existing `lua_isinteger` path unchanged. For other numeric keys, read `lua_tonumber`, require a finite value in `[-2147483648, 2147483647]`, cast to `i32`, and widen to the existing `i64 integer_key`. This matches the reference's C `int` truncation for all inputs with defined behavior while avoiding NaN/Inf and out-of-range conversions.

### B. Reject every non-integer key

This is the current behavior and preserves failure atomicity, but does not match the reference's ordinary fractional-key conversion. Rejected.

### C. Convert without a range check or use string keys

An unchecked float-to-int cast has undefined behavior for NaN/Inf and out-of-range values. Stringifying a numeric key changes its type and identity. Both are rejected.

## Contract

- If `lua_isinteger(L, -2)` is true, preserve the existing `lua_tointeger` to `i64` conversion, including values outside C `int` range.
- Otherwise, when `lua_type(L, -2) == LUA_TNUMBER`, require `isfinite(number)` and `number >= -2147483648.0` and `number <= 2147483647.0`. Set `integer_key = (i64)(i32)number` and `key_is_integer = true`. C truncation is toward zero, so `1.5 -> 1` and `-1.5 -> -1`.
- Non-number, NaN, Inf and out-of-C-`int`-range keys retain `BREAK_LUA_FAILED` and previous-output rollback. The range restriction is a safety boundary because the reference has no defined behavior for those conversions; no parity is claimed for them.
- `BreakLuaTableNodeInfo.key_is_integer` now means an integer key after this conversion, not necessarily the original Lua integer subtype. Host builder input already uses `i64` and is unchanged.
- Existing node creation, duplicate-key behavior, canonical f32 values, thread early termination, function/lightuser data handling, string keys, failure rollback and empty-stack guarantees remain unchanged.

## TDD and verification

1. Add `table_call_converts_fractional_number_keys` and an `integer_child` lookup helper:
   - A real module returns `{[1.5]=1, [-1.5]=2}`. Require OK, three nodes including root, key `1` with value `1` and key `-1` with value `2`, independent of sibling order, plus an empty stack.
   - Move the previous `[1.5]` rejection fixture to this success test. The old implementation fails the new call, producing **11 passed, 1 failed, 12 total**.
   - After clearing the output and installing the marker again, require `[1/0]` and `[1e20]` to fail atomically with the marker and an empty stack.
2. Implement the bounded numeric-key conversion and public comment. Require ordinary table **12/12**, value **34/34**, module **28/28**, then identical Snowflake+ASan+UBSan results with no sanitizer/leak diagnostics.
3. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, then **3/3** final contracts. Obtain independent review of truncation, range boundaries, sibling-order independence and unchanged rollback before pushing `master`.

## Documentation and scope limits

Update `lua_debug_binding.md`, `lua_runtime.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md` with the reference cast, exact truncation, safe range and unchanged error behavior.

This closes only finite fractional number-key conversion. Arbitrary full userdata, other key types, dynamic Cry, native Windows/macOS and production assets are outside this slice. The overall CryENGINE parity goal remains active.
