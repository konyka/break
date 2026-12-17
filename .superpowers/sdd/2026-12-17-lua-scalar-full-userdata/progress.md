# SDD ledger — plan: docs/superpowers/plans/2026-12-17-lua-scalar-full-userdata.md

Setup: direct `master` work explicitly authorized by the ongoing user goal; no new worktree, PR or force-push. Base for Task 1: `6aa500df2ab4248fd4ef778b039c9f84dacc721f`. Design `b85abb98` and plan `6aa500df` are committed. Pre-flight scan found no inter-task contradiction or mandated test/review defect. Auto mode selects Subagent-Driven execution; no approval prompt is needed.

## Task 1 — scalar full userdata

### TDD RED

The identity test catches removal/failure of arbitrary-userdata pin conversion and stale-argument rejection. The capacity/OOM test catches exceeded shared-slot bounds, missing rollback after conversion failure or allocator longjmp, exposed rolled-back handles, leaked successful refs, and stack imbalance. Both tests use real `break_lua_runtime_call` / `break_lua_runtime_call_ref` dispatches and test-only VM fixture injection.

Compile RED command:

```sh
cmake --build build-predict -j16 --target test_break_lua_value
```

Actual result: exit 2. The compiler reported `BREAK_LUA_VALUE_USERDATA` undeclared at test lines 316 and 379 and no anonymous-union member `userdata_ref` at lines 317, 318, 323, and 384. `break_lua_test` itself built; `test_break_lua_value.c.o` failed to compile. Full captured output: `/tmp/lua-scalar-task1-compile-red.log`.

After adding only the public enum and union member, behavioral RED commands:

```sh
cmake --build build-predict -j16 --target test_break_lua_value
./build-predict/test_break_lua_value
```

Actual result: build succeeded; test executable exited 1 with **35 passed, 2 failed, 37 total**. Test 3 `call_round_trips_full_userdata_and_manages_references` failed at line 314 because `break_lua_runtime_call(...source...) != BREAK_LUA_OK`; test 4 `scalar_full_userdata_capacity_and_oom_roll_back` failed at line 414 because the 17-result call did not return `BREAK_LUA_OVERLOAD`. All 35 pre-existing cases passed. Full captured outputs: `/tmp/lua-scalar-task1-behavioral-red-build.log` and `/tmp/lua-scalar-task1-behavioral-red.log`.

### GREEN and OOM fixture isolation

The first implementation build caught a C field-access error (`out->userdata_ref`); the actual public union access is `out->as.userdata_ref`, which is the access used by the brief's supplied assertions. The next build succeeded, identity/table/module/handle behavior passed, but the original single-runtime capacity/OOM test reported `saw_oom is false` twice (36 passed, 2 failed assertions, 37 total).

Root cause was verified in `engine/external/lua/lauxlib.c`: `luaL_unref` links released references into the registry free list, and `luaL_ref` reuses those entries with raw accesses when the list is nonempty. After the capacity call (or a successful pair call), subsequent pair calls can complete without a growing allocation; budget zero then succeeds, so another sweep on the same VM cannot reliably observe OOM. The supplied sweep and all of its assertions remain unchanged. `run_scalar_userdata_oom_sweep` now gives the name-based and ref-based sweeps independent freshly loaded VMs, while the capacity case retains its own VM. This preserves real pin-path OOM coverage and avoids weakening the test with synthetic Lua allocations.

Final focused commands:

```sh
cmake --build build-predict -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module test_break_lua_handle
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_break_lua_value|test_break_lua_table|test_break_lua_module|test_break_lua_handle)$'
./build-predict/test_break_lua_value
./build-predict/test_break_lua_table
./build-predict/test_break_lua_module
./build-predict/test_break_lua_handle
```

Actual GREEN: build succeeded; CTest **4/4 passed, 0 failed**. Direct deterministic counts: value **37/37**, table **13/13**, module **28/28**, handle **4/4** (82/82 focused cases total). Captured outputs: `/tmp/lua-scalar-task1-green-build.log`, `/tmp/lua-scalar-task1-green-ctest.log`, `/tmp/lua-scalar-task1-oom-isolated-value.log`, `/tmp/lua-scalar-task1-green-table.log`, `/tmp/lua-scalar-task1-green-module.log`, and `/tmp/lua-scalar-task1-green-handle.log`.

