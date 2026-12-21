# Static call order and portable pointer text design

**Date:** 2026-12-21
**Status:** Selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Problem

Two remote Windows lanes of `master` failed before this slice. Both defects live in code that only a
Windows toolchain compiles or exercises, so the Linux gate could not see them.

| Lane | Failing step | Root cause | Introduced by |
|---|---|---|---|
| `windows-d3d12` (`.github/workflows/windows-d3d12.yml`) | Build | `engine/src/rhi/rhi_d3d12.c:3555` calls `rhi_d3d12_blend_factor`, whose definition is at line 3609 with no earlier declaration | `18d6127c` (2026-12-16) |
| `CI`, job `lane-headless-windows-mingw` | Test, `test_break_lua_table` | `engine/tests/test_break_lua_table.c:436` builds the expected text with the host `snprintf("userdata: %p")` and compares bytes with the text Lua produced | `0d3952ca` (2026-12-17) |

Observed remote history:

- `windows-d3d12`: 24 consecutive failed runs, the first on `10279c1b` (run `49796776275`,
  2026-12-16T12:30Z), the first push after `18d6127c`; the last successful run was `73a170d9`. All 24
  fail at Build with the same three clang errors at `rhi_d3d12.c:3555` and `:3609`.
- `CI`: 14 consecutive failed runs from 2026-12-17T07:11 +08:00 (`2fea4dbf`, whose parent is
  `0d3952ca`; the last successful run was `1e9d3642`). Each run has 28 jobs. Thirteen fail only in
  `lane-headless-windows-mingw`; run `50070583967` also failed `macOS native Metal (Clang)`, whose cause
  was not investigated here. Every MinGW job fails only `test_break_lua_table`, case
  `table_call_round_trips_light_userdata`. Its latest message is
  `"userdata: 000000884a1ffcc0" != "userdata: 000000884A1FFCC0"` at line 440; the same assertion was at
  line 308 in the first red run.
- Run `50732529063` for `d63afa88` (pushed 2026-12-21): 24 succeeded, 3 skipped, 1 failed
  (`lane-headless-windows-mingw`). Run `50732529053` (`windows-d3d12`) failed in Build.
  The 19 commits in `4f34e36c..d63afa88` changed none of the files involved.

The D3D12 file is guarded by `#if defined(_WIN32)` at line 1, so the Linux tree never compiles it. The Lua
test passes on Linux because glibc's `%p` and Lua's `%p` agree there.

## Root causes

### D3D12: call before declaration

`18d6127c` replaced four constant blend assignments in `rhi_d3d12_create_graphics_pso` with calls to a new
`static` helper, then added the helper after `rhi_d3d12_create_compute_pso`, below its caller. C11 removed
implicit function declarations; the Windows clang job uses `-Werror`, so the file does not build.
`engine/src/rhi/rhi_vk.c:4794` already forward-declares `rhi_vk_blend_factor` above its caller, and
`rhi_d3d12.c:1846` forward-declares `rhi_d3d12_cmd_list`.

### Lua: `%p` is not portable

Vendored Lua 5.4.7 renders light userdata through `luaL_tolstring` as `lua_pushfstring(L, "%s: %p", kind,
lua_topointer(L, idx))` (`engine/external/lua/lauxlib.c:898-934`), which reaches `lua_pointer2str`'s
`%p` (`engine/external/lua/luaconf.h:615-618`). The test builds its expectation with `snprintf`. On
Windows vendored Lua defines `LUA_USE_C89`, so its `l_sprintf` is `sprintf` (`luaconf.h:50-58,596-600`).
ISO C leaves `%p` implementation-defined. In the MinGW job the test's `snprintf` rendered
`000000884A1FFCC0` (upper case, no prefix) and Lua rendered `000000884a1ffcc0` (lower case, no prefix)
in the same process; which CRT routine each side resolves to was not investigated. The byte comparison
therefore fails on MinGW.

The older `0x`/`0X` substring assertion from `53132b6c` was not portable either. A reviewer had flagged
that `0x` assumption as nonportable (`docs/superpowers/plans/2026-12-17-lua-light-userdata-table.md:151`),
and `0d3952ca` replaced it with exact bytes before the first push, so the substring form never ran in
remote CI. The new check must accept both prefixed and unprefixed output and either case.

## Approaches

### A. Fix both and add one static call-order contract (selected)

