# Lua Scalar Full-Userdata Registry References Design

**Date:** 2026-12-17
**Status:** Selected under auto-continuation for a bounded TDD slice of the active CryENGINE parity goal

## Current gap and evidence

Reference `CScriptSystem::ToAny` attaches `LUA_TUSERDATA` as an object, rather than extracting its payload pointer; `CScriptTable::Attach` retains a Lua registry reference. The existing table design records the source-derived comparison (`ScriptSystem.cpp:1569-1578`, `ScriptTable.cpp:73-80`). This slice preserves that identity and lifetime in scalar calls; it does not claim byte-compatible Cry data structures.

`BreakLuaValue` currently accepts nil, bool, number, bounded string, generation-checked host handles and opaque lightuserdata. `break_lua_take_value` rejects arbitrary full userdata, and neither `BreakLuaCallOpCtx` nor `BreakLuaCallRefOpCtx` records newly pinned userdata. The table path already has 16 independent `user_refs` slots, explicit `break_lua_runtime_unref_userdata`, and failure-only rollback. The public scalar representation is the remaining gap.

The existing scalar failure contract is important: after admission, return slots are NIL-prefilled; conversion of later results may leave earlier non-userdata values written. This slice does not silently replace that behavior with whole-buffer transactional output. It additionally guarantees that no userdata reference rolled back after failure remains exposed in a return slot. Table-call failure continues to restore its previous output tree.

## Approaches

### A. Shared internal userdata pin/rollback transaction (selected)

Append `BREAK_LUA_VALUE_USERDATA` and a `u32 userdata_ref` union member. Add an internal, zero-initialised transaction containing at most 16 newly occupied slot indices. Both scalar entry points use it while extracting returns. A shared pin helper also serves the existing table path, and a shared release helper uses the protected `BREAK_LUA_OP_UNREF_FN` dispatch.

This retains the original object and metatable, exposes no payload address, covers both call entry points, and avoids duplicating slot/rollback logic. It uses the existing explicit-release and stale-slot model rather than introducing generations that the table API does not have.

### B. Independent scalar slot table and cleanup

Scalar calls could have their own slot array and release loops. This would isolate the code but create another capacity, ownership and OOM contract to test and keep consistent with table calls. Rejected as unnecessary duplication.

### C. Raw `void *` or `BreakLuaHostHandle`

A payload pointer does not preserve full-userdata identity or keep the Lua object alive. Actor host handles have generation/token semantics and cannot stand in for arbitrary userdata. Both are rejected.

## Architecture and data flow

- Append `BREAK_LUA_VALUE_USERDATA` after `BREAK_LUA_VALUE_LIGHTUSERDATA`; existing enumerator values stay unchanged. Add `u32 userdata_ref` to `BreakLuaValue.as`.
- Keep `BREAK_LUA_MAX_USERDATA_REFS == 16u` and its runtime `user_refs`/`user_ref_used` arrays shared between scalar and table values. Function references and host-handle capacities remain independent.
- An internal `BreakLuaUserdataTxn` records slots pinned by one scalar call. `BreakLuaCallOpCtx` and `BreakLuaCallRefOpCtx` each own one, zero-initialised with the operation context. It is not public ABI.
- Change internal `break_lua_take_value` to accept an optional transaction. Non-NULL enables arbitrary-full-userdata pinning; NULL retains the existing host-handle-only scalar classification needed by table conversion.
- A shared pin helper accepts an explicit absolute Lua stack index and a transaction, finds a free slot before allocation, duplicates the indexed value, and calls `luaL_ref`. Only after a successful return does it mark the slot used, append the slot to the transaction and write the public handle. No slot is recorded before an allocation that can longjmp.
- `break_lua_push_value` resolves `BREAK_LUA_VALUE_USERDATA` against a used slot and `lua_rawgeti` restores the original object. Out-of-range/free/double-released handles return `INVALID`; they are not pointers and are not dereferenced.
- `break_lua_runtime_call` and `break_lua_runtime_call_ref` release every newly pinned slot whenever protected dispatch fails, including longjmp OOM. On that failure, any output slots carrying newly pinned userdata are reset to NIL before returning. Successful calls transfer ownership of each returned occurrence to the caller and never automatically unref it.
- `break_lua_table_take_children` passes NULL to `break_lua_take_value` and retains its explicit `FAILED`-only fallback to the shared userdata pin helper. Valid host handles therefore still become table host handles; a matching host metatable with stale/invalid identity returns its original non-OK error (currently `STALE` for stale registry identity) rather than falling back. Other scalar conversion failures still propagate. Its existing transaction field can use the shared transaction type without changing public table layout or successful-prefix behavior.

## Conversion and error contract

