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

### Independent task review and completion

Reviewer `agent-886` returned Spec compliant and Task quality Approved, with no Critical/Important/Minor findings. It independently checked Lua `lauxlib.c:681` and confirmed the registry freelist rationale for the per-sweep fresh VMs. Its ⚠️ items were resolved by the controller against the actual behavioral-RED log (35 passed/2 failed), final focused CTest log (4/4), direct authorized-master git history/status, and deferred remote identity verification; no implementation gap resulted.

Task 1: complete (commits 6aa500d..840ad5c, review clean)
Task 2 base: 840ad5c56ac68e99dbf4bbfb451e9a46c6592531

## Task 2 — editor ownership and bounded result handling

### TDD RED

Base: `840ad5c56ac68e99dbf4bbfb451e9a46c6592531` on the authorized direct `master` checkout. The editor regression was added before the release helper. Its assertions require one bounded `error: console: result not representable` line, no address text, zero owned userdata refs, and a balanced Lua stack.

The initial command was:

```sh
cmake --build build-predict -j16 --target test_editor_lua && ./build-predict/test_editor_lua
```

It exited 2 before running tests because this build promotes the expected unhandled-enum switch warning to an error. A temporary empty `BREAK_LUA_VALUE_USERDATA` switch arm was used only to expose the runtime behavior. The same command then built and exited 1 with **39 passed, 1 failed, 40 total**; the new case failed `f.sink.count != 1u` at line 1328 because no result diagnostic was emitted.

The brief's direct-environment fixture could not reach scalar conversion: `break_lua_stage_impl` creates a fresh environment on every console reload and preserves only its `state` table. This was confirmed in `engine/src/script/break_lua_module.c:182-202` and by the existing host-handle/lightuserdata editor fixtures. The new fixture therefore stores the same zero-size full userdata in `state.pending_full_userdata` and returns that persistent field; every behavioral assertion from the brief remains unchanged. With result classification added but no editor release, the command again exited 1 with **39/40**, now failing `break_lua_test_userdata_ref_count(runtime) != 0u` at line 1333. This independently observed the ownership RED after the diagnostic RED.

### GREEN and regressions

After adding the editor-local release helper and both buffer cleanup calls:

```sh
cmake --build build-predict -j16 --target test_editor_lua
./build-predict/test_editor_lua
./build-predict/test_break_lua_handle
```

Actual direct output: editor **40 passed, 0 failed, 40 total**; ordinary handle **4 passed, 0 failed, 4 total**.

Snowflake sanitizer commands:

```sh
cmake --build build-aoi-asan -j16 --target \
  test_break_lua_value test_break_lua_table test_break_lua_module \
  test_break_lua_handle test_editor_lua
for test in test_break_lua_value test_break_lua_table test_break_lua_module \
            test_break_lua_handle test_editor_lua; do
  ASAN_OPTIONS=detect_leaks=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "./build-aoi-asan/$test" || exit 1
done
```

`build-aoi-asan` has `BREAK_ENABLE_SNOWFLAKE=ON`, `CMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer`, and matching linker sanitizer flags. Actual direct output: value **37/37**, table **13/13**, module **28/28** (combined **78/78**), handle **4/4**, editor **40/40**. All executables exited 0 with no ASan, UBSan, or leak diagnostic.

Test-hook isolation commands:

```sh
nm build-predict/libbreak_lua.a | grep break_lua_test_userdata_ref_count && exit 1 || true
nm build-predict/libbreak_lua_test.a | grep ' T break_lua_test_userdata_ref_count'
```

The production-archive pipeline produced no match and exited 0 through its expected no-match path. The test archive produced exactly `0000000000001906 T break_lua_test_userdata_ref_count`.

### Self-review

- The helper releases only `BREAK_LUA_VALUE_USERDATA` slots and zeroes each released value. It runs after the complete print buffer has been processed and after the single result has been processed, before function-ref cleanup.
- Failed scalar calls retain Task 1 rollback ownership; the result helper runs only on the `eval_ok` result-fetch path. The print helper sees NIL-prefilled output after admitted call failures, so rolled-back refs are not double-released.
- `BREAK_LUA_VALUE_USERDATA` shares the existing HOST_HANDLE/LIGHTUSERDATA bounded not-representable diagnostic. No pointer formatting or suppression path was added. Existing enum values, host-handle behavior, f64 formatting, lightuserdata behavior, console output bounds, Snowflake, and networking are untouched.
- Test-only VM access remains in the test executable and existing test library. The production archive has no used-ref test hook. No script constructor, public production `lua_State`, raw userdata address, worktree, PR, push, or unrelated source change was introduced.
- Mutation reasoning: removing the explicit userdata result arm recreates the observed diagnostic failure; omitting the single-value release recreates the observed used-ref failure. Existing host/light and scalar suites cover unchanged neighboring behavior.
- `git diff --check` passed. No reviewer/Agent tool is exposed to this subagent; this is the requested direct diff self-review, with independent task review left to the coordinator.

