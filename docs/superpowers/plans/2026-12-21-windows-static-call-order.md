# Static Call Order and Portable Pointer Text Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the two remote Windows lanes (`windows-d3d12` Build and the MinGW `test_break_lua_table`) pass again, and add a static call-order contract so the Linux gate sees this class of defect.

**Architecture:** A new textual Python contract (`test_static_call_order`) scans `engine/src` and `engine/apps` for `static` functions called before their first in-file declaration or definition; it is RED on the current tree with exactly one finding. Task 2 adds one forward declaration in `rhi_d3d12.c` to turn it GREEN. Task 3 replaces the platform-dependent pointer-text comparison in `test_break_lua_table.c` with a value comparison plus a direct parser case. Task 4 records the evidence, obtains an independent review, runs the complete gate and pushes.

**Tech Stack:** C11, Python 3 (standard library only), CMake/CTest, Ninja or Make, GitHub Actions (`windows-d3d12.yml`, `ci.yml`).

## Global Constraints

- Implement `docs/superpowers/specs/2026-12-21-windows-static-call-order-design.md` (committed as `e60bce7a`, amended in `b3e79140`).
- Work from `/home/timeshift/opensource/break` on authorized `master`. No new worktree, PR, force-push, dependency or branch.
- Under `engine/`, only these files may change: `engine/tests/test_static_call_order.py` (new), `engine/CMakeLists.txt`, `engine/src/rhi/rhi_d3d12.c`, `engine/tests/test_break_lua_table.c`. Nothing else under `engine/`.
- Do not modify vendored Lua (`engine/external/`), any production behaviour, wire format, protocol, Snowflake pin, or any parity entry.
- Do not relax any other assertion. In `test_break_lua_table.c` the exact pointer-identity assertion (`info.value.as.light_userdata == &token`), the `kind == "userdata"` assertion and the empty-stack assertion stay unchanged.
- Every file this plan creates or edits must pass `engine/tests/test_repo_naming_contract.cmake` at STAGE 4, which scans `engine/tests` and `docs/**/*.md` for a fixed list of role words and legacy engine prefixes. Read that file for the exact list; do not quote the list in any documentation, because the documentation is scanned too. If a document fails, reword the document, never the contract.
- Use `build-predict` (Unix Makefiles, Debug, `ENGINE_BUILD_TESTS=ON`). Run a reconfigure after editing `engine/CMakeLists.txt` so CTest picks up the new test: `cmake -S engine -B build-predict`.
- Never claim a gate, review or delivery that was not executed. Remote evidence comes only from `gh run view` after the push.
- Do not run builds or tests in parallel with the complete gate; timing-sensitive network tests are affected.
- `#326` (`test_core_app_network_identity_directory_concurrent`) stays an open, unattributed item; do not describe it as fixed.

## File structure

- `engine/tests/test_static_call_order.py`: new Python contract; scanner, embedded self-tests, tree walk.
- `engine/CMakeLists.txt`: registers `test_static_call_order` next to `test_receipt_device_contract` (inside `if(ENGINE_BUILD_TESTS)` opened at line 3478).
- `engine/src/rhi/rhi_d3d12.c`: one forward declaration of `rhi_d3d12_blend_factor`.
- `engine/tests/test_break_lua_table.c`: portable pointer-text check, two parser helpers, one direct parser case.
- `docs/Implementation_Status.md`, `docs/design/rhi_runtime_backend.md`, `docs/design/lua_runtime.md`, this plan: executed evidence and remaining boundaries.

---

### Task 1: Static call-order contract (RED)

**Files:**
- Create: `engine/tests/test_static_call_order.py`
- Modify: `engine/CMakeLists.txt:5535` (insert after the `set_tests_properties(test_receipt_device_contract ...)` block)

**Interfaces:**
- Consumes: nothing from earlier tasks.
- Produces: CTest test `test_static_call_order`, labels `headless;platform_contract`, command `python3 engine/tests/test_static_call_order.py <repo root>`. Exit codes: 0 clean, 1 findings, 2 self-test failure. Task 2 turns it from exit 1 to exit 0.

- [x] **Step 1: Write the contract script**

Create `engine/tests/test_static_call_order.py` with exactly this content:

```python
#!/usr/bin/env python3
"""Static call-order contract.

Reports functions that are called before their first in-file declaration or
definition when the declaration is a statement starting at column 0 with
`static`. A Windows-only translation unit is not compiled by the Linux gate,
so a helper added below its first caller stays invisible until the remote
Windows lane fails; this textual scan makes that class visible locally.

Usage: test_static_call_order.py [REPOSITORY_ROOT]
Exit codes: 0 clean, 1 findings, 2 self-test failure.
"""
import re
import sys
from pathlib import Path

KEYWORDS = frozenset({
    'if', 'else', 'for', 'while', 'do', 'switch', 'case', 'return', 'sizeof',
    'typeof', '__typeof__', '__typeof', '_Alignof', 'alignof', '__alignof__',
    'offsetof', 'va_arg', '__attribute__', '__attribute', '__declspec',
    '__asm', '__asm__', 'asm', 'alignas', '_Static_assert', 'static_assert',
    'defined', '__extension__',
    'void', 'char', 'short', 'int', 'long', 'float', 'double', 'signed',
    'unsigned', 'bool', '_Bool', 'struct', 'union', 'enum', 'const',
    'volatile', 'restrict', 'inline', '__inline', '__inline__', '_Noreturn',
    'extern', 'typedef', 'register', 'auto',
    '_Atomic', '_Thread_local', '_Complex', '_Imaginary', '_Generic',
    '__int128', '__restrict', '__restrict__', '__const', '__volatile',
    '__signed', '__signed__', '__complex__',
})
TOKEN = re.compile(r'[A-Za-z_]\w*|[{};=()]|\S')
IDENTIFIER = re.compile(r'[A-Za-z_]\w*\Z')
NAME_THEN_PAREN = re.compile(r'^\s*[A-Za-z_]\w*\s*\(')
ROOTS = ('engine/src', 'engine/apps')
EXTENSIONS = ('.c', '.h', '.m', '.cpp', '.hpp')
EXCLUDED_DIR_PREFIXES = ('build',)
EXCLUDED_DIRS = frozenset({'CMakeFiles', 'Testing', 'external', '.git'})

# (label, source, expected number of findings)
SELF_TESTS = (
    ('call before definition',
     'int use(int x) { return helper(x); }\n'
     'static int helper(int x) { return x + 1; }\n', 1),
    ('prototype first',
     'static int helper(int x);\n'
     'int use(int x) { return helper(x); }\n'
     'static int helper(int x) { return x + 1; }\n', 0),
    ('definition first',
     'static int helper(int x) { return x + 1; }\n'
     'int use(int x) { return helper(x); }\n', 0),
    ('multi-line definition below its caller',
     'int use(int x)\n{\n    return helper(x);\n}\n'
     'static int helper(\n    int x)\n{\n    return x + 1;\n}\n', 1),
    ('call inside a preprocessor block',
     '#if defined(_WIN32)\n'
     'int use(int x) { return helper(x); }\n'
     'static int helper(int x) { return x + 1; }\n'
     '#endif\n', 1),
    ('comparison and dereference contexts',
     'int use(int n, int *p) {\n'
     '    if (n > helper(n)) return 0;\n'
     '    return *helper(n) + 2 * helper(n);\n}\n'
     'static int helper(int x) { return x + 1; }\n', 1),
    ('multi-line return type below its caller',
     'int use(int x) { return helper(x); }\n'
     'static ATTR int\n'
     'helper(int x) { return x + 1; }\n', 1),
    ('member access',
     'struct ctx { int (*helper)(int); };\n'
     'int use(struct ctx *c, struct ctx d) {\n'
     '    return c->helper(1) + d.helper(2);\n}\n'
     'static int helper(int x) { return x + 1; }\n', 0),
    ('comment and string',
     '/* helper(1) is only mentioned */\n'
     'static const char *doc = "call helper(2)";\n'
     'static int helper(int x) { return x + 1; }\n'
     'int use(int x) { return helper(x); }\n', 0),
    ('escaped quotes and character literals',
     'static const char *a = "quote \\\" and helper(1)";\n'
     'static const char *b = "backslash \\\\ and helper(2)";\n'
     "static char c = '\\'';\n"
     "static char d = '\"';\n"
     'static int helper(int x) { return x + 1; }\n'
     'int use(int x) { return helper(x); }\n', 0),
    ('macro-expanded call',
     '#define CALL(f, x) f(x)\n'
     'static const char *name = "helper";\n'
     'static int helper(int x) { return x + 1; }\n'
     'int use(int x) { return CALL(helper, x); }\n', 0),
    ('function address in a table',
     'struct ops { int (*f)(int); };\n'
     'static struct ops o = { helper };\n'
     'static int helper(int x) { return x + 1; }\n'
     'int use(int x) { return o.f(x); }\n', 0),
    ('atomic variable',
     'static _Atomic(int) counter;\n'
     'int use(int x) { return x + counter; }\n', 0),
    ('attribute before the name',
     'int use(int x) { return helper(x); }\n'
     'static __attribute__((unused)) int helper(int x) { return x; }\n', 1),
    ('function returning a function pointer (known gap, not recorded)',
     'int use(int x) { return helper(x)(x); }\n'
     'static int (*helper(int x))(int) { (void)x; return 0; }\n', 0),
    ('parameter shadows a later static function (known false positive)',
     'static int apply(int (*helper)(int)) { return helper(1); }\n'
     'static int helper(int x) { return x + 1; }\n', 1),
)


def strip_code(text):
    """Replace comments and literals with spaces, keeping every newline."""
    out = []
    i = 0
    n = len(text)
    state = 'code'
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ''
        if state == 'code':
            if c == '/' and nxt == '*':
                out.append('  ')
                i += 2
                state = 'block'
            elif c == '/' and nxt == '/':
                out.append('  ')
                i += 2
                state = 'line'
            elif c == '"':
                out.append(' ')
                i += 1
                state = 'string'
            elif c == "'":
                out.append(' ')
                i += 1
                state = 'char'
            else:
                out.append(c)
                i += 1
            continue
        if state == 'block':
            if c == '*' and nxt == '/':
                out.append('  ')
                i += 2
                state = 'code'
            else:
                out.append('\n' if c == '\n' else ' ')
                i += 1
            continue
        if state == 'line':
            out.append('\n' if c == '\n' else ' ')
            i += 1
            if c == '\n' and text[i - 2] != '\\':
                state = 'code'
            continue
        if c == '\\' and i + 1 < n:
            out.append(' \n' if nxt == '\n' else '  ')
            i += 2
            continue
        if (state == 'string' and c == '"') or (state == 'char' and c == "'"):
            out.append(' ')
            i += 1
            state = 'code'
            continue
        if c == '\n':
            out.append('\n')
            i += 1
            state = 'code'
            continue
        out.append(' ')
        i += 1
    return ''.join(out)


def scan(text):
    """Return [(call_line, name, declaration_line)] sorted by call line."""
    raw_lines = text.split('\n')
    lines = strip_code(text).split('\n')
    declarations = {}
    calls = {}
    pending = None
    pending_line = 0
    depth = 0
    seen_paren = False
    skip_continuation = False
    prev1 = prev2 = prev3 = ''
    for lineno, (raw, line) in enumerate(zip(raw_lines, lines), 1):
        if skip_continuation:
            skip_continuation = raw.rstrip().endswith('\\')
            continue
        if line.lstrip().startswith('#'):
            skip_continuation = raw.rstrip().endswith('\\')
            continue
        if pending is not None:
            continuing = depth > 0 or (not seen_paren and NAME_THEN_PAREN.match(line))
        else:
            continuing = False
        if not continuing and line[:1] not in ('', ' ', '\t') and line.strip():
            pending = None
            depth = 0
            seen_paren = False
            if line.startswith('static'):
                pending = []
                pending_line = lineno
        for tok in TOKEN.findall(line):
            if pending is not None:
                if tok == '(':
                    if depth == 0:
                        prev = pending[-1] if pending else ''
                        if IDENTIFIER.match(prev) and prev not in KEYWORDS:
                            declarations.setdefault(prev, pending_line)
                        seen_paren = True
                    depth += 1
                    pending.append(tok)
                elif tok == ')':
                    depth = max(0, depth - 1)
                    pending.append(tok)
                elif tok == '{':
                    if depth == 0:
                        pending = None
                    else:
                        depth += 1
                        pending.append(tok)
                elif tok == '}':
                    depth = max(0, depth - 1)
                    pending.append(tok)
                elif tok in (';', '='):
                    if depth == 0:
                        pending = None
                    else:
                        pending.append(tok)
                else:
                    pending.append(tok)
            elif tok == '(' and IDENTIFIER.match(prev1) and prev1 not in KEYWORDS:
                if not (prev2 == '.' or (prev2 == '>' and prev3 == '-')):
                    calls.setdefault(prev1, lineno)
            prev3, prev2, prev1 = prev2, prev1, tok
    findings = []
    for name, decl_line in declarations.items():
        call_line = calls.get(name)
        if call_line is not None and call_line < decl_line:
            findings.append((call_line, name, decl_line))
    return sorted(findings)


def run_self_tests():
    failures = []
    for label, source, expected in SELF_TESTS:
        found = scan(source)
        if len(found) != expected:
            failures.append(f'{label}: expected {expected} finding(s), got {found}')
    return failures


def iter_files(root):
    for rel in ROOTS:
        base = root / rel
        if not base.is_dir():
            continue
        for path in sorted(base.rglob('*')):
            if path.suffix not in EXTENSIONS or not path.is_file():
                continue
            if any(part in EXCLUDED_DIRS or part.startswith(EXCLUDED_DIR_PREFIXES)
                   for part in path.relative_to(base).parts[:-1]):
                continue
            yield path


def main(argv):
    root = Path(argv[1]).resolve() if len(argv) > 1 else Path(__file__).resolve().parents[2]
    failures = run_self_tests()
    if failures:
        print('static call order self-test FAILED:')
        for failure in failures:
            print('  ' + failure)
        return 2
    files = 0
    findings = []
    for path in iter_files(root):
        files += 1
        try:
            text = path.read_text(encoding='utf-8-sig', errors='replace')
        except OSError as error:
            print(f'{path}: cannot read: {error}')
            return 2
        for call_line, name, decl_line in scan(text):
            findings.append((path.relative_to(root).as_posix(), call_line, name, decl_line))
    for rel, call_line, name, decl_line in findings:
        print(f'{rel}:{call_line}: {name} is called at line {call_line} before its first '
              f'declaration or definition at line {decl_line}')
    print(f'static call order: {files} files scanned, {len(findings)} findings')
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
```