- Add a forward declaration above the first caller in `rhi_d3d12.c`.
- Replace the exact-byte expectation in `table_call_round_trips_light_userdata` with a portable check
  that preserves the security intent and still verifies the address.
- Add `test_static_call_order`, a Python contract over `engine/src` and `engine/apps`, with embedded
  synthetic self-tests. It reports exactly the `rhi_d3d12_blend_factor` case on the current tree, so it is
  RED before the fix and GREEN after.

### B. Fix both without a contract

Rejected: the Linux gate cannot compile Windows-only translation units, and this defect stayed red for
five days. A textual order contract catches the same class earlier.

### C. Add the contract without fixing the code

Rejected: the complete gate would remain red and nothing could be pushed.

## Contract

### Static call-order contract

New test `test_static_call_order` (`engine/tests/test_static_call_order.py`), registered next to the other
Python contract tests in `engine/CMakeLists.txt` inside `if(ENGINE_BUILD_TESTS)`, with labels
`headless;platform_contract`.

- **Scope:** every `.c`, `.h`, `.m`, `.cpp` and `.hpp` file under `engine/src` and `engine/apps`, excluding
  directories named `build*`, `CMakeFiles`, `Testing`, `external` or `.git`. The tracked set is 1123
  files (1120 C and Objective-C files plus three C++ files, one of them Windows-only). Tests and tools
  are outside the scope.
- **Rule, per file:** a file-scope function whose declaration begins with `static` must have its first
  in-file declaration or definition at or above the line of its first call. Calls inside the same file's
  function bodies are compared against that line. Prototypes from other headers are deliberately not
  imported: a textual scan cannot model includes, and importing them could hide a real local defect.
- **Lexing:** comments, string literals and character literals are removed before scanning. Preprocessor
  directive lines and their continuations are skipped; calls inside `#if` blocks are still scanned.
  Member access (`object.member(` and `object->member(`) is not a free-function call.
- **Output:** one line per finding with file, call line, name and declaration line; a final count line.
  Exit code 1 with findings, 0 without, and 2 when the embedded self-tests fail.
- **C++ files:** the three `.cpp`/`.hpp` files under the scanned roots contain no file-scope `static`
  function today; adding those extensions changed the file count from 1120 to 1123 and the findings
  from 1 to 0 on the fixed tree.
- **Sensitivity self-test:** before scanning the tree, run the scanner over a fixed set of embedded
  synthetic snippets and fail if any expected finding or clean result differs. Include a plain call
  before definition, a call after a prototype, a definition before its caller, a multi-line definition,
  a call in `#if`, comparison/dereference contexts, member access, comments/strings, an attribute before
  the name, a function returning a function pointer, and macro and address-of limits. This prevents a
  parser regression from silently turning the contract into a no-op.
- **Known limits:** the scan is textual. It does not expand macros, does not treat taking a function's
  address as a use, and has no full C scope analysis. It records only declarations that start at column 0
  and does not record a function whose return type is a function pointer. A parameter or local
  function-pointer variable that shadows a later-defined `static` function can produce a false positive;
  no such case exists in the current tree. These limits are documented rather than hidden by broad
  exemptions.

Prototype evidence on the current tree and synthetic inputs:

- `engine/src` and `engine/apps`: exactly one finding (`rhi_d3d12_blend_factor`, call 3555, definition
  3609), 1120 files at the time of the prototype, about 2.2 s. `engine/tests` and `engine/tools`: no
  findings, 566 files. The scan records 7312 distinct (file, name) declarations over 7069 distinct
  names, because the same helper name can occur in several files. A regex over column-0 `static`
  function-like lines whose name is on the same line matches 7602 lines, and the scan recognises the
  name on every one of them.
- Synthetic findings, with the host compiler's verdict: plain call before definition (rejected),
  multi-line definition below its caller (rejected), call in comparison and dereference context
  (rejected), `static inline` ordering inside a header (rejected), call inside `#if` (not exercised by
  the host, which compiles that snippet as empty).
- Synthetic clean results, with the host compiler's verdict: definition before caller (accepted),
  prototype before call (accepted), calls named only in comments or strings (accepted), macro-expanded
  call (accepted), member access (accepted), local variable shadowing (accepted), and a
  global definition followed by a shadowing parameter (accepted).
- Known gaps: a function address stored in a table before the definition is rejected by the host
  compiler but not reported by the scan. The false positive is a parameter that shadows a later-defined
  `static` function: the host compiler accepts it and the scan reports it.