Task 2 implementation and verification complete; full commit SHA and command excerpts are in `task-2-report.md`.

## Task 2 fix round 1 — review findings

Base for this round: `32e096fa225bf54b6f5b735968d4ad382ed49fa4`. Work remained on the authorized direct `master` checkout; no worktree or push.

### Finding 1 — success-only buffer cleanup

The review was verified against `break_lua_runtime_call_ref`: owner, ref, shape, and capacity errors return before NIL-prefill, while the editor's `v` and `single` declarations are uninitialized. The original unconditional cleanup could therefore inspect an indeterminate type after a pre-admission error.

The print release call now sits inside `if (err == BREAK_LUA_OK)`, after the print-processing loop. The single release call now sits inside the result call's final `else` (`BREAK_LUA_OK`), after the result switch. Failed calls rely on the scalar layer's existing rollback, and successful calls retain their post-processing release order before function-ref cleanup. No redundant buffer initialization or test change was added.

### Finding 2 — valid corrected-fixture diagnostic mutation

With the safety fix present and the committed persistent-state fixture unchanged, the pre-mutation production hash was:

```text
57ede57abebacd3be910e1b0c5ab3449dd455c85d950f5614a97113679ea4907  engine/src/editor/editor_lua.c
```

`git diff --exit-code -- engine/tests/test_editor_lua.c` exited 0 before and after the mutation. The only mutation replaced the grouped userdata diagnostic with a compile-satisfying empty `BREAK_LUA_VALUE_USERDATA` arm; the safety fix and all test assertions remained in place.

```sh
cmake --build build-predict -j16 --target test_editor_lua && ./build-predict/test_editor_lua
```

Actual result: exit 1, **39 passed, 1 failed, 40 total**. The corrected fixture failed `f.sink.count != 1u` at `test_editor_lua.c:1329`; every other case passed.

Conversion was independently confirmed without changing the test:

```sh
gdb -q -batch -ex 'break break_lua_pin_userdata' -ex 'run' \
  -ex 'printf "\nMUTATION_CONVERSION_REACHED: break_lua_pin_userdata\n"' \
  -ex 'bt 12' -ex 'continue' --args ./build-predict/test_editor_lua
```

During `eval_full_userdata_result_is_rejected_and_released`, GDB stopped at `break_lua_pin_userdata` (`break_lua_value.c:37`). The backtrace showed `break_lua_take_value` at line 186 and `break_lua_call_ref_impl` at line 417, proving scalar full-userdata conversion was reached. Continuing produced the same line-1329 diagnostic assertion failure and **39/40** summary.

The grouped diagnostic arm was restored with an exact edit. `sha256sum engine/src/editor/editor_lua.c` again reported `57ede57abebacd3be910e1b0c5ab3449dd455c85d950f5614a97113679ea4907`, proving byte-for-byte restoration to the pre-mutation safety-fix state.

### Focused final GREEN

Only the requested editor targets were run after restoration:

```sh
cmake --build build-predict -j16 --target test_editor_lua && \
  ./build-predict/test_editor_lua
cmake --build build-aoi-asan -j16 --target test_editor_lua && \
  ASAN_OPTIONS=detect_leaks=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_editor_lua
```

Both direct executables reported **40 passed, 0 failed, 40 total**. The ASan/UBSan executable exited 0 with no sanitizer or leak diagnostic. `git diff --check` passed.

### Fix-round self-review

- Neither helper can inspect `v` or `single` unless its corresponding call returned `BREAK_LUA_OK`; all pre-admission and admitted failure paths bypass editor cleanup and preserve Task 1 rollback ownership.
- Successful print values are released after logging; a successful single result is released after its switch and before function-ref cleanup. Existing diagnostics and value formatting are unchanged.
- The final production diff contains only those two scope placements. The corrected persistent-state test and all assertions are byte-identical to commit `32e096fa`.
- The mutation established the previously missing valid diagnostic RED with conversion evidence, and exact hash restoration plus both focused GREEN runs establish the final behavior.
- No unrelated suites were run and no unrelated files were changed.

### Task 2 independent review, fix round and completion