- [x] **Step 2: Run the script directly to verify the RED**

```bash
python3 engine/tests/test_static_call_order.py .
echo "exit: $?"
```

Expected: no self-test failure line, then exactly this finding, then the count line, and `exit: 1`:

```text
engine/src/rhi/rhi_d3d12.c:3555: rhi_d3d12_blend_factor is called at line 3555 before its first declaration or definition at line 3609
static call order: 1120 files scanned, 1 findings
exit: 1
```

If the self-tests fail (exit 2) or the count differs, stop and report; do not adjust expectations to make it pass.

- [x] **Step 3: Register the test in CMake**

In `engine/CMakeLists.txt`, immediately after these two lines (line 5535-5536):

```cmake
    set_tests_properties(test_receipt_device_contract PROPERTIES
        LABELS "headless;platform_contract")
```

insert:

```cmake
    add_test(NAME test_static_call_order
        COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_static_call_order.py
            ${CMAKE_CURRENT_SOURCE_DIR}/..)
    set_tests_properties(test_static_call_order PROPERTIES
        LABELS "headless;platform_contract")
```

This is inside the `if(ENGINE_BUILD_TESTS)` block opened at line 3478, where `find_package(Python3 ...)` at line 5450 has already run.

- [x] **Step 4: Reconfigure and verify the registered test is RED**