### D3D12 forward declaration

Add `static D3D12_BLEND rhi_d3d12_blend_factor(u32 factor, bool destination);` above
`rhi_d3d12_create_graphics_pso` (`rhi_d3d12.c:3500`), matching `rhi_d3d12.c:1846`. No behaviour,
signature, mapping, wire or protocol change.

### Portable pointer text assertion

In `table_call_round_trips_light_userdata`, remove the host-built exact expectation and check:

1. the text starts with `userdata: `;
2. the remainder contains only an optional `0x`/`0X` prefix and one or more hexadecimal digits;
3. the numeric remainder equals the numeric value of the host's `%p` rendering of `&token`, ignoring
   case and the optional prefix.

Validate the remainder digit by digit before conversion, because `strtoull` alone also accepts a sign
and leading whitespace; then convert with `strtoull` in base 16 (`<stdlib.h>`, already included by
`test_framework.h`) and compare as `uintptr_t` (`<stdint.h>`, already included by `core/types.h`).
Reject an empty remainder, any non-hexadecimal character, overflow and any value above `UINTPTR_MAX`.
A new case, `pointer_text_parser_accepts_only_hexadecimal_addresses`, tests the parser directly with
both cases, both prefixes, `(nil)`, trailing characters, sign, whitespace and overflow. If a platform's
`%p` is not hexadecimal, the test fails instead of passing silently. Keep the existing exact
pointer-identity assertion at line 428. The test therefore proves that Lua printed the same address,
not merely a pointer-shaped string, without depending on case or prefix.

This is test-only. Vendored Lua is untouched. `docs/design/lua_runtime.md:62` already describes the text
as an observable address, so its documented contract remains true.

## TDD and acceptance criteria

1. **RED (contract):** with the new test registered and production code unmodified,
   `test_static_call_order` fails with exactly the `rhi_d3d12_blend_factor` finding; its embedded
   self-tests pass.
2. **Lua local evidence:** the old assertion already passes on Linux. The executed RED evidence for this
   defect is the 14 remote MinGW failures. `test_break_lua_table` stays green before the change (14/14)
   and after it (15/15, one direct parser case added); no local RED is fabricated.
3. **GREEN:** after the forward declaration, `test_static_call_order` passes; `test_break_lua_table` passes
   15/15; the registered count becomes 685. Existing exact-count contracts (Snowflake 62,
   identity-directory 3) are unaffected because their regexes do not select the new test.
4. **Mutations:** removing the forward declaration must make the contract fail again; restoring it must
   pass. In the Lua test, a different host address, base-10 conversion, a missing prefix strip, a missing
   overflow check and a permissive digit test must each make the suite fail, and the suite must pass again
   after restoration. A mutation that restores exact byte comparison has no local failure on glibc, so
   its MinGW RED is remote-only evidence, not a fabricated local result.
5. **Complete gate on the final HEAD:** build exit 0, unfiltered CTest 0 failures with the four existing
   configuration skips, repository contracts 3/3.
6. **Remote confirmation:** only after `windows-d3d12` and `CI` job `lane-headless-windows-mingw` succeed on
   the pushed commit may documentation call either defect fixed remotely. Until then it says "fixed
   locally, remote not yet verified".

## Documentation and scope limits

- `docs/Implementation_Status.md`: one dated section with the remote history, local evidence and the
  remote result only after it exists.
- `docs/design/rhi_runtime_backend.md`: a dated note on the D3D12 declaration-order defect and why the
  Linux gate could not compile the file.
- `docs/design/lua_runtime.md`: a dated note on the case/prefix-independent pointer assertion.
- The WARP GPU-runtime and real-GPU steps remain unverified on this host; a green Build step is not GPU
  evidence.
- No production behaviour, parity entry, Snowflake pin or protocol changes. The long-running
  CryENGINE parity goal stays active.
- `test_core_app_network_identity_directory_concurrent` (#326) remains unreproduced and unattributed.

## Assumptions

The user asked to continue without waiting for answers, so these were decided here and remain open to
revision:

1. Restoring the two remote Windows lanes takes priority over another parity feature slice.
2. A case- and prefix-independent address comparison is acceptable because ISO C does not define `%p`.
3. The contract scans `engine/src` and `engine/apps` only; tests and tools are out of scope.
4. Vendored Lua under `engine/external` is not modified.