`agent-888` found two Important issues: success/failure-unconditional cleanup could inspect uninitialized buffers after pre-admission errors, and the initial diagnostic RED used a non-persistent fixture. Auto mode resolved the plan-placement conflict in favor of memory safety without changing the external contract. `agent-887` committed `c36392217eb41dfdf2358d4e97d3f5a30800a25e`, limiting both cleanup calls to their corresponding successful calls. A corrected-fixture, empty-classification-arm mutation produced 39/40 with the exact diagnostic failure; a GDB breakpoint/backtrace confirmed scalar full-userdata conversion was reached. Exact SHA-256 restoration preceded ordinary and Snowflake+ASan+UBSan editor 40/40 GREEN with no sanitizer/leak diagnostics.

`agent-889` scoped re-review verdicted both findings ADDRESSED, found no new breakage and no out-of-scope observations. Task 2: fix round 1/5 (2 addressed, 0 open; commits 32e096f..c363922).
Task 2: minor (deferred): pre-existing vendored-Lua tmpnam linker warning; no vendored/build change in this slice, not a regression.
Task 2: complete (commits 840ad5c..c363922, scoped re-review clean)
Task 3 base: c36392217eb41dfdf2358d4e97d3f5a30800a25e

## Task 3 Step 1 — current contract and dated evidence (2026-12-17)

Work remained on the authorized direct `master` checkout at base `c36392217eb41dfdf2358d4e97d3f5a30800a25e`. This dispatch is documentation-only: no production/test, Snowflake or network file was edited, no dependency was added, and no worktree, full CTest gate or remote delivery was performed. The pre-existing Task 2 independent-review completion append above is retained.

### Contract synchronization

- `docs/design/lua_runtime.md` §2.4 now names `BREAK_LUA_VALUE_USERDATA` / `u32 userdata_ref`, the shared 16-slot scalar/table registry, explicit unref and both scalar entry points. A new dated current-contract section records the source-derived `ToAny` attached-object / `CScriptTable::Attach` comparison, host-before-arbitrary ordering, stale numeric-handle caveat, failure output/ref rollback, table successful-prefix ownership, editor success-only cleanup and scoped evidence.
- `docs/design/lua_debug_binding.md`’s comparison summary now distinguishes the limitation at its original dated slice from the current scalar registry-reference contract; a new current section records the same ownership and failure rules. Truthful dated rejection entries in all documents remain historical.
- Dated evidence was appended to `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`. It records Task 1 compile RED then behavioral **35/2**, focused CTest **4/4**, value **37/37**, table **13/13**, module **28/28**, handle **4/4**; valid-state editor diagnostic mutation **39/40** with conversion backtrace; final ordinary and sanitizer editor **40/40**; Snowflake+ASan+UBSan **122/122** with no sanitizer/leak diagnostic; and production-hook absence/test-hook presence. Review attribution is limited to `agent-886` Task 1 approval and `agent-889` Task 2 fix-round ADDRESSED verdicts.
- The implementation plan marks completed Task 1/2 steps and this documentation step only. Its actual-completion notes record the fresh-VM OOM correction, persistent-`state` editor fixture correction and `c363922` success-only buffer cleanup. Task 3 whole-slice review, complete verification/final HEAD verification and delivery remain unchecked.

### Documentation verification

Command run after the contract, evidence and plan edits:

```sh
git diff --check
```

Result: exit 0, no output. `git status --short` showed only the seven requested documentation/ledger files modified.

Dedicated content searches used the case-insensitive scalar/full-userdata rejection regex over every changed design/status document and `engine/src` current comments. Production comments had no matches. Remaining document matches are the earlier dated table/lightuserdata/NUMBER/thread/fractional-key entries, the explicitly date-qualified comparison sentence, and the current unref API's non-owner `REJECTED` classification; none says arbitrary full userdata is scalar-unrepresentable. The corrected `lua_runtime.md` §2.4 and both new current scalar sections contain no such blanket rejection. No dated historical entry was rewritten to claim this capability existed at that earlier time.

No new test execution is claimed by this documentation dispatch. Complete CTest/final contracts, whole-slice independent review and remote delivery remain controlled Task 3 Steps 2–5. The post-commit SHA and final documentation-check results are recorded in `task-3-report.md` after the documentation/ledger commit.

Task 3 documentation review: `agent-891` Spec compliant / Task quality Approved. No Critical/Important findings. ⚠️ test transcription is supported by the linked Task 1/2 reports; full gates and remote identity remain pending as documented.
Task 3: minor (deferred): progress.md should record the exact rejection-search invocation, paths and match triage; include in final evidence update for final-reviewer triage.
Task 3 documentation: complete (commits c363922..9f80f3e, task review clean apart from the recorded Minor audit-trail item).


## Final review fix wave — scalar full userdata