```bash
cmake -S engine -B build-predict > /tmp/sco-configure.log 2>&1; echo "configure exit: $?"
ctest --test-dir build-predict -N | tail -1
ctest --test-dir build-predict -R '^test_static_call_order$' --output-on-failure; echo "ctest exit: $?"
```

Expected: `Total Tests: 685`, the test output showing the same single finding, and a non-zero ctest exit (CTest returns 8 when a test fails).

- [x] **Step 5: Run the naming and encoding contracts on the new file**

```bash
cmake -DREPOSITORY_ROOT=$PWD -DSTAGE=4 -P engine/tests/test_repo_naming_contract.cmake 2>&1 | tail -1
cmake -DREPO_ROOT=$PWD -P engine/tests/test_source_encoding.cmake 2>&1 | tail -1
```

Expected: both print a "clean"/"passed" line and exit 0.

- [x] **Step 6: Commit**

```bash
git add engine/tests/test_static_call_order.py engine/CMakeLists.txt
git status --short
git commit -m "test: add static call order contract"
```

The commit contains exactly those two files. Record the RED output (Step 2 and Step 4) verbatim in the task report; Task 4 needs it.

---

### Task 2: D3D12 forward declaration (GREEN)

**Files:**
- Modify: `engine/src/rhi/rhi_d3d12.c:3500` (insert above `rhi_d3d12_create_graphics_pso`)

**Interfaces:**
- Consumes: `test_static_call_order` from Task 1 (exit 1 with one finding).
- Produces: `rhi_d3d12_blend_factor` declared before its first call; `test_static_call_order` exits 0. The definition at line 3609 is not moved or changed.

- [x] **Step 1: Confirm the RED state before the change**

```bash
python3 engine/tests/test_static_call_order.py .; echo "exit: $?"
```

Expected: the `rhi_d3d12_blend_factor` finding and `exit: 1`.

- [x] **Step 2: Add the forward declaration**

In `engine/src/rhi/rhi_d3d12.c`, find this exact text (it appears once, at line 3500):

```c
static ID3D12PipelineState *rhi_d3d12_create_graphics_pso(
```

Replace it with:

```c
static D3D12_BLEND rhi_d3d12_blend_factor(u32 factor, bool destination);

static ID3D12PipelineState *rhi_d3d12_create_graphics_pso(
```

Do not change the definition at line 3609, the call sites at lines 3555-3560, or any other line.

- [x] **Step 3: Verify GREEN**

```bash
python3 engine/tests/test_static_call_order.py .; echo "exit: $?"
ctest --test-dir build-predict -R '^test_static_call_order$' --output-on-failure; echo "ctest exit: $?"
```

Expected: `static call order: 1123 files scanned, 0 findings`, `exit: 0`, and ctest reports `100% tests passed`.

- [x] **Step 4: Mutation check — remove the declaration, expect RED, restore it**

```bash
python3 - <<'EOF'
from pathlib import Path
p = Path('engine/src/rhi/rhi_d3d12.c')
s = p.read_text(encoding='utf-8')
decl = 'static D3D12_BLEND rhi_d3d12_blend_factor(u32 factor, bool destination);\n\n'
assert s.count(decl) == 1
p.write_text(s.replace(decl, ''), encoding='utf-8')
EOF
python3 engine/tests/test_static_call_order.py .; echo "mutated exit: $?"
git checkout -- engine/src/rhi/rhi_d3d12.c
python3 - <<'EOF'
from pathlib import Path
p = Path('engine/src/rhi/rhi_d3d12.c')
s = p.read_text(encoding='utf-8')
anchor = 'static ID3D12PipelineState *rhi_d3d12_create_graphics_pso(\n'
assert s.count(anchor) == 1
p.write_text(s.replace(anchor, 'static D3D12_BLEND rhi_d3d12_blend_factor(u32 factor, bool destination);\n\n' + anchor), encoding='utf-8')
EOF
python3 engine/tests/test_static_call_order.py .; echo "restored exit: $?"
git diff --stat
```

Expected: `mutated exit: 1` with the finding, `restored exit: 0`, and `git diff --stat` shows only `engine/src/rhi/rhi_d3d12.c` with 2 insertions.

- [x] **Step 5: Commit**

```bash
git add engine/src/rhi/rhi_d3d12.c
git status --short
git commit -m "rhi: declare the d3d12 blend factor helper before its caller"
```

Record the RED/GREEN/mutated/restored outputs verbatim in the task report.

---

### Task 3: Portable Lua pointer-text assertion

**Files:**
- Modify: `engine/tests/test_break_lua_table.c` (includes at line 8, helpers above `named_child` at line 155, `table_call_round_trips_light_userdata` at lines 402-449, new case after it, `RUN_TEST` list at line 1022)

