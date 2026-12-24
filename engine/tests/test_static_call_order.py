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
    ('storage class on its own line',
     'int use(int x) { return helper(x); }\n'
     'static\n'
     'int helper(int x) { return x + 1; }\n', 1),
    ('declarator parenthesis on the next line',
     'int use(int x) { return helper(x); }\n'
     'static int helper\n'
     '(int x) { return x + 1; }\n', 1),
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
            continuing = depth > 0 or not seen_paren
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
