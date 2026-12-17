# Lua Full Userdata Table References Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

Reference `CScriptSystem::ToAny` treats `LUA_TUSERDATA` like a table object: it allocates/obtains an `IScriptTable`, pushes the original value, and attaches it (`ScriptSystem.cpp:1569-1578`). `CScriptTable::Attach` stores a `lua_ref`, so the attached object retains its identity and Lua lifetime (`ScriptTable.cpp:73-80`). The reference's `ScriptAnyValue` also supports `ANY_TUSERDATA` through registry references.

Break currently accepts only generation-checked `BreakLuaHostHandle` full userdata and returns `BREAK_LUA_FAILED` for arbitrary full userdata. A raw `void *` would not be safe: the object can be garbage-collected, and it would not reproduce the reference's attached-object semantics.

## Approaches

### A. Dedicated bounded registry references (selected)

Append `BREAK_LUA_TABLE_USERDATA` with a `u32 userdata_ref` slot. Returned arbitrary full userdata is pinned with `luaL_ref` in a separate 16-slot table. The caller releases it with `break_lua_runtime_unref_userdata`. Argument nodes resolve the slot back to the original full userdata before the script runs. This preserves identity without exposing a raw pointer or conflating it with Actor handles.

### B. Raw non-owning `void *`

This is simple but provides no GC/lifetime guarantee and cannot be used safely after the original table/module is released. Rejected.

### C. Treat arbitrary full userdata as an empty table or `BreakLuaHostHandle`

An empty table loses object identity and metatable behavior. An Actor host handle has different generation/token semantics and is not an arbitrary full-userdata object. Both are rejected.

## Contract

- Append `BREAK_LUA_TABLE_USERDATA` after `BREAK_LUA_TABLE_LIGHTUSERDATA`; existing enum values and all other type behavior remain unchanged. Add `u32 userdata_ref` to public/internal unions and permit the new upper enum bound.
- `#define BREAK_LUA_MAX_USERDATA_REFS 16u`. Slots are independent of `BREAK_LUA_MAX_FN_REFS` and host-handle slots. `lua_close` releases remaining registry references wholesale.
- On `LUA_TUSERDATA`, first retain the existing host-handle path. A valid `BreakLuaHostHandle` still becomes `BREAK_LUA_TABLE_HOST_HANDLE`. A host-metatable value with stale/invalid registry identity still fails instead of being downgraded to arbitrary userdata.
- Otherwise pin the original full userdata with `luaL_ref` and return `BREAK_LUA_TABLE_USERDATA`. Each returned occurrence gets its own slot, including repeated references to the same object; the slot is caller-owned.
- `break_lua_runtime_unref_userdata(runtime, ref)` releases the registry reference and marks the slot free. NULL runtime maps to `INVALID`, non-owner to `REJECTED`, and out-of-range/free/double-unref to bounded `INVALID`, matching `unref_function`.
- A `BREAK_LUA_TABLE_USERDATA` argument node must name a used slot. It reaches Lua as the original full userdata. A released/out-of-range ref fails with `BREAK_LUA_INVALID` before the module runs and preserves the previous output.
- Capacity exhaustion returns `BREAK_LUA_OVERLOAD`; `luaL_ref` allocation failure returns `BREAK_LUA_OOM`. Every reference pinned during a failed call is released, previous output is restored, and the Lua stack is empty. Successful-prefix references remain caller-owned.
- Scalar `BreakLuaValue` continues to reject arbitrary full userdata. No script constructor, raw `void *`, metatable creation or public `lua_State` exposure is added. Test-only environment injection supplies objects.

## Scope of parity

This delivers the full-userdata attached-object representation, identity, reference lifetime and round-trip behavior needed by the bounded table API. It does not implement every `IScriptTable` method, metatable lookup or remote-proxy behavior. Native Lua code receiving the original object can compare it and invoke its existing metamethods under the runtime's existing sandbox rules.

## TDD and verification

1. Change the direct full-userdata test to require success: returned `v` is `BREAK_LUA_TABLE_USERDATA`; put the same ref in argument fields `a` and `b`, and a real `same` function proves `a == b` in Lua. Release the ref, require double-unref `INVALID`, and prove a released argument ref fails `INVALID` before Lua with previous output preserved and an empty stack. Keep all thread-prefix and nested assertions unchanged. Expected table **13/13** after adding the capacity/OOM test below.
2. Add `table_full_userdata_ref_capacity_and_oom_roll_back`: inject 17 distinct full userdata values, require the 17th ref to produce `OVERLOAD` with previous output and zero used refs. Then sweep allocation budgets through the first success; every OOM leaves previous output, zero used refs and an empty stack, and the eventual success can be released. Use a test-only used-ref counter with no production symbol.
3. Require ordinary table **13/13**, value **34/34**, module **28/28**, then identical Snowflake+ASan+UBSan results with no sanitizer/leak diagnostics. Confirm production `break_lua` exports no test-hook symbol.
4. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, then **3/3** final contracts. Obtain independent review of identity/lifetime, stale-host handling, slot reuse, rollback, GC safety and test-hook isolation before pushing `master`.

## Documentation and scope limits

Update `lua_debug_binding.md`, `lua_runtime.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`. Replace claims that arbitrary full userdata is always rejected with the precise table-vs-scalar distinction and reference ownership contract.

This does not deliver all `IScriptTable` methods, script-side constructors, arbitrary host-pointer access, dynamic Cry execution, native Windows/macOS or production assets. The overall CryENGINE parity goal remains active.
