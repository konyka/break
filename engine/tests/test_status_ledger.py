#!/usr/bin/env python3
"""Status ledger contract.

`docs/cross_engine/cryengine_parity_status.md` is the current-status reference
of the World replication line. This contract checks it against the tree without
Git, so it also runs in a shallow CI checkout and in a clean-room export:

- every Delivered row names a capability, an eight-digit commit, an anchor
  file, an anchor literal that the file contains, and a registered test;
- the Open table is present and non-empty;
- every Kept row (a statement that is stale but stays in place, because it is a
  dated record or because another document cites its line by number) is still
  on its line; a later edit of such a line must update the ledger;
- each document of the line ends with a section that points at the ledger;
- the clauses that the ledger corrected in place are gone, and the one
  mid-document pointer the correction added is present.

Git-dependent properties (the commit is an ancestor of HEAD, the commit
introduced the anchor literal) are verified once at delivery time by
`engine/tests/verify_status_ledger.py`, not here: a depth-1 clone cannot
answer them.

Usage: test_status_ledger.py [REPOSITORY_ROOT]
Exit codes: 0 clean, 1 findings, 2 self-test failure or unreadable input.
"""
import re
import sys
from pathlib import Path

LEDGER = 'docs/cross_engine/cryengine_parity_status.md'
ENGINE_CMAKE = 'engine/CMakeLists.txt'
TESTS_DIR = 'engine/tests'
ROW = re.compile(r'^\|\s*(.+?)\s*\|\s*`([0-9a-f]{8})`\s*\|\s*`([^`]+)`\s*\|\s*`([^`]+)`\s*\|\s*`([A-Za-z0-9_]+)`\s*\|$')
KEPT_ROW = re.compile(r'^\|\s*`([^`]+):(\d+)`\s*\|\s*`([^`]+)`\s*\|\s*(.+?)\s*\|$')
COMMIT = re.compile(r'\A[0-9a-f]{8}\Z')
# The nine documents of the line; each must end with a section naming the ledger.
DOCUMENTS = (
    'docs/design/ecs_snapshot_replication_aoi.md',
    'docs/design/runtime_world_aoi_integration.md',
    'docs/Implementation_Status.md',
    'docs/cross_engine/missing_capabilities.md',
    'docs/design/online_session_network.md',
    'docs/design/core_app_integration.md',
    'docs/design/session_protocol.md',
    'docs/design/runtime_network.md',
    'docs/design/runtime_message_model.md',
)
LEDGER_NAME = 'cryengine_parity_status.md'
MIN_DELIVERED = 40
MIN_OPEN = 5
MIN_KEPT = 8
# (document, clause) that a same-line correction put on a line in the middle of
# the document, where the closing-section check does not reach. It is a pointer;
# it removes no claim.
REQUIRED = (
    ('docs/design/online_session_network.md',
     '见本文件 2026-12-14 缺口清单'),
)
# (document, retired clause). Each clause was false of the tree and sat in a
# section the document presents as current; the same-line correction replaced
# it without changing the number of lines. A line that another document cites
# by number is never rewritten, so it is not listed here.
RETIRED = (
    ('docs/cross_engine/missing_capabilities.md',
     '`core_app` 没有客户端模式'),
    ('docs/cross_engine/missing_capabilities.md',
     '关卡中每连接一个由其输入驱动的用户实体、物理角色、槽实体与持久身份绑定'),
    ('docs/cross_engine/missing_capabilities.md',
     'Session/bridge 的完整接线：BRWD message ID、registry、fragment 映射、认证 phase、completion drain'),
    ('docs/cross_engine/missing_capabilities.md',
     '仍缺完整生产客户端、预测器与生产 `break_ecs_replication` 快照流的完整接线'),
    ('docs/cross_engine/missing_capabilities.md',
     '接收方 inbound 应用到 simulation、共享 live World、预测回滚'),
    ('docs/cross_engine/missing_capabilities.md',
     '需要 `--level-user-interest-radius`（`runtime_world_aoi_integration.md:245`）'),
    ('docs/cross_engine/missing_capabilities.md',
     '跨 World 持久身份（`docs/Implementation_Status.md` 约 14157 行'),
    ('docs/design/core_app_integration.md',
     'CLI 仍未接入'),
    ('docs/design/core_app_integration.md',
     '当前尚未实现更高 CSNP 的换代和 CLI'),
)