Base: `9f80f3e3f0d1677b56827e601045ec87ffa483c8` on the authorized direct `master` checkout. The pre-existing three-line Task 3 review append above was retained. No worktree, PR, push, complete CTest run, design/status-document edit, Snowflake/network edit or new dependency was introduced. `superpowers:systematic-debugging`, `superpowers:test-driven-development`, and `superpowers:verification-before-completion` were invoked.

### Finding verdicts and implementation

1. **Mixed scalar/table capacity: ADDRESSED.** `engine/tests/test_break_lua_table.c` reuses one extracted 17-object fixture and the real table API. The new `table_and_scalar_full_userdata_share_capacity_and_rollback` case holds one table-owned ref and 14 scalar refs, then a two-result scalar call attempts the 16th and combined 17th refs. It requires `OVERLOAD`, two NIL outputs, the original 15 refs preserved, a balanced stack, successful explicit table/scalar cleanup, and zero final refs. CTest registration is unchanged.
2. **Identity and stale return: ADDRESSED.** `engine/tests/test_break_lua_value.c` saves the original arbitrary userdata's metatable with test-only Lua access and compares it by `lua_rawequal` with the pinned object's metatable. The new `call_stale_host_handle_return_is_stale_not_arbitrary_userdata` case stashes a host userdata in persistent `state`, releases its host handle, and requires `STALE`, NIL, zero arbitrary refs, and an empty stack. No production `lua_State` or test hook was added for these cases.
3. **core_app ownership: FIXED.** Root cause was the successful scalar call transferring a userdata ref to `result`, followed by the non-number rejection returning without an unref. `engine/apps/core_app/core_app.c` now unreferences only when `error == BREAK_LUA_OK && result.type == BREAK_LUA_VALUE_USERDATA` before the same `BREAK_RUNTIME_FAILED` return. Failed scalar calls and numeric NaN/Inf/out-of-range results do not take this unref branch. The existing `test_core_app_runtime` executable uses the real `core_app_run` configuration/asset/module path. A `core_app_runtime_test` variant compiles the same core_app sources with two narrow test-only Lua callbacks: one injects a zero-size arbitrary full userdata after the real shake module loads; the other samples used refs and stack depth at rejection. Production `core_app_runtime` remains hook-free, its pinned source/link lists are unchanged, and no test executable or CTest name was added.
4. **Audit trail: ADDRESSED HERE.** Exact searches, commands, outputs, restorations, and log paths follow. Final design/status synchronization remains with the documentation owner; no full-suite, final-contract, or remote-delivery claim is made.

### Focused code-search audit

Searches used the dedicated Grep tool (ripgrep regex syntax), not shell `grep`/`rg`. Exact significant invocations and results:

- `Grep(path="/home/timeshift/opensource/break", glob="*test*.c", pattern="scalar.*userdata|userdata.*scalar|BREAK_LUA_VALUE_USERDATA")` located `engine/tests/test_break_lua_value.c`.
- `Grep(path="/home/timeshift/opensource/break/engine", glob="*.{c,h}", pattern="break_lua_test_userdata_ref_count|break_lua_test_state|lua_getmetatable|lua_rawequal")` located the existing test accessors and `break_lua_value.c` metatable comparison. `break_lua_test_state` had no match; the actual accessor is `break_lua_test_lua_state`.
- `Grep(path="/home/timeshift/opensource/break/engine", glob="*test*.c", pattern="shake|get_radius|get_shake")` was intentionally broad and returned 855 lines including unrelated handshake/movie matches. It was narrowed to `Grep(path="/home/timeshift/opensource/break/engine/tests", glob="test_core_app*.c", pattern="environment_shake|get_radius|get_shake")`, which located the real shake cases in `test_core_app_runtime.c`, including the out-of-range test and registration.
- `Grep(path="/home/timeshift/opensource/break/engine/apps/core_app", pattern="get_radius|get_shake|environment_shake")` confirmed `app_shake_properties` and the scalar `get_radius`/`get_shake` calls. `Grep(path="/home/timeshift/opensource/break/engine/apps/core_app/core_app.c", pattern="app_shake_properties\\(|core_app.*create\\(|break_lua_runtime_create|break_lua_runtime_destroy")` traced creation, stage-lua loading, rejection, and level destruction.
- `Grep(path="/home/timeshift/opensource/break/engine/src/script", glob="break_lua*.{c,h}", pattern="host.*handle|HANDLE|handle.*metatable|resolve")` traced host metatable classification and resolver errors in `break_lua_value.c`.
- `Grep(path="/home/timeshift/opensource/break/engine/CMakeLists.txt", pattern="test_core_app_runtime")` located the existing executable/CTest registration. `Grep(path="/home/timeshift/opensource/break/engine/CMakeLists.txt", pattern="add_library\\(core_app_runtime|core_app_runtime.*break_lua|break_lua_test|core_app_runtime")` and the exact source/link contract reads at lines 2011-2068 and 11692-11714 established the production target constraints.
- `Grep(path="/home/timeshift/opensource/break/engine", glob="*.{c,h,txt}", pattern="CORE_APP_TESTING|CORE_APP_RUNTIME_TESTING|TESTING.*core_app|core_app.*test.*hook|test.*core_app.*hook")` returned no existing core_app test-hook route. `Grep(path="/home/timeshift/opensource/break/engine", glob="CMakeLists.txt", pattern="add_library\\([^)]*runtime_test|target_link_libraries\\([^)]*runtime_test|BREAK_RUNTIME_TESTING")` located the established test-variant pattern.
- `Grep(path="/home/timeshift/opensource/break/engine/src/script/break_lua_binding.c", pattern="kBaseNames|kProxiedLibs")` found the whitelist at lines 688-694: base functions plus `string`, `table`, `math`, and `utf8`; there is no userdata constructor. `Grep(path="/home/timeshift/opensource/break/engine/src/script/break_lua_binding.c", pattern="\"(io|debug|setmetatable|getmetatable|rawequal|newproxy|collectgarbage|coroutine|userdata)\"|luaL_newmetatable|lua_newuserdatauv")` returned no match.
- `Grep(path="/home/timeshift/opensource/break/engine/src/script", glob="*.c", pattern="destroy.*userdata|user_ref_used|userdata_ref_count")` traced shared used slots and the existing test-only used-ref counter. `Grep(path="/home/timeshift/opensource/break/engine/tests", glob="*.c", pattern="lua_newuserdatauv|_test_.*userdata|install.*userdata")` located the existing VM-fixture idiom.