**Interfaces:**
- Consumes: nothing from Tasks 1-2; this task is independent of them.
- Produces: `static bool is_hex_digit(char c)`, `static bool parse_pointer_text(const char *text, uintptr_t *out)`, and the test case `pointer_text_parser_accepts_only_hexadecimal_addresses`. `test_break_lua_table` passes 15 cases.

- [x] **Step 1: Confirm the current state**

```bash
cmake --build build-predict -j16 --target test_break_lua_table
./build-predict/test_break_lua_table | tail -2
```

Expected: `Results: 14 passed, 0 failed, 14 total`.

- [x] **Step 2: Add the two includes**

In `engine/tests/test_break_lua_table.c`, find this exact text (line 8):

```c
#include <string.h>
```

Replace it with:

```c
#include <string.h>
#include <errno.h>
#include <stdint.h>
```

- [x] **Step 3: Add the parser helpers**

Find this exact text (line 155, appears once):

```c
static u32 named_child(const BreakLuaTable *table, u32 parent, const char *name)
```

Insert immediately above it:

```c
/* ISO C leaves %p implementation-defined (case, 0x prefix, width), so the
 * text Lua produced is compared by value: an optional 0x/0X prefix, then
 * hexadecimal digits and nothing else. */
static bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool parse_pointer_text(const char *text, uintptr_t *out) {
    const char *digits = text;
    const char *cursor;
    unsigned long long value;
    if (!text || !out) return false;
    if (strncmp(text, "0x", 2) == 0 || strncmp(text, "0X", 2) == 0) digits = text + 2;
    if (*digits == '\0') return false;
    for (cursor = digits; *cursor != '\0'; ++cursor) {
        if (!is_hex_digit(*cursor)) return false;
    }
    errno = 0;
    value = strtoull(digits, NULL, 16);
    if (errno == ERANGE || value > (unsigned long long)UINTPTR_MAX) return false;
    *out = (uintptr_t)value;
    return true;
}

```

- [x] **Step 4: Remove the two unused locals**

Find this exact text (lines 407-408, appears once):

```c
    char expected_address[64];
    int expected_address_len;
```

Delete those two lines.

- [x] **Step 5: Replace the exact-byte comparison**

Find this exact text (lines 435-440, appears once):

```c
    expected_address_len = snprintf(expected_address, sizeof(expected_address),
                                    "userdata: %p", (void *)&token);
    ASSERT_TRUE(expected_address_len > 0);
    ASSERT_TRUE((usize)expected_address_len < sizeof(expected_address));
    ASSERT_EQ(info.value.as.s.len, (u32)expected_address_len);
    ASSERT_STR_EQ(info.value.as.s.data, expected_address);
```

Replace it with:

```c
    {
        char host_address[64];
        uintptr_t lua_address = 0u;
        uintptr_t host_address_value = 0u;
        ASSERT_TRUE(info.value.as.s.len >= sizeof("userdata: ") - 1u);
        ASSERT_EQ(info.value.as.s.len, (u32)strlen(info.value.as.s.data));
        ASSERT_TRUE(memcmp(info.value.as.s.data, "userdata: ",
                           sizeof("userdata: ") - 1u) == 0);
        ASSERT_TRUE(parse_pointer_text(info.value.as.s.data + sizeof("userdata: ") - 1u,
                                       &lua_address));
        ASSERT_TRUE(snprintf(host_address, sizeof(host_address), "%p", (void *)&token) > 0);
        ASSERT_TRUE(parse_pointer_text(host_address, &host_address_value));
        ASSERT_EQ(lua_address, host_address_value);
        ASSERT_EQ(lua_address, (uintptr_t)&token);
    }
```

- [x] **Step 6: Add the direct parser case**

Find this exact text (appears once, the definition at line 479):

```c
TEST(table_call_preserves_full_userdata_and_stops_at_threads)
{
```

Insert immediately above it:

```c
/* The portable pointer check depends on this parser accepting only an
 * optional 0x/0X prefix and hexadecimal digits: strtoull alone also accepts
 * a sign and leading whitespace. */
TEST(pointer_text_parser_accepts_only_hexadecimal_addresses)
{
    static const struct { const char *text; bool ok; uintptr_t value; } cases[] = {
        { "000000884a1ffcc0", true, (uintptr_t)0x884a1ffcc0ULL },
        { "000000884A1FFCC0", true, (uintptr_t)0x884a1ffcc0ULL },
        { "0x7ffce15f191c", true, (uintptr_t)0x7ffce15f191cULL },
        { "0X7FFCE15F191C", true, (uintptr_t)0x7ffce15f191cULL },
        { "0x0000000000000000", true, (uintptr_t)0 },
        { "00000000ffffffff", true, (uintptr_t)0xffffffffULL },
        { "(nil)", false, 0 },
        { "0x", false, 0 },
        { "", false, 0 },
        { "0x7ffce15f191cZ", false, 0 },
        { "7ffce15f191c ", false, 0 },
        { "-1", false, 0 },
        { "+1", false, 0 },
        { " 1", false, 0 },
        { "0x1p3", false, 0 },
        { "10000000000000000", false, 0 }
    };
    u32 i;
    for (i = 0u; i < (u32)(sizeof(cases) / sizeof(cases[0])); ++i) {
        uintptr_t parsed = (uintptr_t)0x5a5a5a5a5a5a5a5aULL;
        bool ok = parse_pointer_text(cases[i].text, &parsed);
        if (ok != cases[i].ok || (ok && parsed != cases[i].value)) {
            printf("  FAIL: %s:%d: case %u (%s) ok=%d value=%llx\n", __FILE__, __LINE__,
                   (unsigned)i, cases[i].text, (int)ok, (unsigned long long)parsed);
            g_test_fail++;
            return;
        }
    }
    /* On a target whose pointer is narrower than unsigned long long, a value
     * above UINTPTR_MAX must be rejected instead of truncated. This is a
     * preprocessor condition so that no compiler sees a constant `if`
     * condition, which some toolchains reject under warnings-as-errors. */
#if UINTPTR_MAX < UINTMAX_MAX
    {
        uintptr_t parsed = (uintptr_t)1u;
        ASSERT_FALSE(parse_pointer_text("ffffffffffffffff", &parsed));
        ASSERT_EQ(parsed, (uintptr_t)1u);
    }
#endif
}

```

