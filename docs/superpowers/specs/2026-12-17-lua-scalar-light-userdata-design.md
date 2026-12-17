# Lua Scalar Light Userdata Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

Reference `CScriptSystem::ToAny` maps `LUA_TLIGHTUSERDATA` to `ANY_THANDLE` and stores `lua_topointer` verbatim (`ScriptSystem.cpp:1557-1560,1610-1615`). `PushAny` emits the same pointer with `lua_pushlightuserdata` (`ScriptSystem.cpp:1508-1510`).

Break's bounded table already preserves lightuserdata. Scalar `BreakLuaValue`, however, supports only nil/bool/number/string/host-handle, so the same value cannot pass through `break_lua_runtime_call`. This is a scalar representation gap, not a request for full-userdata ownership or pointer dereferencing.

## Approaches

### A. Preserve an opaque scalar lightuserdata pointer (selected)

Append `BREAK_LUA_VALUE_LIGHTUSERDATA` after `BREAK_LUA_VALUE_HOST_HANDLE` and add `void *light_userdata` to the scalar union. Push with `lua_pushlightuserdata` and extract with `lua_touserdata`. This directly matches the reference representation with no allocation or registry.

### B. Convert to `BreakLuaHostHandle`

Actor handles have generation/token semantics and are not arbitrary lightuserdata. A registry conversion would lose the exact pointer identity. Rejected.

### C. Wrap in full userdata

This changes Lua type, allocation behavior and identity, and introduces metatable/lifetime requirements that lightuserdata does not have. Rejected.

## Contract

- Append the enum after `BREAK_LUA_VALUE_HOST_HANDLE`; existing numeric enum values and `BreakLuaHostHandle` behavior remain unchanged.
- Add `void *light_userdata` to `BreakLuaValue.as`. It is an opaque, non-owning identity copied verbatim; the binding does not dereference, validate, retain or free the pointee.
- `break_lua_push_value` uses `lua_pushlightuserdata`. `break_lua_take_value` uses `lua_touserdata` and tags the result `BREAK_LUA_VALUE_LIGHTUSERDATA`.
- Trusted-host injection of non-sensitive values is an explicit exception to the older blanket no-host-address wording. Lua can compare and stringify the address; the host must keep the pointee valid throughout Lua retention and later host use. Budget sentinel behavior remains unchanged.
- Arbitrary full userdata and threads remain unrepresentable by scalar `BreakLuaValue` and fail as before. Table-specific full-userdata registry references and lightuserdata handling remain separate.
- No script constructor, pointer registry, metatable, public `lua_State`, protocol, production asset or Snowflake change is added.

## TDD and verification

1. Add `call_round_trips_light_userdata` to `test_break_lua_value.c`: pass a host-owned non-NULL token to the real scalar `echo` module and require the returned enum and exact pointer identity, plus an empty Lua stack. First observe compile RED because the enum and union member do not exist.
2. Implement enum/union storage and push/take conversion. Require ordinary value **35/35**, table **13/13**, module **28/28**, then identical Snowflake+ASan+UBSan results with no sanitizer/leak diagnostics.
3. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, then **3/3** final contracts. Obtain independent review of pointer identity/lifetime, enum compatibility, scalar-vs-table boundaries and unchanged failure paths before pushing `master`.

## Documentation and scope limits

Update `break_lua.h`, `lua_runtime.md`, `lua_debug_binding.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md` with the scalar lightuserdata exception and its safety contract, replacing blanket scalar exclusions.

This does not add arbitrary full userdata to scalar calls, script pointer construction, pointer dereferencing, dynamic Cry execution, native Windows/macOS or production assets. The overall CryENGINE parity goal remains active.