For the earlier documentation-search Minor, the final case-insensitive regex was run separately against `docs/design/lua_runtime.md`, `docs/design/lua_debug_binding.md`, `docs/design/cryengine_parity.md`, `docs/design/core_app_integration.md`, `docs/Implementation_Status.md`, `docs/superpowers/plans/2026-12-17-lua-scalar-full-userdata.md`, and `engine/src` with glob `*.{c,h}`:

```text
scalar.{0,120}(reject|拒绝|不可表示|not represent|unsupported)|full.userdata.{0,120}(reject|拒绝|不可表示|not represent|unsupported)|(reject|拒绝|不可表示|not represent|unsupported).{0,120}full.userdata
```

`engine/src` had no matches. Plan matches at lines 28, 378, 487, and 489 are implementation instructions/test names. The other matches are historical table/NUMBER/thread/lightuserdata entries, the current unref API's non-owner `REJECTED` classification, or the explicitly date-qualified current-contract explanations (`lua_runtime.md:200`, `lua_debug_binding.md:96,194`). No match in the corrected §2.4 or the new current scalar sections asserts current blanket scalar rejection. The documents were read only and were not edited in this wave.

### Baseline and scalar characterization

Baseline command:

```sh
cmake --build build-predict -j16 --target test_break_lua_value test_break_lua_table test_core_app_runtime
./build-predict/test_break_lua_value
./build-predict/test_break_lua_table
./build-predict/test_core_app_runtime
```

Build succeeded. Direct baseline outputs were value **37/37**, table **13/13**, and core_app **148/148**. Full logs: `/tmp/lua-scalar-final-baseline-build.log`, `/tmp/lua-scalar-final-baseline-value.log`, `/tmp/lua-scalar-final-baseline-table.log`, `/tmp/lua-scalar-final-baseline-core-app.log`.

After adding the characterization tests and before any production mutation:

```sh
cmake --build build-predict -j16 --target test_break_lua_value test_break_lua_table
./build-predict/test_break_lua_value
./build-predict/test_break_lua_table
```

Build succeeded; direct outputs were value **38/38** and table **14/14**. Logs: `/tmp/lua-scalar-final-characterization-build.log`, `/tmp/lua-scalar-final-characterization-value.log`, `/tmp/lua-scalar-final-characterization-table.log`.

Before mutations:

```sh
sha256sum engine/src/script/break_lua_value.c
```

Output: `c258bf429147a64567eeef625be0a97a0c4eafc169d39da6670b5c8c1fb31bc6`. `git diff --exit-code -- engine/src/script/break_lua_value.c` also exited 0. The hash was saved as `/tmp/lua-scalar-final-value-production.sha256`.

### Mutation 1 — mixed capacity rejection