- [x] **Step 7: Register the new case**

Find this exact text (line 1022, appears once):

```c
    RUN_TEST(table_call_round_trips_light_userdata);
```

Replace it with:

```c
    RUN_TEST(table_call_round_trips_light_userdata);
    RUN_TEST(pointer_text_parser_accepts_only_hexadecimal_addresses);
```

- [x] **Step 8: Build and run**

```bash
cmake --build build-predict -j16 --target test_break_lua_table 2>&1 | tail -3
./build-predict/test_break_lua_table | tail -3
```

Expected: the build prints no warning (the target uses `-Wall -Wextra -Werror -pedantic`), and the run prints `Results: 15 passed, 0 failed, 15 total`. If the build emits a warning about an unused function, check that Step 7 was applied.

- [x] **Step 9: Mutation checks — each must fail, and the suite must pass again after restoration**

For each mutation, apply the edit to a copy of the tree file, build, run, record the failing case, then restore with `git checkout -- engine/tests/test_break_lua_table.c` and re-apply Steps 2-7. Run the five mutations one at a time:

1. Different host address: change `(void *)&token` in the `snprintf(host_address, ...)` line to `(void *)&value`. Expected failure: `table_call_round_trips_light_userdata` at `lua_address != host_address_value`.
2. Base 10: change `strtoull(digits, NULL, 16)` to `strtoull(digits, NULL, 10)`. Expected failure: `table_call_round_trips_light_userdata` at `lua_address != (uintptr_t)&token`.
3. No prefix strip: delete the line `if (strncmp(text, "0x", 2) == 0 || strncmp(text, "0X", 2) == 0) digits = text + 2;`. Expected failure: `table_call_round_trips_light_userdata` at the `parse_pointer_text(info.value.as.s.data ...)` assertion.
4. No overflow check: delete the line `if (errno == ERANGE || value > (unsigned long long)UINTPTR_MAX) return false;`. Expected failure: `pointer_text_parser_accepts_only_hexadecimal_addresses` at case `10000000000000000`.
5. Permissive digit test: change the body of `is_hex_digit` to `return c != ' ';`. Expected failure: `pointer_text_parser_accepts_only_hexadecimal_addresses` at case `(nil)`.

A mutation that restores the exact-byte comparison has no local failure on glibc; its RED is the 14 remote MinGW runs. Record it as remote-only evidence, not as a local result.

- [x] **Step 10: Run the naming and encoding contracts**

```bash
cmake -DREPOSITORY_ROOT=$PWD -DSTAGE=4 -P engine/tests/test_repo_naming_contract.cmake 2>&1 | tail -1
cmake -DREPO_ROOT=$PWD -P engine/tests/test_source_encoding.cmake 2>&1 | tail -1
```

Expected: both exit 0.

- [x] **Step 11: Commit**

```bash
git add engine/tests/test_break_lua_table.c
git status --short
git commit -m "test: compare Lua pointer text by value"
```

The commit contains exactly that one file. Record the 15/15 output and the five mutation results verbatim in the task report.

---

### Task 4: Documentation, independent review, complete gate and delivery

**Files:**
- Modify: `docs/Implementation_Status.md` (append one dated section at the end)
- Modify: `docs/design/rhi_runtime_backend.md` (append one dated section at the end)
- Modify: `docs/design/lua_runtime.md` (append one dated section at the end)
- Modify: `docs/superpowers/plans/2026-12-21-windows-static-call-order.md` (this plan; check off completed steps)

**Interfaces:**
- Consumes: the Task 1-3 commits and their verbatim outputs.
- Produces: current documentation, an independent review result, a complete gate result on the final HEAD, and a pushed `master` whose remote Windows lanes are observed.

- [x] **Step 1: Append the documentation**

`docs/design/rhi_runtime_backend.md` — append:

```markdown
## 补充（2026-12-21）：D3D12 声明顺序缺陷与静态调用顺序合同

`18d6127c`（2026-12-16）在 `rhi_d3d12_create_graphics_pso` 中调用新的 `static` 辅助函数 `rhi_d3d12_blend_factor`，却把定义放在调用方之后且没有前向声明。该文件由 `#if defined(_WIN32)` 保护，Linux 门禁不会编译它；远端 `windows-d3d12` 连续 24 次在 Build 步骤失败（`rhi_d3d12.c:3555` 与 `:3609` 的三条 clang 错误），直到本切片才修复。修复是在调用方之前加一行前向声明（与 `rhi_vk.c:4794`、`rhi_d3d12.c:1846` 的既有写法一致），定义、映射与行为均未改变。

新增 `test_static_call_order`（`engine/tests/test_static_call_order.py`，标签 `headless;platform_contract`）以文本方式扫描 `engine/src` 与 `engine/apps` 的 `.c`/`.h`/`.m`/`.cpp`/`.hpp`（当前 1123 个文件），报告在文件内首次声明或定义之前被调用的 `static` 函数，并先运行 16 个内嵌自检。已知边界：只识别第 0 列开始的声明，不展开宏，不把取函数地址视为使用，不记录返回函数指针的函数；参数遮蔽后定义的 `static` 函数会产生误报，当前树中不存在。WARP GPU-runtime 与真机 GPU 步骤在本机仍未运行，构建转绿不等于 GPU 证据。
```

`docs/design/lua_runtime.md` — append:

```markdown
## 补充（2026-12-21）：lightuserdata 指针文本按值比较

`0d3952ca`（2026-12-17）把 `table_call_round_trips_light_userdata` 的指针文本断言改为与宿主 `snprintf("userdata: %p")` 的精确字节比较。ISO C 未规定 `%p` 的格式，远端 MinGW 作业因此连续 14 次失败（宿主渲染 `000000884A1FFCC0`，Lua 渲染 `000000884a1ffcc0`）。本切片改为按值比较：要求文本以 `userdata: ` 开头，其余部分只能是可选的 `0x`/`0X` 前缀加十六进制数字，并等于宿主 `%p` 渲染的数值；新增 `pointer_text_parser_accepts_only_hexadecimal_addresses` 直接覆盖解析器（两种大小写、两种前缀、`(nil)`、尾随字符、正负号、空白、溢出）。精确指针身份断言未变，vendored Lua 未修改。第 62 行关于脚本可观察 `%p` 地址的描述仍然成立。
```

`docs/Implementation_Status.md` — append a section titled `## 静态调用顺序合同与可移植指针文本（2026-12-21）` containing: the remote history (24 `windows-d3d12` failures, 14 `CI` failures, run ids `50732529053` and `50732529063`), the local RED/GREEN outputs from Tasks 1-3 with their actual counts, the mutation results, and the statement that the remote result is recorded only after the push (Step 6). Do not write a remote SHA, run id or "fixed remotely" before Step 6 has run.

- [x] **Step 2: Run the three repository contracts on the documentation HEAD**

```bash
cmake -DREPOSITORY_ROOT=$PWD -DSTAGE=4 -P engine/tests/test_repo_naming_contract.cmake 2>&1 | tail -1
cmake -DREPO_ROOT=$PWD -P engine/tests/test_source_encoding.cmake 2>&1 | tail -1
cmake -DENGINE_SOURCE_DIR=$PWD/engine -DREPOSITORY_ROOT=$PWD \
  -DPLAN_FILE=$PWD/docs/superpowers/plans/2026-11-03-core-app-integration.md \
  -DDESIGN_FILE=$PWD/docs/design/core_app_integration.md \
  -DGIT_EXECUTABLE=$(command -v git) \
  -P engine/tests/test_core_app_naming_contract.cmake 2>&1 | tail -1
```

Expected: all three exit 0. A naming-contract failure on the appended text must be fixed by rewording the documentation, never by editing the contract.

- [x] **Step 3: Commit the documentation**

```bash
git add docs/Implementation_Status.md docs/design/rhi_runtime_backend.md docs/design/lua_runtime.md docs/superpowers/plans/2026-12-21-windows-static-call-order.md
git status --short
git commit -m "docs: record static call order contract and portable pointer text"
```

This commit does not claim its own push.

- [x] **Step 4: Obtain an independent review**

Dispatch a fresh `coder` reviewer with the design, this plan and the diff `b3e79140..HEAD`. Ask it to verify, reading only: that only the four allowed `engine/` files changed; that the contract is RED on the pre-fix file and GREEN on the fixed one; that no assertion other than the pointer-text comparison changed; that the documentation matches the executed evidence and claims no remote result; and that the contract's known limits are stated. Resolve any Critical or Important finding with a failing test before continuing.

Actual result: a fresh reviewer (`agent-944`) returned **Ready to merge: No** with no Critical and one
Important finding: this plan ticked Steps 5-8, which had not been executed, and left Steps 1-3 unticked
although `a12c8a4d` executed and committed them. The tick state was corrected in the fix wave. Three
Minors were also reported and handled in the same wave: the narrow-pointer guard in
`pointer_text_parser_accepts_only_hexadecimal_addresses` is now a preprocessor condition
(`#if UINTPTR_MAX < UINTMAX_MAX`) so that MSVC `/W4 /WX` does not see a constant `if` condition; the
design's regex count for recognised declarations was replaced with a reproducible figure; and the
`.c`/`.h`/`.m` scope limit is now stated. The reviewer reproduced the RED finding on the pre-fix file,
the GREEN result on the current file, exit 2 on a wrong self-test expectation, and 15/15 for the Lua
suite, and verified the naming contract and formatting.

