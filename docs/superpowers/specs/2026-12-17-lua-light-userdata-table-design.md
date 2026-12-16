# Lua Light Userdata Table Binding Design

**Date:** 2026-12-17
**Status:** Approved for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

Reference `CScriptSystem::ToAny` maps `LUA_TLIGHTUSERDATA` to `ANY_THANDLE` and stores `lua_topointer` verbatim (`ScriptSystem.cpp:1557-1560,1610-1615`). Break's table builder currently supports nil, bool, number, string, nested tables, generation-checked host handles and function references, but lightuserdata returns `BREAK_LUA_FAILED` during result traversal.

This is a type-representation gap in `break_lua_table`, not a request to expose arbitrary userdata or pointer dereferencing. Existing `BreakLuaHostHandle` is an Actor identity mechanism and is not interchangeable with the raw lightuserdata pointer.

## Approaches

### A. Preserve an opaque lightuserdata pointer through table binding (selected)

Add `BREAK_LUA_TABLE_LIGHTUSERDATA` after the existing enum values, with a `void *light_userdata` union member. Builder output and returned-table extraction preserve the exact pointer. The binding never dereferences it and does not own its lifetime.

### B. Convert lightuserdata to `BREAK_LUA_TABLE_HOST_HANDLE`

This would require a registry token and lose the pointer identity that the reference stores directly. It would also make Actor handles look like arbitrary lightuserdata, weakening their generation checks. Rejected.

### C. Wrap the pointer in a newly allocated full userdata

This changes the Lua type, allocation behavior and pointer identity. Returned values would no longer be lightuserdata. Rejected.

## Contract

- Append `BREAK_LUA_TABLE_LIGHTUSERDATA` after `BREAK_LUA_TABLE_FUNCTION`; existing numeric enum values and host-handle behavior remain unchanged.
- Add `void *light_userdata` to `BreakLuaTableValue.as`. It is an opaque, non-owning value copied by the table builder and `break_lua_table_node`.
- `break_lua_table_push_node` uses `lua_pushlightuserdata`. `break_lua_table_take_children` uses `lua_touserdata` for `LUA_TLIGHTUSERDATA` and tags the result accordingly.
- Pointer values are preserved exactly, including a host-provided non-NULL token used by the test. The binding does not dereference, validate, retain or free the pointee.
- No sandbox API to construct or dereference lightuserdata is added. Tests inject a value through the host builder, so the test proves representation, not a new script capability.
- Trusted-host table injection is an explicit exception to the older blanket claim that no host address enters Lua. Scripts can compare the value and `tostring` exposes its `%p` address. The host must not inject address-sensitive values and must keep the pointee valid for every Lua retention and later host use; the binding does not retain that lifetime. The instruction-budget sentinel remains unobservable. If address secrecy is required, this design is not suitable.
- Arbitrary full userdata continues to fail unless it is an existing validated host handle. Coroutine/thread values continue to fail, consistent with the reference. The scalar `BreakLuaValue` model is unchanged; this slice is only the bounded table API.

## TDD and verification

1. Add `table_call_round_trips_light_userdata`: build an input table containing a host-owned lightuserdata token, call the real module `echo`, and require the returned node to have the new type and exactly the same pointer. First observe compilation failure because the enum member is absent.
2. Implement enum/union storage, builder copy, Lua push and extraction. Review follow-up adds direct address-stringification and arbitrary full-userdata/thread rejection coverage. Require table tests **9/9**, including host-handle, function-reference and failure-atomicity behavior.
3. Run related Lua tests and Snowflake+ASan+UBSan focused checks, then full ordinary CTest and final contracts. The full total remains **684**; only the direct table count changes.
4. Request independent review of pointer identity/lifetime, enum compatibility, builder/extraction symmetry, full-userdata boundaries and unchanged failure semantics. Fix Critical/Important findings through failing tests before pushing `master`.
5. Update `lua_debug_binding.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md` without implying arbitrary userdata or a script pointer-construction API.

## Scope limits

No pointer dereference, pointer registry, userdata metatable, coroutine conversion or new script-facing constructor is added. The evidence is direct host/table/Lua behavior, not dynamic Cry comparison, native Windows/macOS or a production asset change.