### Mutation checks and exact restoration

Pre-mutation evidence was saved with:

```sh
git diff > /tmp/lua-scalar-full-userdata-task1.patch
```

1. Conversion mutation: replaced the arbitrary-userdata pin/error/tag propagation with `return BREAK_LUA_FAILED`, rebuilt `test_break_lua_value`, and ran it. Actual result: exit 1, **35 passed, 2 failed, 37 total**. The identity test failed at its first `source` call (`!= BREAK_LUA_OK`), and the capacity/OOM test failed because `many` did not return `BREAK_LUA_OVERLOAD`. Output: `/tmp/lua-scalar-task1-mutation-conversion.log`. Restored the `BreakLuaError err` declaration, `break_lua_pin_userdata(..., &out->as.userdata_ref)`, error propagation, userdata tag, and `BREAK_LUA_OK` return with an exact edit.
2. Rollback mutation: changed only the cleanup condition to `if (false && returns[i].type == BREAK_LUA_VALUE_USERDATA)`, rebuilt, and ran it. Actual result: exit 1, **36 passed, 1 failed, 37 total**; identity remained OK and the 17-result capacity case failed at `results[i].type != BREAK_LUA_VALUE_NIL`, demonstrating exposure of a rolled-back ref. Output: `/tmp/lua-scalar-task1-mutation-rollback.log`. Restored the original condition with an exact edit.

After both restorations, `git diff > /tmp/lua-scalar-task1-restored.patch && cmp -s /tmp/lua-scalar-full-userdata-task1.patch /tmp/lua-scalar-task1-restored.patch` exited 0: the complete tracked diff matched the saved pre-mutation diff exactly. The Step 5 build/CTest gate then passed **4/4**, and direct value output passed **37/37**. Outputs: `/tmp/lua-scalar-task1-final-green-build.log`, `/tmp/lua-scalar-task1-final-green-ctest.log`, `/tmp/lua-scalar-task1-final-green-value.log`.

### Spec and quality self-review

- Public compatibility: `BREAK_LUA_VALUE_USERDATA` is appended after `BREAK_LUA_VALUE_LIGHTUSERDATA`; existing enumerator order, scalar f64/string/bool/NIL/lightuserdata paths, host-handle resolution, and pre-admission early returns are unchanged. The union gains only `u32 userdata_ref`.
- Metatable stack balance: the original result index is made absolute before pushes. A present value metatable plus the host metatable are popped together; when no value metatable exists, only the host lookup value is popped. Pinning therefore sees the original stack shape and duplicates the original userdata, including the table caller's `-1` index.
- Host classification: exact host-metatable matches always run the original resolver and return its error. Only absent/nonmatching metatables fall back to arbitrary userdata when a transaction exists; table conversion passes NULL and retains its `FAILED`-only pin fallback.
- OOM/longjmp rollback: free-slot lookup happens before allocation. Assignment to `user_refs`, `user_ref_used`, and transaction recording occur only after `luaL_ref` returns. A longjmp therefore cannot expose a partially recorded slot. Once protected dispatch returns an error, the caller-stack transaction remains available; all recorded slots are cleared and released through the allocation-free protected `luaL_unref` path. Output userdata tags are zeroed before release, while non-userdata prefix values remain as previously converted. Success transfers all refs to the caller.
- Shared ownership/capacity: both scalar contexts and the table context use the same 16-slot runtime arrays and transaction type. The 17th pin returns OVERLOAD before allocation. Successful occurrences receive independent refs; argument push validates bounds and used state before `lua_rawgeti`.
- Table behavior: the shared release helper is called only after the existing output-tree swap rollback, preserving the old tree and its prior ownership. Focused table tests, including capacity/OOM and successful-prefix cases, pass unchanged.
- Scope/diff: no script constructor, raw userdata address, public `lua_State`, Snowflake/network change, editor change, or unrelated source edit appears in the diff. Every successful test ref and function ref is released. `git diff --check` reports no errors.

No reviewer/Agent tool is exposed to this subagent, so independent SDD spec/quality review remains a coordinator follow-up; the checklist above is the requested direct self-review of the actual diff.