Scoped rereview of the fix wave (`016905e3`): **Ready to merge: No** with no Critical/Important and two
Minors: the design still quoted a regex count that was not a regex result (corrected to 7312 (file,
name) declarations over 7069 names and 7602 regex-matched lines, every one recognised), and the plan's
copy of the rhi note still said `.c`/`.h`/`.m` (corrected to match the live note). Both were fixed in a
second documentation-only wave; the rereview verified the tick state, the preprocessor guard, the
extended scan scope and that the plan's code blocks reproduce the committed files byte for byte.

- [x] **Step 5: Run the complete gate on the exact final HEAD**

```bash
git status --short
git diff --check
cmake --build build-predict -j16 > /tmp/sco-gate-build.log 2>&1; echo "build exit: $?"
ctest --test-dir build-predict --output-on-failure -j3 > /tmp/sco-gate-ctest.log 2>&1; echo "ctest exit: $?"
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure > /tmp/sco-gate-contracts.log 2>&1; echo "contracts exit: $?"
```

Capture the complete output and exit codes. The expected result is **685 registered, 0 failures, 4 configuration skips** (`test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, `test_core_app_nm_symbol_missing_unsupported`), then **3/3** contracts. Report the actual result, including any timing-sensitive failure, rather than forcing the expected count. Do not substitute an isolated retry for a green full run. Do not run anything else in parallel with the gate.

Actual result on `e1d448f2` (task `bash-17fjw2pp`, logs `/tmp/sco-gate-{build,ctest,contracts}.log`):
build exit 0; unfiltered `ctest -j3` **100% tests passed, 0 tests failed out of 685 (515.42 seconds)**;
the four configuration skips unchanged; `test_static_call_order` (#208) 2.52 s, `test_break_lua_table`
(#430) passed, #310 2.45 s, #327 32.60 s; contracts **3/3 (56.79 seconds)**; HEAD unchanged and tree
clean. The documentation commit `e1d448f2` was the final HEAD; the record in Step 8 changes the
documentation HEAD again, so the gate is repeated on that commit before the second push.

- [x] **Step 6: Push and verify remote identity**

```bash
git fetch origin
git status --short
git rev-list --left-right --count HEAD...origin/master
git push origin master
git fetch origin
git status --short
git rev-parse HEAD
git rev-parse origin/master
git rev-list --left-right --count HEAD...origin/master
```

Require a clean tree, identical local/remote SHA and left/right **0 0**.

Actual result: `git push origin master` printed `d63afa88..e1d448f2  master -> master`, exit 0;
`git ls-remote origin refs/heads/master` = local HEAD = `e1d448f2dceb3c6e6a4441b4589dfaca23835260`;
left/right `0 0`; tree clean.

- [x] **Step 7: Observe the remote Windows lanes**

```bash
gh run list --repo konyka/break --commit "$(git rev-parse HEAD)" --limit 10
gh run view <windows-d3d12 run id> --repo konyka/break
gh run view <CI run id> --repo konyka/break
gh run view <CI run id> --repo konyka/break --json jobs
```

The two lanes are confirmed only when `windows-d3d12` reaches `completed/success` and the `CI` job `lane-headless-windows-mingw` (`Windows + MinGW GCC (headless)`) is `success`. If either fails, read `--log-failed`, record the actual message, and do not describe the defect as fixed remotely. Any further fix is a new RED/GREEN cycle, not an edit to this record.

Actual result for `e1d448f2`: `windows-d3d12` run `50780277906` **completed/success** (17m24s, every
step success including Build and the WARP steps); `proton-d3d12` run `50783185606` success; `QUIC Weak
Network` run `50780277923` success. `CI` run `50780278004` concluded **failure** with 24 success,
3 skipped and 1 cancelled of 28 jobs: `Windows + MinGW GCC (headless)` (job `156704602925`) is
**success**, as is `Windows + MSVC (headless)`. The only non-success job is `iOS native Metal
build-only` (job `156704602995`): **cancelled with steps=0 and an empty `runner_name`**, never
acquired by a runner in 15m18s; the same job succeeded in 82 seconds on `d63afa88`. It is an
infrastructure cancellation, not a test failure, and was not caused by this slice.

- [ ] **Step 8: Record the remote result**

After Step 7, append to `docs/Implementation_Status.md` the observed run ids, conclusions and the exact failing or passing lines. If the result is green, the documentation may then say the two lanes are green for this commit; if not, it says what failed. Commit that record, rerun the complete gate on the resulting documentation HEAD (Step 5), and push again (Step 6). Do not mark the overall CryENGINE parity goal complete.

Recording so far (this commit): `docs/Implementation_Status.md` now carries the local gate on `e1d448f2`,
the push, and the observed remote result of `e1d448f2` (`windows-d3d12` success, MinGW and MSVC jobs
success, iOS job cancelled before a runner was assigned). This box stays unticked until the complete
gate has been repeated on this documentation HEAD and the second push has been verified; ticking it
inside this commit would claim work that has not happened yet. The result of that repeated gate and
push is recorded in the slice ledger `.superpowers/sdd/2026-12-21-windows-static-call-order/progress.md`,
which is not tracked.