class Registry:
    """Names of tests registered by CMake or defined by a direct C test."""

    def __init__(self, root):
        cmake = (root / ENGINE_CMAKE).read_text(encoding='utf-8', errors='replace')
        self.plain = set(re.findall(r'add_test\(NAME\s+([A-Za-z0-9_]+)', cmake))
        self.variables = re.findall(r'add_test\(NAME\s+([A-Za-z0-9_]+)_\$\{([A-Za-z0-9_]+)\}', cmake)
        self.lists = {}
        for match in re.finditer(r'foreach\((\w+)\s+IN\s+ITEMS\s+([^)]+)\)', cmake):
            self.lists[match.group(1)] = match.group(2).split()
        self.direct = set()
        for path in sorted((root / TESTS_DIR).glob('*.c')):
            text = path.read_text(encoding='utf-8', errors='replace')
            self.direct |= set(re.findall(r'^TEST\(([A-Za-z0-9_]+)\)', text, re.M))

    def has(self, name):
        if name in self.plain or name in self.direct:
            return True
        for base, variable in self.variables:
            if name.startswith(base + '_'):
                for value in self.lists.get(variable, []):
                    if name == base + '_' + value:
                        return True
        return False


def parse_rows(text):
    """Delivered rows, Open rows and Kept rows of the ledger."""
    delivered = []
    open_rows = []
    kept = []
    section = ''
    for line in text.split('\n'):
        if line.startswith('## '):
            section = line[3:].strip()
            continue
        match = ROW.match(line)
        if match:
            delivered.append((section, match.group(1), match.group(2), match.group(3),
                              match.group(4), match.group(5)))
            continue
        if not line.startswith('| ') or line.startswith('|---'):
            continue
        cells = [cell.strip() for cell in line.strip().strip('|').split('|')]
        if section.startswith('仍开放') and len(cells) >= 2 and cells[0] and not cells[0].startswith('能力'):
            open_rows.append((cells[0], cells[1]))
        elif section.startswith('保持原文'):
            match = KEPT_ROW.match(line)
            if match:
                kept.append((match.group(1), int(match.group(2)), match.group(3)))
    return delivered, open_rows, kept


def check_fields(capability, commit, anchor_file, text, literal, test, test_registered):
    """Findings for one Delivered row. `text` is None when the file cannot be read."""
    findings = []
    if not capability:
        findings.append('empty capability')
    if not COMMIT.match(commit):
        findings.append(f'commit is not eight lower-case hex digits: {commit!r}')
    if text is None:
        findings.append(f'anchor file cannot be read: {anchor_file}')
    elif literal not in text:
        findings.append(f'anchor literal {literal!r} not found in {anchor_file}')
    if not test_registered:
        findings.append(f'test is not registered: {test}')
    return findings


def check_row(row, root, registry):
    """Findings for one Delivered row: (section, capability, commit, file, literal, test)."""
    _, capability, commit, anchor_file, literal, test = row
    try:
        text = (root / anchor_file).read_text(encoding='utf-8', errors='replace')
    except OSError:
        text = None
    return check_fields(capability, commit, anchor_file, text, literal, test, registry.has(test))


def check_kept(row, root):
    """Findings for one Kept row: (document, line, clause). The caller
    prefixes the document and the line, so a finding repeats neither."""
    document, number, clause = row
    try:
        lines = (root / document).read_text(encoding='utf-8').split('\n')
    except OSError:
        return [f'{document} cannot be read']
    if number < 1 or number > len(lines):
        return ['line does not exist']
    if clause not in lines[number - 1]:
        return [f'kept clause is no longer on the line: {clause!r}']
    return []


def check_document(text):
    """The last section of the document names the ledger."""
    lines = text.split('\n')
    start = None
    for index, line in enumerate(lines):
        if line.startswith('## '):
            start = index
    if start is None:
        return 'no section heading'
    if LEDGER_NAME not in '\n'.join(lines[start:]):
        return f'the last section does not name {LEDGER_NAME}'
    return None


