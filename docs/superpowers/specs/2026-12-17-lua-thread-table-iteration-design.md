# Lua Thread Table Iteration Termination Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

Reference `CScriptSystem::ToAny` returns false for `LUA_TTHREAD`. More importantly, `CScriptTable::MoveNext` (`ScriptTable.cpp:427-470`) calls `EndIteration` whenever `PopAny` fails, so conversion failure ends the current table's iteration and preserves already returned entries instead of failing the whole table call.

Break's `break_lua_table_take_children` currently returns `BREAK_LUA_FAILED` for a thread. Its direct test also requires call-level failure and preservation of the previous output. This leaves the documented traversal difference unresolved even though scalar `ToAny` rejection itself agrees with the reference.

## Approaches

### A. End only the current table on `LUA_TTHREAD` (selected)

Add a dedicated `LUA_TTHREAD` branch that pops the thread value and its current iteration key, then returns `BREAK_LUA_OK` from the current `break_lua_table_take_children` invocation. Entries already added to scratch are committed, later siblings in that table are not visited, and a parent table continues after the nested value. Popping both values is required: leaving the key above the parent table value makes the parent's next `lua_next` raise `invalid key to 'next'`.

### B. Treat every conversion failure as end-of-iteration

This would hide arbitrary full userdata, stale host handles, invalid keys and other failures that Break deliberately reports. It would also turn capacity, OOM and budget errors into partial success. Rejected; only thread has direct reference evidence in this slice.

### C. Add an opt-in reference-traversal API

A second API would preserve the old behavior but leave the existing table binding different from the reference by default and duplicate the call surface. Rejected for this narrow parity fix.

## Contract

- On `LUA_TTHREAD`, execute `lua_pop(L, 2)` to remove the thread value and its current iteration key, then return `BREAK_LUA_OK` from the current table traversal. The thread itself is never added to the result.
- Nodes inserted before the thread are committed with `BREAK_LUA_OK`; later siblings in that same table are skipped. The previous output is replaced by this successful prefix rather than preserved as it is on failure.
- For a nested table, only that nested traversal ends. Its valid prefix is retained, then the parent resumes and can add later siblings. Stack use remains bounded and the public call ends with an empty Lua stack.
- Arbitrary full userdata still follows existing host-handle validation and fails atomically. Invalid key types, stale handles, unsupported values other than thread, string/node/depth overflow, allocation failure, instruction-budget trips and Lua call errors retain their existing error codes and rollback behavior.
- Scalar `BreakLuaValue` continues to reject thread. No coroutine library, thread constructor, userdata metatable or new public API is added. Test-only module-environment injection supplies the thread.
- Function references pinned by a successful prefix remain owned by the caller under existing rules; failure-only rollback is not invoked. Table NUMBER canonical f32 and lightuserdata behavior remain unchanged.

## TDD and verification

1. Extend `table_call_rejects_full_userdata_and_threads_atomically` into `table_call_rejects_full_userdata_and_stops_at_threads`:
   - Keep the existing arbitrary-full-userdata `BREAK_LUA_FAILED`, marker preservation and empty-stack assertions unchanged.
   - Add `thread_prefix`, returning `{[1]=1, [2]=thread_userdata, [3]=3, [4]=4}`. The vendored Lua runtime visits keys `3`, `1`, then `2`; raw table inspection must additionally prove key `4` follows the thread. Require OK and the actual prefix `3=3, 1=1`, with both the thread and post-thread `4=4` absent, three total nodes including root and an empty stack. A skip-thread-and-continue mutation must expose the missing early-termination check by including `4=4`. On the old implementation the call fails with `BREAK_LUA_FAILED`, giving **10 passed, 1 failed, 11 total**.
   - Add `thread_nested`, returning `{first=7, child={[1]=1, [2]=thread_userdata, [3]=3}, last=8}`. Require `first=7`, the actual nested prefix `3=3, 1=1`, `last=8`, six total nodes including root and an empty stack.
2. Add only the dedicated thread branch. Require ordinary table **11/11**, value **34/34**, module **28/28**, then identical Snowflake+ASan+UBSan results with no sanitizer/leak diagnostics.
3. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, then **3/3** final contracts. Obtain independent review of early termination, nested stack behavior, successful-prefix ownership and unchanged failure paths before pushing `master`.

## Documentation and scope limits

Update `lua_debug_binding.md`, `lua_runtime.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`. Replace blanket claims that table calls reject thread with the precise scalar-vs-table distinction and the successful-prefix contract.

This closes only thread-triggered early iteration termination. Arbitrary full userdata still is not a Cry-style attached script table, fractional keys and other unsupported types retain current behavior, and no dynamic Cry, native Windows/macOS or production-asset evidence is added. The overall CryENGINE parity goal remains active.