1. **Arbitrary full userdata:** with a scalar transaction, pin the original object, tag the result `BREAK_LUA_VALUE_USERDATA`, and retain its existing metatable. Repeated occurrences get separate caller-owned slots. Arguments with the same ref resolve to the same Lua object, so identity comparison succeeds.
2. **Host handles:** a valid host-handle full userdata remains `BREAK_LUA_VALUE_HOST_HANDLE`. A matching host metatable whose registry identity is stale or invalid preserves the original non-OK error (currently `STALE` for stale registry identity); it never becomes arbitrary userdata.
3. **Lifetime:** the caller releases successful refs through `break_lua_runtime_unref_userdata`. NULL runtime maps to `INVALID`, non-owner to `REJECTED`, and out-of-range/free/double unref to `INVALID`. Runtime destruction releases remaining registry objects wholesale. Released numeric handles must not be retained across later slot reuse; no new generation semantics are claimed.
4. **Capacity and OOM:** the 17th simultaneously live scalar/table ref returns `OVERLOAD`. Allocation failure, including after earlier refs have been pinned, returns `OOM`; all newly pinned refs are released. Scalar post-admission return slots obey the NIL-prefill contract and contain no ref released by rollback; table output remains its previous tree.
5. **Unchanged behavior:** tables/functions/threads keep their existing scalar failure classification; strings and f64 numbers, lightuserdata, instruction-budget sentinels, Lua error mapping, stack restoration, owner checks, and pre-admission untouched-return behavior do not change. No scalar function refs or thread support is introduced.
6. **Editor:** `BREAK_LUA_VALUE_USERDATA` is an explicitly non-representable console result, just like host handles and lightuserdata. It emits only the bounded `result not representable` diagnostic, not a payload address. The editor releases every successful userdata ref held in its print-capture and single-result buffers after inspection, not only the displayed result.

No public `lua_State`, script-side full-userdata constructor, pointer dereference, metatable-creation API, network protocol or Snowflake change is added. Tests alone inject userdata into module environments through the existing test hook.

## TDD and verification

### Direct scalar tests

Add two tests to `test_break_lua_value.c`, bringing that executable from 35 to 37 cases:

- `call_round_trips_full_userdata_and_manages_references`: use a real module to return an injected arbitrary full userdata through both name-based and pinned-function calls; compare original identity by passing the returned ref back into Lua. Exercise explicit unref, double-unref `INVALID`, stale arguments rejected before Lua, scalar post-admission NIL returns, empty Lua stack and zero used refs. Retain direct valid/stale host-handle coverage, thread rejection, lightuserdata identity and instruction-budget sentinel tests.
- `scalar_full_userdata_capacity_and_oom_roll_back`: return 17 distinct objects and require bounded `OVERLOAD`, zero used refs, no stale returned refs and an empty stack. Sweep allocation budgets through first success for both scalar entry points; every `OOM` must leave zero used refs, no released ref in outputs and an empty stack. A final successful ref must be releasable. Tests must observe an actual OOM and success, not just finish the loop.

First obtain RED from the missing enum/member and the direct behavior before implementation. Revert or narrowly mutate the new conversion/rollback to demonstrate that the tests fail for the intended reason; do not use unrelated existing failures as RED evidence.

### Editor and regression gates

- Add one real editor-console test using an injected full userdata; expect the same bounded non-representable diagnostic with no `0x` address and release the ref. Editor cases increase from 39 to 40. Add the new enum to its exhaustive switch explicitly.
- Ordinary and Snowflake+ASan+UBSan focused runs: value **37/37**, table **13/13**, module **28/28** (78/78 combined), editor **40/40**, with no sanitizer/leak diagnostics. Keep the existing production test-hook isolation check.
- After independent review, rebuild `build-predict` and run complete CTest, expecting the existing **684 registered tests, 0 failures, 4 configuration skips**, followed by `test_core_app_contract_compat`, `test_core_app_naming_contract`, and `test_source_encoding` (**3/3**). Counts are expectations to verify, not claims made before execution.
- Commit only after implementation, documentation and review are complete; fetch, rebase if needed, rerun affected gates after any change, push `origin master`, and verify clean status, zero ahead/behind and identical local/remote SHAs.

## Documentation and limits

Update `break_lua.h` and the internal comments that describe the old scalar rejection. Synchronize `lua_runtime.md`, `lua_debug_binding.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md` with actual RED/GREEN counts, independent review and final gates. The implementation plan and SDD progress record retain command-level evidence.

This closes scalar identity/lifetime marshalling only. It does not implement every `IScriptTable`/`ScriptAnyValue` behavior, arbitrary pointer access, script userdata construction, dynamic Cry execution, native Windows/macOS or real-GPU acceptance. It does not assert completion of the broader CryENGINE parity goal.