PARSE_TESTS = (
    ('a well-formed row is parsed',
     '## 已交付\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '| x | `8183f552` | `a.c` | `sym` | `t` |\n',
     1, 0, 0),
    ('a row with a short commit is not a Delivered row',
     '## 已交付\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '| x | `8183f55` | `a.c` | `sym` | `t` |\n',
     0, 0, 0),
    ('a row with an upper-case commit is not a Delivered row',
     '## 已交付\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '| x | `8183F552` | `a.c` | `sym` | `t` |\n',
     0, 0, 0),
    ('a row with a backtick inside the literal is not a Delivered row',
     '## 已交付\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '| x | `8183f552` | `a.c` | `sy`m` | `t` |\n',
     0, 0, 0),
    ('open rows are counted under their heading only',
     '## 已交付\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '| x | `8183f552` | `a.c` | `sym` | `t` |\n'
     '## 仍开放\n| 能力 | 文档 |\n|---|---|\n| y | z |\n',
     1, 1, 0),
    ('the header row is not an open row',
     '## 仍开放\n| 能力 | 文档 |\n|---|---|\n',
     0, 0, 0),
    ('a kept row is parsed',
     '## 保持原文的过时语句\n| 位置 | 过时语句 | 引用它的行 |\n|---|---|---|\n'
     '| `docs/a.md:3` | `old` | `docs/b.md:7` |\n',
     0, 0, 1),
    ('the kept header row is not a kept row',
     '## 保持原文的过时语句\n| 位置 | 过时语句 | 引用它的行 |\n|---|---|---|\n',
     0, 0, 0),
)

FIELD_TESTS = (
    ('a row whose fields all hold has no finding',
     ('x', '8183f552', 'a.c', 'sym', 't'), 'sym', True, 0),
    ('a short commit is a finding',
     ('x', '8183f55', 'a.c', 'sym', 't'), 'sym', True, 1),
    ('an upper-case commit is a finding',
     ('x', '8183F552', 'a.c', 'sym', 't'), 'sym', True, 1),
    ('an unreadable anchor file is a finding',
     ('x', '8183f552', 'a.c', 'sym', 't'), None, True, 1),
    ('a missing anchor literal is a finding',
     ('x', '8183f552', 'a.c', 'sym', 't'), 'other', True, 1),
    ('an unregistered test is a finding',
     ('x', '8183f552', 'a.c', 'sym', 't'), 'sym', False, 1),
    ('an empty capability is a finding',
     ('', '8183f552', 'a.c', 'sym', 't'), 'sym', True, 1),
)


def run_self_tests():
    failures = []
    for label, text, want_delivered, want_open, want_kept in PARSE_TESTS:
        delivered, open_rows, kept = parse_rows(text)
        got = (len(delivered), len(open_rows), len(kept))
        if got != (want_delivered, want_open, want_kept):
            failures.append(f'{label}: want {(want_delivered, want_open, want_kept)}, got {got}')
    for label, row, text, registered, want in FIELD_TESTS:
        capability, commit, anchor_file, literal, test = row
        got = check_fields(capability, commit, anchor_file, text, literal, test, registered)
        if len(got) != want:
            failures.append(f'{label}: want {want} findings, got {len(got)}: {got}')
    tail = '## 现状核对\n当前状态见 `cryengine_parity_status.md`。\n'
    if check_document(tail) is not None:
        failures.append('a closing section naming the ledger was rejected')
    if check_document('## 其他\n没有指针。\n') is None:
        failures.append('a document without the closing section was accepted')
    return failures


def main(argv):
    root = Path(argv[1]).resolve() if len(argv) > 1 else Path(__file__).resolve().parents[2]
    failures = run_self_tests()
    if failures:
        print('status ledger self-test FAILED:')
        for failure in failures:
            print('  ' + failure)
        return 2
    findings = []
    ledger_path = root / LEDGER
    if not ledger_path.is_file():
        findings.append(f'{LEDGER}: ledger is missing')
        ledger = ''
    else:
        try:
            ledger = ledger_path.read_text(encoding='utf-8')
        except OSError as error:
            print(f'{LEDGER}: cannot read: {error}')
            return 2
    try:
        registry = Registry(root)
    except OSError as error:
        print(f'{ENGINE_CMAKE}: cannot read: {error}')
        return 2
    delivered, open_rows, kept = parse_rows(ledger)
    seen = set()
    for row in delivered:
        capability = row[1]
        if capability in seen:
            findings.append(f'{LEDGER}: duplicate capability: {capability}')
        seen.add(capability)
        for problem in check_row(row, root, registry):
            findings.append(f'{LEDGER}: {capability}: {problem}')
    if len(delivered) < MIN_DELIVERED:
        findings.append(f'{LEDGER}: {len(delivered)} Delivered rows, at least '
                        f'{MIN_DELIVERED} required')
    if len(open_rows) < MIN_OPEN:
        findings.append(f'{LEDGER}: {len(open_rows)} Open rows, at least {MIN_OPEN} required')
    if len(kept) < MIN_KEPT:
        findings.append(f'{LEDGER}: {len(kept)} Kept rows, at least {MIN_KEPT} required')
    for row in kept:
        for problem in check_kept(row, root):
            findings.append(f'{LEDGER}: kept row {row[0]}:{row[1]}: {problem}')
    for document in DOCUMENTS:
        try:
            text = (root / document).read_text(encoding='utf-8')
        except OSError as error:
            print(f'{document}: cannot read: {error}')
            return 2
        problem = check_document(text)
        if problem is not None:
            findings.append(f'{document}: {problem}')
    for document, clause in RETIRED:
        try:
            text = (root / document).read_text(encoding='utf-8')
        except OSError as error:
            print(f'{document}: cannot read: {error}')
            return 2
        if clause in text:
            findings.append(f'{document}: retired clause is back: {clause[:48]}')
    for document, clause in REQUIRED:
        try:
            text = (root / document).read_text(encoding='utf-8')
        except OSError as error:
            print(f'{document}: cannot read: {error}')
            return 2
        if clause not in text:
            findings.append(f'{document}: required pointer is missing: {clause}')
    for finding in findings:
        print(finding)
    print(f'status ledger: {len(delivered)} delivered rows, {len(open_rows)} open rows, '
          f'{len(kept)} kept rows, {len(DOCUMENTS)} documents, {len(findings)} findings')
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