Only the full-slot branch in `break_lua_pin_userdata` was changed from `return BREAK_LUA_OVERLOAD;` to `return BREAK_LUA_OK;`. This avoided an out-of-bounds mutation while removing the 17th-ref rejection.

```sh
cmake --build build-predict -j16 --target test_break_lua_table
./build-predict/test_break_lua_table
```

Build succeeded; test exited 1 with **12 passed, 2 failed, 14 total**. The new mixed case failed at `test_break_lua_table.c:624` because `scalar_pair` did not return `OVERLOAD`; the existing table-only capacity case also failed at line 669. Output: `/tmp/lua-scalar-final-mutation-capacity.log`; build: `/tmp/lua-scalar-final-mutation-capacity-build.log`.

The exact `BREAK_LUA_OVERLOAD` line was restored with Edit. `sha256sum -c /tmp/lua-scalar-final-value-production.sha256` reported `engine/src/script/break_lua_value.c: 成功`, and `git diff --exit-code -- engine/src/script/break_lua_value.c` exited 0. Rebuild/run returned to **14/14**. Restoration log: `/tmp/lua-scalar-final-mutation-capacity-restore.log`; GREEN logs: `/tmp/lua-scalar-final-mutation-capacity-green-build.log`, `/tmp/lua-scalar-final-mutation-capacity-green.log`.

### Mutation 2 — original metatable preservation

Only `lua_newtable(L); lua_setmetatable(L, -2);` was inserted between `lua_pushvalue(L, idx);` and `luaL_ref` in `break_lua_pin_userdata`. Object identity remains intact while the saved original metatable differs.

```sh
cmake --build build-predict -j16 --target test_break_lua_value
./build-predict/test_break_lua_value
```

Build succeeded; test exited 1 with **37 passed, 1 failed, 38 total**. The strengthened identity case failed at `test_break_lua_value.c:335`: `lua_rawequal(L, -1, -2) is false`. Every other case passed. Output: `/tmp/lua-scalar-final-mutation-metatable.log`; build: `/tmp/lua-scalar-final-mutation-metatable-build.log`.

The two inserted lines were removed with an exact Edit. SHA-256 check and `git diff --exit-code` again proved byte-for-byte restoration; rebuild/run returned to **38/38**. Logs: `/tmp/lua-scalar-final-mutation-metatable-restore.log`, `/tmp/lua-scalar-final-mutation-metatable-green-build.log`, `/tmp/lua-scalar-final-mutation-metatable-green.log`.

### Mutation 3 — stale host return fallback

Only the host-resolver error branch in `break_lua_take_value` was temporarily changed to call `break_lua_pin_userdata`, tag `BREAK_LUA_VALUE_USERDATA`, and return `BREAK_LUA_OK` instead of returning the resolver error.

```sh
cmake --build build-predict -j16 --target test_break_lua_value
./build-predict/test_break_lua_value
```

Build succeeded; test exited 1 with **37 passed, 1 failed, 38 total**. The new return-path case failed at `test_break_lua_value.c:400` because `return_stashed_host` did not return `BREAK_LUA_STALE`; every other case passed. Output: `/tmp/lua-scalar-final-mutation-stale-return.log`; build: `/tmp/lua-scalar-final-mutation-stale-return-build.log`.

The original `return err;` block was restored with an exact Edit. SHA-256 check and `git diff --exit-code` proved restoration; rebuild/run returned to **38/38**. Logs: `/tmp/lua-scalar-final-mutation-stale-return-restore.log`, `/tmp/lua-scalar-final-mutation-stale-return-green-build.log`, `/tmp/lua-scalar-final-mutation-stale-return-green.log`. After all three restorations the production file retained the original hash `c258bf429147a64567eeef625be0a97a0c4eafc169d39da6670b5c8c1fb31bc6`.

### core_app ownership RED and GREEN

Before the ownership fix, with the real fixture/rejection observer active:

```sh
cmake --build build-predict -j16 --target test_core_app_runtime
./build-predict/test_core_app_runtime
```

Build succeeded; test exited 1 with **148 passed, 1 failed, 149 total**. All 148 baseline cases passed. The new case confirmed one module-load callback, an installed fixture, one rejection callback, `BREAK_RUNTIME_FAILED`, nonzero process exit, `stage=simulation`, and stack top 0 before failing at `test_core_app_runtime.c:6298`: `probe.used_refs != 0u`. This is the old successful-conversion ownership leak observed at the real rejection. Logs: `/tmp/lua-scalar-final-core-red-build.log`, `/tmp/lua-scalar-final-core-red.log`.

After adding only the success/userdata unref before the test-only rejection sample and existing return, the same command built successfully and reported **149 passed, 0 failed, 149 total**. Logs: `/tmp/lua-scalar-final-core-green-build.log`, `/tmp/lua-scalar-final-core-green.log`.

### Final ordinary focused verification

```sh
cmake --build build-predict -j16 --target \
  core_app_runtime test_break_lua_value test_break_lua_table test_break_lua_module \
  test_break_lua_handle test_editor_lua test_core_app_runtime
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_break_lua_value|test_break_lua_table|test_break_lua_module|test_break_lua_handle|test_editor_lua|test_core_app_runtime)$'
for test in test_break_lua_value test_break_lua_table test_break_lua_module \
            test_break_lua_handle test_editor_lua test_core_app_runtime; do
  "./build-predict/$test" > "/tmp/lua-scalar-final-ordinary-$test.log" 2>&1 || exit 1
done
```

Build succeeded, including production `core_app_runtime`. Focused CTest passed **6/6**, 0 failed, in 0.69 seconds. Direct deterministic counts: value **38/38**, table **14/14**, module **28/28**, handle **4/4**, editor **40/40**, core_app **149/149**; combined **273/273**. Build/CTest logs: `/tmp/lua-scalar-final-ordinary-build.log`, `/tmp/lua-scalar-final-ordinary-ctest.log`; each direct log uses the path in the loop above. This was a filtered six-test CTest run, not complete CTest.

### Snowflake + ASan + UBSan verification

Configuration was read with `cmake -LA -N build-aoi-asan | sed -n '/^BREAK_ENABLE_SNOWFLAKE\|^CMAKE_C_FLAGS\|^CMAKE_EXE_LINKER_FLAGS/p'`: `BREAK_ENABLE_SNOWFLAKE=ON`, C flags `-fsanitize=address,undefined -fno-omit-frame-pointer`, executable linker flags `-fsanitize=address,undefined`.

```sh
cmake --build build-aoi-asan -j16 --target \
  core_app_runtime test_break_lua_value test_break_lua_table test_break_lua_module \
  test_break_lua_handle test_editor_lua test_core_app_runtime
for test in test_break_lua_value test_break_lua_table test_break_lua_module \
            test_break_lua_handle test_editor_lua test_core_app_runtime; do
  ASAN_OPTIONS=detect_leaks=1 \
  UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "./build-aoi-asan/$test" > "/tmp/lua-scalar-final-asan/$test.log" 2>&1 || exit 1
done
```

Build succeeded and every executable exited 0. Direct counts were again value **38/38**, table **14/14**, module **28/28**, handle **4/4**, editor **40/40**, core_app **149/149** (**273/273**). Build log: `/tmp/lua-scalar-final-asan/build.log`. A dedicated Grep over `/tmp/lua-scalar-final-asan` with pattern `AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer|runtime error:` returned no matches; no sanitizer or leak diagnostic was emitted.

### Hook isolation and whitespace

```sh
nm -g --defined-only build-predict/libcore_app_runtime.a > /tmp/lua-scalar-final-core-production.symbols
nm -g --defined-only build-predict/libcore_app_runtime_test.a > /tmp/lua-scalar-final-core-test.symbols
nm -g --defined-only build-predict/libbreak_lua.a > /tmp/lua-scalar-final-lua-production.symbols
nm -g --defined-only build-predict/libbreak_lua_test.a > /tmp/lua-scalar-final-lua-test.symbols
```

Dedicated Grep for `core_app_test_lua_hooks_set|g_core_app_test_lua_hooks` found no production core_app symbol and `0000000000000a41 T core_app_test_lua_hooks_set` only in the test archive. Grep for `break_lua_test_userdata_ref_count|break_lua_test_lua_state` found no production Lua symbol and found `T break_lua_test_lua_state` / `T break_lua_test_userdata_ref_count` in the test archive. `git diff --check` exited 0 with no output before the ledger append. The pre-commit source/test scope was `engine/CMakeLists.txt`, `engine/apps/core_app/core_app.c`, `engine/apps/core_app/core_app_test_hooks.h`, `engine/tests/test_break_lua_value.c`, `engine/tests/test_break_lua_table.c`, and `engine/tests/test_core_app_runtime.c`; only this ledger was also modified.


## Task 3 — current evidence and first complete verification (2026-12-17)

Documentation ownership resumed at clean committed HEAD `255159bee29b1f118aebf6cb9831803ec1c642f2`. This dispatch changes only the seven requested design/status/plan/ledger files; no production/test/Snowflake file is edited and no test or remote command is run. Earlier Task 1/2 counts and pending statements remain dated history; the current supplement is authoritative for the review/fix wave and first complete verification.

### Whole-slice review and hardening

`agent-892` returned **Ready to merge: Yes**, no Critical/Important, with four Minor hardening/audit items. Commit `255159bee29b1f118aebf6cb9831803ec1c642f2` (`lua: harden scalar userdata ownership`) contains the fix wave. Scoped reviewer `agent-894` verdicted all four **ADDRESSED**, with no new breakage and no out-of-scope observations. The exact rejection-search paths/globs/regex and match triage recorded above and in `final-review-fix-report.md` close `agent-891`'s documentation audit-trail Minor. The vendored-Lua `tmpnam` warning remains pre-existing and non-blocking.

The direct mixed-capacity case `table_and_scalar_full_userdata_share_capacity_and_rollback` retains one table ref plus 14 scalar refs, then calls a pair whose first result takes the combined 16th slot and whose second pin attempts the combined 17th. It requires `OVERLOAD`, two NIL failed outputs, all 15 previous refs preserved, an empty stack, and zero refs after explicit release. Removing the full-slot rejection produced table **12/2**; exact restoration returned **14/14**.

The scalar identity case now compares original and pinned metatables using `lua_rawequal`; replacing the metatable produced value **37/1**, with **38/38** after exact restoration. `call_stale_host_handle_return_is_stale_not_arbitrary_userdata` requires `STALE`, NIL, zero arbitrary refs and an empty stack; changing the resolver error into arbitrary pinning produced **37/1**, with **38/38** after restoration.

### core_app ownership and test-only isolation

`app_shake_properties` now releases a non-number result only when `error == BREAK_LUA_OK && result.type == BREAK_LUA_VALUE_USERDATA`; failed scalar calls continue to rely on transaction rollback, and numeric NaN/Inf/out-of-range results do not enter this unref branch. The real `core_app_run` configuration/asset/module/rejection path produced **148/1** with a leaked ref before the fix and **149/149** with zero refs and an empty stack afterward.

Two narrow Lua callbacks are compiled only into `core_app_runtime_test` using `CORE_APP_TESTING=1`. Production `libcore_app_runtime.a` has no `core_app_test_lua_hooks_set` or `g_core_app_test_lua_hooks`; its test archive exports the setter. Production `libbreak_lua.a` has no `break_lua_test_lua_state` or `break_lua_test_userdata_ref_count`; its test archive exports both. No test executable or CTest registration was added.

### Current focused and sanitizer evidence

Ordinary and Snowflake+ASan+UBSan direct runs each total **273/273**: value **38/38**, table **14/14**, module **28/28**, handle **4/4**, editor **40/40**, core_app_runtime **149/149**. Focused CTest passed **6/6 in 0.69 seconds**, with no sanitizer/leak diagnostic. The earlier value **37/37**, table **13/13**, and combined **122/122** records are retained only as task-stage evidence.

### Controller's first complete verification on code HEAD 255159be

Controller actually ran the following on a clean committed HEAD `255159bee29b1f118aebf6cb9831803ec1c642f2`:

```sh
cmake --build build-predict -j16 && \
  ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

The full build succeeded. Complete CTest reported **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL**, total **233.88 seconds**. The four skips were `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, and `test_core_app_nm_symbol_missing_unsupported`. The three repository contracts passed **3/3 in 48.61 seconds**. `git diff --check` and `git status --short` were clean.

This completes plan Steps 2 and 3. Step 4's final documentation-HEAD complete gate and Step 5's push/remote identity verification remain unchecked and unperformed. No documentation commit SHA is prewritten here. Evidence remains **source-derived + unit/focused/sanitizer + HEAD 255159be local complete CTest/contracts**; complete CryENGINE parity, all `ScriptAnyValue`/`IScriptTable` behavior, dynamic Cry, native Windows/macOS, real GPU and CI remain unclaimed.

### Documentation-only verification in this dispatch

`git diff --check` exited 0 with no output. `git status --short` listed exactly the seven requested design/status/plan/ledger files. The exact case-insensitive rejection regex recorded above was rerun against every changed design/status document, the plan, this ledger, and `engine/src` with glob `*.{c,h}`. Production comments had no matches. Remaining matches were dated historical entries, plan instructions/test names, the current non-number ownership rejection, unref API classifications, or the recorded search-audit expressions/triage; none asserts current blanket scalar full-userdata rejection.

The complete added-line diff was reviewed for final-delivery wording. It attributes the full build, 684-test run and 3/3 contracts only to Controller's clean code HEAD `255159be`; final documentation-HEAD verification and remote delivery appear only as pending work. Plan Steps 2 and 3 are checked, while Steps 4 and 5 remain unchecked. No build, test, push or other remote command was run by this documentation dispatch.
