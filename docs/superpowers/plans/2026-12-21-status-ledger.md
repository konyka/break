# Status Ledger Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give the World replication line one current-status reference that a test keeps true, correct the statements the documents present as current, and point every document of the line at that reference.

**Architecture:** A new ledger `docs/cross_engine/cryengine_parity_status.md` lists each delivered capability with its commit, an identity anchor in the tree and a registered test, plus the open boundaries and the statements that stay although stale. A new Python contract `test_status_ledger` checks the ledger against the tree without Git, checks that each of the nine documents ends with a section naming the ledger, checks that the clauses corrected in place are gone, and checks that each kept statement is still on its line. Ten same-line corrections replace false current-state statements in sections the documents present as current, without changing the number of lines, so the 56 line citations into these documents do not move. Statements that are stale but dated, or that another document cites by line number, stay and are listed in the ledger.

**Tech Stack:** Python 3 (standard library only), Markdown, CMake/CTest, Git.

## Global Constraints

- Implement `docs/superpowers/specs/2026-12-21-superseded-status-docs-design.md` (commits `4c321d1d`, `5d4e3512`, `eff4aa81`, `2e717e45`, `0d68edf8`).
- Work from `/home/timeshift/opensource/break` on authorized `master`. No new worktree, PR, force-push, dependency or branch.
- No production code changes. Under `engine/`, only `engine/tests/test_status_ledger.py` (new) and `engine/CMakeLists.txt` may change.
- Every same-line correction replaces text on one existing line. It never adds or removes a line, never changes the number of `|` characters on a table row, and never rewrites a dated delivery record. Appended sections go at the end of the file.
- Every file this plan creates or edits must pass `engine/tests/test_repo_naming_contract.cmake` at STAGE 4, which scans `engine/tests` and `docs/**/*.md` for a fixed list of role words and legacy engine prefixes. Read that file for the exact list; do not quote the list in any documentation, because the documentation is scanned too. If a document fails, reword the document, never the contract.
- The contract must not run Git. CI checkouts are shallow and the clean-room lane exports with `git archive`.
- Use `build-predict` (Unix Makefiles, Debug, `ENGINE_BUILD_TESTS=ON`, `BREAK_ENABLE_SNOWFLAKE=ON`, `CORE_APP_ENABLE_NETWORK=ON`). Reconfigure after editing `engine/CMakeLists.txt`: `cmake -S engine -B build-predict`.
- Do not run builds or tests in parallel with the complete gate; timing-sensitive network tests are affected.
- Never claim a gate, review or delivery that was not executed. Remote evidence comes only from `gh run view` after the push.
- `#326` (`test_core_app_network_identity_directory_concurrent`) stays an open, unattributed item; do not describe it as fixed.

## File structure

- `engine/tests/test_status_ledger.py`: new Python contract; ledger parser, row checks, document checks, self-tests.
- `engine/CMakeLists.txt`: registers `test_status_ledger` next to `test_static_call_order`.
- `docs/cross_engine/cryengine_parity_status.md`: new ledger, three tables.
- Three documents take same-line corrections (`docs/cross_engine/missing_capabilities.md`, `docs/design/core_app_integration.md`, `docs/design/online_session_network.md`); all nine get one appended closing section.
- `docs/Implementation_Status.md`: the slice's own delivery entry, appended at the end like every other slice.

---

### Task 1: Ledger contract (RED)

**Files:**
- Create: `engine/tests/test_status_ledger.py`
- Modify: `engine/CMakeLists.txt:5541` (insert after the `set_tests_properties(test_static_call_order ...)` block)

**Interfaces:**
- Consumes: nothing from earlier tasks.
- Produces: CTest test `test_status_ledger`, labels `headless;platform_contract`, command `python3 engine/tests/test_status_ledger.py <repo root>`. Exit codes: 0 clean, 1 findings, 2 self-test failure or unreadable input. Task 2 turns it from exit 1 to exit 0.

- [ ] **Step 1: Write the contract script**

Create `engine/tests/test_status_ledger.py` with exactly this content:

```python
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
```

- [ ] **Step 2: Register the test in CMake**

In `engine/CMakeLists.txt`, directly after

```cmake
    set_tests_properties(test_static_call_order PROPERTIES
        LABELS "headless;platform_contract")
```

add

```cmake
    add_test(NAME test_status_ledger
        COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_status_ledger.py
            ${CMAKE_CURRENT_SOURCE_DIR}/..)
    set_tests_properties(test_status_ledger PROPERTIES
        LABELS "headless;platform_contract")
```

- [ ] **Step 3: Run the contract directly and confirm RED**

Run: `python3 engine/tests/test_status_ledger.py`
Expected: exit 1, the last line `status ledger: 0 delivered rows, 0 open rows, 0 kept rows, 9 documents, 23 findings`, the first finding `docs/cross_engine/cryengine_parity_status.md: ledger is missing`, and the last finding `docs/design/online_session_network.md: required pointer is missing: 见本文件 2026-12-14 缺口清单`.

- [ ] **Step 4: Reconfigure and confirm CTest fails**

Run: `cmake -S engine -B build-predict && ctest --test-dir build-predict -R '^test_status_ledger$' --output-on-failure`
Expected: `test_status_ledger` fails (`Failed`); `ctest --test-dir build-predict -N | tail -1` prints `Total Tests: 686`.

- [ ] **Step 5: Commit**

```bash
git add engine/tests/test_status_ledger.py engine/CMakeLists.txt
git commit -m "test: add the status ledger contract (RED)"
```

---

### Task 2: Ledger, corrections and closing sections (GREEN)

**Files:**
- Create: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/cross_engine/missing_capabilities.md` lines 81, 83, 138, 140, 208, 314, 316 and its end
- Modify: `docs/design/core_app_integration.md` lines 33, 41 and its end
- Modify: `docs/design/online_session_network.md` line 189 and its end
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`, `docs/design/runtime_world_aoi_integration.md`, `docs/design/session_protocol.md`, `docs/design/runtime_network.md`, `docs/design/runtime_message_model.md`, `docs/Implementation_Status.md`: their ends

**Interfaces:**
- Consumes: `test_status_ledger` from Task 1.
- Produces: the ledger, 10 same-line corrections, nine closing sections. After this task `python3 engine/tests/test_status_ledger.py` exits 0.

- [ ] **Step 1: Write the ledger**

Create `docs/cross_engine/cryengine_parity_status.md` with exactly this content:

```markdown
# World 复制线的当前状态

本文是 World 复制、按连接裁剪、权威合并、客户端视角、身份目录与关卡多用户这条线的当前状态单点参考。“交付”表每项给出交付提交、该提交在树中留下的身份锚点、以及覆盖它的已注册测试；“仍开放”表列出各文档仍写作未交付、而树中没有交付的边界；“保持原文的过时语句”表列出按日期追加的记录里已被取代、或被其它文档按行号引用而不能改写的语句。

阅读规则：各文档按日期追加的交付日志保持原文；它们与本表冲突时以本表为准。本表由 `engine/tests/test_status_ledger.py`（CTest `test_status_ledger`）对树核对，不依赖 Git。Git 相关的两项（提交是 HEAD 的祖先、锚点文本由该提交引入该文件）由 `engine/tests/verify_status_ledger.py` 在交付时于完整克隆中核对。

## 交付

| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |
|---|---|---|---|---|
| core_app 启用 World 复制 | `8183f552` | `engine/apps/core_app/main.c` | `"--world-replication"` | `test_core_app_network_world` |
| World delta 线上格式与 Session 接线 | `a900c257` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_WORLD_DELTA` | `test_world_session` |
| 分片 Session 桥与真实 socket loopback | `ec6cf06e` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT` | `test_break_replication_session` |
| 重组池周期过期调度 | `a5e5f44f` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembly_pool_set_expiry_schedule` | `test_break_replication_fragment` |
| core_app aspect 复制与 drain | `f32e3d73` | `engine/apps/core_app/main.c` | `"--aspect-replication"` | `test_core_app_network_aspect` |
| Runtime World adapter 由 core_app 注册 | `52a2fc2f` | `engine/apps/core_app/core_app_net_transport.c` | `core_app_net_transport_world_adapter_register` | `test_core_app_net_transport` |
| Runtime snapshot notice 数据面 | `14309349` | `engine/src/runtime/runtime_world_session.c` | `break_runtime_world_session_submit_publish_current` | `test_runtime_world_session` |
| 服务端自动换级 | `592095d2` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_advance_level` | `test_core_app_net_transport` |
| 生产客户端 level rebaseline | `aacb91dc` | `engine/apps/core_app/core_app_remote.c` | `network_client_rebaseline` | `test_core_app_network_remote_world` |
| 可靠每 epoch World 发布 | `fecfdcf8` | `engine/src/ecs/world_session.h` | `break_world_session_publish_from_log` | `test_world_session` |
| adapter 日志模式 | `a53aac0d` | `engine/src/runtime/runtime_world_session.c` | `runtime_world_drop_reader` | `test_runtime_world_session` |
| core_app --world-reliable 改走 adapter 日志模式 | `8d584134` | `engine/apps/core_app/core_app_net_transport.c` | `publish_log_max_unacked` | `test_core_app_net_transport` |
| publication 路径按连接裁剪 | `491ffa02` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_keep` | `test_core_app_network_world_prediction_interest` |
| 可靠日志路径按连接裁剪 | `61381f6e` | `engine/apps/core_app/core_app_net_transport.c` | `latches the viewer afresh` | `test_core_app_network_world_reliable_prediction_interest` |
| delta CREATE 按 wire 编号放置 | `572de061` | `engine/src/ecs/ecs_internal.h` | `Entity world_create_entity_at(World *world, Entity wanted);` | `test_ecs_replication` |
| 二维预测体 | `f2030fbc` | `engine/apps/core_app/core_app_network.c` | `static u64 prediction_ring_distance(i32 from, i32 to) {` | `test_core_app_network` |
| 三维预测体 | `5a737773` | `engine/apps/core_app/core_app_network.h` | `#define CORE_APP_PREDICTION_STATE_BYTES 24u` | `test_core_app_network` |
| 按物理距离裁剪 level users | `a6ec4303` | `engine/apps/core_app/core_app_net_transport.c` | `level_user_interest_radius` | `test_core_app_net_transport` |
| 固定诊断对象裁剪 | `de96f8af` | `engine/apps/core_app/core_app_net_transport.c` | `interest_cull_fixed_objects` | `test_core_app_net_transport` |
| 按身份组裁剪 | `5065659f` | `engine/apps/core_app/core_app_net_transport.c` | `prediction_interest_same_group` | `test_core_app_net_transport` |
| 预测槽设备身份 | `0f50fb87` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_identity` | `test_core_app_net_transport` |
| 匿名预测槽 | `075757ac` | `engine/apps/core_app/main.c` | `"--prediction-anonymous"` | `test_core_app_network_world_prediction_anonymous` |
| 身份目录持久化到文件 | `9080ce8f` | `engine/apps/core_app/main.c` | `"--identity-directory-file"` | `test_core_app_net_transport` |
| 共享文件身份目录 | `72c63755` | `engine/apps/core_app/main.c` | `"--identity-directory-shared-file"` | `test_core_app_network_shared_identity` |
| 远程 mTLS 身份目录 | `a6364b09` | `engine/apps/core_app/main.c` | `"--identity-directory-address"` | `test_core_app_network_identity_directory_remote` |
| 关卡多用户与物理角色 | `8223d3ab` | `engine/apps/core_app/main.c` | `"--level-users"` | `test_core_app_network_world_level_users` |
| 权威合并接到连接生命周期 | `920a1bcd` | `engine/apps/core_app/core_app_net_transport.c` | `net_client_view_open` | `test_core_app_network_world_client_view` |
| 生产客户端发送视角偏航 | `799e2ce9` | `engine/apps/core_app/core_app_remote.c` | `view_sent` | `test_core_app_network_remote_client_view` |
| 视角偏航驱动移动方向 | `b88d2fde` | `engine/apps/core_app/core_app_remote_input.c` | `const f64 sy = sin(input->view_yaw);` | `test_core_app_network_remote_turn_move` |
| 视角方向驱动开火 | `b36ec634` | `engine/apps/core_app/core_app_remote_input.c` | `out->max_distance = 2000.0f;` | `test_core_app_network_remote_input_fire` |
| 客户端角色预测与校正 | `3c907e3a` | `engine/apps/core_app/core_app_remote.h` | `predict_reconciles` | `test_core_app_network_remote_level_user_move` |
| 服务端步校正的复审修正 | `e593bee5` | `engine/apps/core_app/core_app_remote.c` | `remote_prediction_first_pending_matches` | `test_core_app_network_remote_level_user_move` |
| 预测表现 mirror | `6875776f` | `engine/apps/core_app/core_app_remote.h` | `core_app_remote_prediction_world` | `test_core_app_network_remote_level_user_move` |
| 跨 World 持久身份映射 | `a6b3523f` | `engine/src/ecs/net_entity_map.h` | `BreakNetEntityId` | `test_net_entity_map` |
| AOI scope 到谓词的适配器 | `6a16139e` | `engine/src/ecs/net_entity_map.h` | `break_net_entity_scope_keep` | `test_net_entity_map` |
| 指标远程传输 | `baf4a14b` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_push_http` | `test_runtime_metrics` |
| 指标快照历史 | `97271caa` | `engine/src/runtime/runtime_metrics.h` | `BreakRuntimeMetricsHistory` | `test_runtime_metrics` |
| 指标告警边沿投递 | `ee5a62df` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_encode_alert_edges` | `test_runtime_metrics` |
| 生产远端客户端 | `11393b37` | `engine/apps/core_app/main.c` | `"--connect"` | `test_core_app_network_remote_world` |
| 只读 World snapshot publication | `97406a1a` | `engine/src/ecs/world_snapshot_publication.h` | `BreakWorldSnapshotPublication` | `test_world_snapshot_publication` |
| BRWD/v1 World delta codec | `34b882c3` | `engine/src/ecs/world_delta_wire.h` | `BREAK_WORLD_DELTA_WIRE_VERSION` | `test_world_delta_wire` |
| aspect drain 与 BRA1 schema-hash 校验 | `0a13971a` | `engine/src/network/break_online_aspect_session.c` | `break_aspect_session_drain` | `test_break_online_aspect_session` |
| TLS 传输模式 | `576430fd` | `engine/src/network/break_net_adapter.h` | `break_net_reactor_set_tls` | `test_break_net_tls` |
| AUTH-v2 会话握手 | `aa57893c` | `engine/src/network/break_session.h` | `break_session_set_auth` | `test_break_session` |
| 生产远端复活回路 | `e4e73591` | `engine/tests/test_core_app_remote_input_fire.cmake` | `EXPECT_REVIVE` | `test_core_app_network_remote_input_revive` |

## 仍开放

| 能力 | 文档中的位置 |
|---|---|
| editor 的 aspect 接线 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`:169` |
| 权威 simulation 合并 | `docs/design/ecs_snapshot_replication_aoi.md:278`、`:287`、`docs/cross_engine/missing_capabilities.md:81`、`:1375` |
| 完整资产链 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`docs/cross_engine/missing_capabilities.md:315` |
| `break_aoi` 网格接入 `core_app`（有意不接） | `docs/cross_engine/missing_capabilities.md:97`、`:316`、`docs/design/runtime_world_aoi_integration.md:234` |
| 槽号不按 `key_id` 固定 | `docs/Implementation_Status.md:15514`、`docs/cross_engine/missing_capabilities.md:1419`、`docs/design/core_app_integration.md:2175` |
| 远端用户的交互、碰撞、渲染与存档 | `docs/Implementation_Status.md:15618`、`docs/cross_engine/missing_capabilities.md:1463`、`docs/design/core_app_integration.md:2264` |
| 跨机、公网与实体平台验收 | `docs/design/online_session_network.md:827` |
| 多副本目录服务与跨实例状态交接 | `docs/cross_engine/missing_capabilities.md:1511`、`:1514` |
| 按连接选择性公开 `key_id` | `docs/Implementation_Status.md:15653`、`docs/cross_engine/missing_capabilities.md:1467` |
| 对端语音混音器接入生产客户端 | `docs/cross_engine/missing_capabilities.md:208`、`:538` |
| 视线按视角方向结算 | `docs/design/ecs_snapshot_replication_aoi.md:750` |
| 梯子、抓重物与趴下圆柱限制 | `docs/design/ecs_snapshot_replication_aoi.md:763` |
| AOI scope 谓词未被生产调用 | `docs/cross_engine/missing_capabilities.md:82` |

## 保持原文的过时语句

| 位置 | 过时语句 | 引用它的行 |
|---|---|---|
| `docs/design/ecs_snapshot_replication_aoi.md:3` | `formal runtime/session integration is a separate boundary` | `docs/design/runtime_message_model.md:322`（`1-20`） |
| `docs/design/ecs_snapshot_replication_aoi.md:153` | `formal runtime/session publication integration` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:154` | `Wire schema/tick fields` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:156` | `client prediction/rollback` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:157` | `Real Snowflake registration/socket send integration` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:158` | `security/authentication` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:160` | `cross-World persistent NetEntityId` | 无（现状表自身） |
| `docs/design/ecs_snapshot_replication_aoi.md:369` | `所以生产路径仍向每个连接发送完整 World` | `docs/cross_engine/missing_capabilities.md:82` |
| `docs/design/ecs_snapshot_replication_aoi.md:750` | `服务端还没有用视角方向结算开火或视线` | `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md:10` |
| `docs/design/runtime_network.md:19` | `生产客户端预测回滚集成` | `docs/cross_engine/missing_capabilities.md:141`、`:313` |
| `docs/design/runtime_world_aoi_integration.md:228` | `仍未交付：多维位置与空间索引` | `docs/cross_engine/missing_capabilities.md:97` |
| `docs/design/session_protocol.md:332` | `没有 BRWD message ID` | `docs/cross_engine/missing_capabilities.md:138` |
```

- [ ] **Step 2: Apply the same-line corrections in `docs/cross_engine/missing_capabilities.md`**

For each pair, replace the old text with the new text on the same line. Use one replacement per line; the number of lines in the file must not change. Line numbers are the ones at the commit of Task 1.

Line 81:

old:
```
  - 权威 simulation 合并、inbound 应用到权威 World、共享 live World、跨 World 持久身份（`docs/Implementation_Status.md` 约 14157 行；`docs/design/runtime_network.md:473`）。
```

new:
```
  - 权威 simulation 合并、inbound 应用到权威 World、共享 live World；跨 World 持久身份已由 `a6b3523f` 交付为库，尚未接入线上格式（`docs/Implementation_Status.md` 约 14157 行；`docs/design/runtime_network.md:473`）。
```

Line 83:

old:
```
  - 关卡中每连接一个由其输入驱动的用户实体、物理角色、槽实体与持久身份绑定（`core_app_integration.md:2072`）。
```

new:
```
  - 关卡中每连接一个由其输入驱动的用户实体、物理角色与槽实体身份已由 `--level-users`（`8223d3ab`）和组件 10（`0f50fb87`）交付（`core_app_integration.md:2072`）。
```

Line 138:

old:
```
  - Session/bridge 的完整接线：BRWD message ID、registry、fragment 映射、认证 phase、completion drain（`session_protocol.md:332`）。
```

new:
```
  - Session/bridge 接线已由 `a900c257` 交付：BRWD message ID、registry、fragment 映射、认证 phase、completion drain 都在 `0x400A`/`0x400B` 上（`session_protocol.md:332`）。
```

Line 140:

old:
```
仍缺完整生产客户端、预测器与生产 `break_ecs_replication` 快照流的完整接线、跨连接共享 live World，以及跨机/远端验收；
```

new:
```
生产客户端已由 `11393b37` 交付只读 World 接收器，预测器接线由 `3c907e3a` 交付；仍缺跨连接共享 live World 与跨机/远端验收；
```

Line 208:

old:
```
  - 对端混音器未接入应用，`core_app` 没有客户端模式（`core_app_integration.md:1776`）。
```

new:
```
  - 对端混音器未接入应用；`core_app` 自 `11393b37` 起有只读生产客户端 `--connect`，它不接收语音（`core_app_integration.md:1776`）。
```

Line 314:

old:
```
  - 接收方 inbound 应用到 simulation、共享 live World、预测回滚（`runtime_network.md:473`）。
```

new:
```
  - 接收方 inbound 应用到 simulation、共享 live World；预测回滚已交付生产客户端（`3c907e3a`，`runtime_network.md:473`）。
```

Line 316:

old:
```
  - `core_app` 的兴趣裁剪默认不裁剪固定诊断对象，需要 `--level-user-interest-radius`（`runtime_world_aoi_integration.md:245`）；`break_aoi` 网格未接入 `core_app`。
```

new:
```
  - `core_app` 的兴趣裁剪默认不裁剪固定诊断对象，需 `--level-user-interest-radius` 加 `--interest-cull-fixed-objects`（`de96f8af`，`runtime_world_aoi_integration.md:245`）；`break_aoi` 网格未接入 `core_app`。
```

- [ ] **Step 3: Apply the same-line corrections in the other two documents**

`docs/design/core_app_integration.md` line 33:

old:
```
连续运行和真实换级记录见 `Implementation_Status.md`，CLI 仍未接入。
```

new:
```
连续运行和真实换级记录见 `Implementation_Status.md`，CLI 见本文件 Task 5。
```

`docs/design/core_app_integration.md` line 41:

old:
```
当前尚未实现更高 CSNP 的换代和 CLI，完整客户端仍未完成。
```

new:
```
更高 CSNP 的换代见本文件 Task 4，CLI 见 Task 5；完整客户端仍未完成。
```

`docs/design/online_session_network.md` line 189:

old:
```
；本特性只承诺 at-least-once 和最终一致。
```

new:
```
；本特性只承诺 at-least-once 和最终一致。上述四项的现状见本文件 2026-12-14 缺口清单。
```

- [ ] **Step 4: Append one closing section to each of the nine documents**

Append at the end of each file, after a blank line. The heading must start with `## ` and be the last section of the file. `docs/Implementation_Status.md` takes the entry text given here; the other eight take the two-line section.

`docs/Implementation_Status.md`:

```markdown
## World 复制线现状台账与当前状态更正（2026-12-22）

- **台账**：新增 `docs/cross_engine/cryengine_parity_status.md`，按能力列出交付提交、树中身份锚点与已注册测试，并列出仍开放的边界与保持原文的过时语句。合同 `engine/tests/test_status_ledger.py`（CTest `test_status_ledger`）对树核对，不依赖 Git；Git 相关的两项由 `engine/tests/verify_status_ledger.py` 在交付时于完整克隆中核对。
- **同位更正**：10 处同位更正（9 处删除已不成立的当前状态陈述、1 处只追加指向现状的指针），行数不变，56 处行号引用不移动；被其它文档按行号引用的行与按日期追加的交付日志不改写。
- **测试与门禁**：本切片的实测结果在提交后追加，不预写。
```

The other eight documents (`docs/design/ecs_snapshot_replication_aoi.md`, `docs/design/runtime_world_aoi_integration.md`, `docs/cross_engine/missing_capabilities.md`, `docs/design/online_session_network.md`, `docs/design/core_app_integration.md`, `docs/design/session_protocol.md`, `docs/design/runtime_network.md`, `docs/design/runtime_message_model.md`):

```markdown
## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
```

- [ ] **Step 5: Run the contract and confirm GREEN**

Run: `python3 engine/tests/test_status_ledger.py`
Expected: exit 0, one line `status ledger: 45 delivered rows, 13 open rows, 12 kept rows, 9 documents, 0 findings`.

- [ ] **Step 6: Verify no line moved**

Run from the repository root:

```bash
python3 - <<'PY'
import pathlib, subprocess
before = lambda f: subprocess.run(['git', 'show', 'HEAD:' + f], capture_output=True, text=True).stdout.split('\n')
now = lambda f: pathlib.Path(f).read_text(encoding='utf-8').split('\n')
# Lines that other documents cite by number; none of them is a corrected line.
checked = (('docs/design/ecs_snapshot_replication_aoi.md', (3, 5, 7, 43, 61, 74, 80, 134, 148, 151, 153, 154, 155, 156, 157, 158, 160, 283, 369, 750)),
           ('docs/design/runtime_world_aoi_integration.md', (228, 245)),
           ('docs/Implementation_Status.md', (1, 26, 27, 39, 82, 184, 200, 215, 1543)),
           ('docs/cross_engine/missing_capabilities.md', (9, 280, 281, 282, 283, 284, 285)),
           ('docs/design/core_app_integration.md', (1776, 2072)),
           ('docs/design/session_protocol.md', (1, 15, 21, 32, 117, 332)),
           ('docs/design/runtime_network.md', (19, 473)),
           ('docs/design/runtime_message_model.md', (5, 163)))
moved = []
for f, ns in checked:
    old, new = before(f), now(f)
    for n in ns:
        if old[n - 1] != new[n - 1]:
            moved.append((f, n))
# online_session_network.md: line 189 is corrected on purpose, line 821 is not.
old, new = before('docs/design/online_session_network.md'), now('docs/design/online_session_network.md')
if old[820] != new[820]:
    moved.append(('docs/design/online_session_network.md', 821))
if '见本文件 2026-12-14 缺口清单' not in new[188]:
    moved.append(('docs/design/online_session_network.md', '189: the correction did not land'))
# Line counts: every file grew only by its appended closing section.
files = sorted({f for f, _ in checked} | {'docs/design/online_session_network.md', 'docs/design/runtime_world_aoi_integration.md'})
for f in files:
    growth = len(now(f)) - len(before(f))
    expected = 6 if f.endswith('Implementation_Status.md') else 4
    if growth != expected:
        moved.append((f, f'grew by {growth}, expected {expected}'))
print('moved:', moved)
PY
```

Expected: `moved: []`. Each of the eight documents grows by 4 lines (a blank line, the heading, a blank line, the sentence); `docs/Implementation_Status.md` grows by 6 (a blank line, the heading, a blank line and three bullets).

- [ ] **Step 7: Run the three repository contracts**

Run: `ctest --test-dir build-predict -R '^(test_repo_naming_contract|test_core_app_naming_contract|test_source_encoding)$' --output-on-failure`
Expected: 3 tests, 3 passed.

- [ ] **Step 8: Commit**

```bash
git add docs/cross_engine/cryengine_parity_status.md docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md docs/design/ecs_snapshot_replication_aoi.md docs/design/online_session_network.md docs/design/core_app_integration.md docs/design/session_protocol.md docs/design/runtime_network.md docs/design/runtime_message_model.md docs/design/runtime_world_aoi_integration.md
git commit -m "docs: add the status ledger and correct current-state statements in place"
```

---

### Task 3: Mutation, review, complete gate and delivery

**Files:**
- Create: `engine/tests/verify_status_ledger.py`
- Modify: `docs/Implementation_Status.md` (the slice entry)
- Modify: this plan

**Interfaces:**
- Consumes: the ledger and the contract from Tasks 1-2.
- Produces: the Git-dependent verification, mutation evidence, the complete gate, the push.

- [ ] **Step 1: Write the Git-dependent verification script**

Create `engine/tests/verify_status_ledger.py` with exactly this content:

```python
#!/usr/bin/env python3
"""Git-dependent half of the status ledger verification.

For every Delivered row of docs/cross_engine/cryengine_parity_status.md:

- the commit is an ancestor of HEAD (`git merge-base --is-ancestor`);
- the anchor literal was introduced in the anchor file by that commit
  (`git log --reverse -S <literal> -- <file>` lists it first).

Needs the full object database: a shallow clone cannot answer either. It is
not a CTest test; run it once at delivery from the full clone.

Usage: verify_status_ledger.py [REPOSITORY_ROOT]
Exit codes: 0 clean, 1 findings, 2 unreadable input.
"""
import re
import subprocess
import sys
from pathlib import Path

LEDGER = 'docs/cross_engine/cryengine_parity_status.md'
ROW = re.compile(r'^\|\s*(.+?)\s*\|\s*`([0-9a-f]{8})`\s*\|\s*`([^`]+)`\s*\|\s*`([^`]+)`\s*\|\s*`([A-Za-z0-9_]+)`\s*\|$')


def git(root, *args):
    return subprocess.run(['git', '-C', str(root), *args], capture_output=True, text=True)


def main(argv):
    root = Path(argv[1]).resolve() if len(argv) > 1 else Path(__file__).resolve().parents[2]
    try:
        ledger = (root / LEDGER).read_text(encoding='utf-8')
    except OSError as error:
        print(f'{LEDGER}: cannot read: {error}')
        return 2
    if git(root, 'rev-parse', '--is-shallow-repository').stdout.strip() == 'true':
        print('repository is shallow; the Git half cannot be verified here')
        return 2
    rows = [m.groups() for m in (ROW.match(line) for line in ledger.split('\n')) if m]
    findings = []
    for capability, commit, anchor_file, literal, _test in rows:
        if git(root, 'merge-base', '--is-ancestor', commit, 'HEAD').returncode != 0:
            findings.append(f'{capability}: {commit} is not an ancestor of HEAD')
            continue
        history = git(root, 'log', '--reverse', '--format=%h', '-S', literal, '--', anchor_file).stdout.split()
        first = history[0][:8] if history else None
        if first != commit:
            findings.append(f'{capability}: {literal!r} first appears in {anchor_file} at {first}, not {commit}')
    for finding in findings:
        print(finding)
    print(f'status ledger git half: {len(rows)} rows, {len(findings)} findings')
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
```

- [ ] **Step 2: Run the Git half and keep the output**

Run: `python3 engine/tests/verify_status_ledger.py | tee /tmp/ledger-git-half.log`
Expected: exit 0, `status ledger git half: 45 rows, 0 findings`.

- [ ] **Step 3: Mutation checks on the contract**

Run each mutation, confirm the contract fails with that row or document named, then restore with `git checkout -- <file>`. Leave no mutation in the tree.

1. In `docs/cross_engine/cryengine_parity_status.md`, change the anchor literal of the row `视角方向驱动开火` from `out->max_distance = 2000.0f;` to `out->max_distance = 2001.0f;`.
   Expected: exit 1, `docs/cross_engine/cryengine_parity_status.md: 视角方向驱动开火: anchor literal 'out->max_distance = 2001.0f;' not found in engine/apps/core_app/core_app_remote_input.c`.
2. In the same file, change the test of the row `远程 mTLS 身份目录` from `test_core_app_network_identity_directory_remote` to `test_core_app_network_identity_directory_missing`.
   Expected: exit 1, `docs/cross_engine/cryengine_parity_status.md: 远程 mTLS 身份目录: test is not registered: test_core_app_network_identity_directory_missing`.
3. Delete the last closing section from `docs/design/session_protocol.md`.
   Expected: exit 1, `docs/design/session_protocol.md: the last section does not name cryengine_parity_status.md`.
4. In `docs/cross_engine/missing_capabilities.md` line 208, put back the old text `  - 对端混音器未接入应用，` + "`core_app`" + ` 没有客户端模式（` + "`core_app_integration.md:1776`" + `）。`
   Expected: exit 1, `docs/cross_engine/missing_capabilities.md: retired clause is back: ` + "`core_app`" + ` 没有客户端模式`.
5. In `docs/design/online_session_network.md` line 189, replace the new pointer text with the old text `；本特性只承诺 at-least-once 和最终一致。`
   Expected: exit 1, `docs/design/online_session_network.md: required pointer is missing: 见本文件 2026-12-14 缺口清单`.
6. In `docs/cross_engine/cryengine_parity_status.md`, change the kept row `docs/design/runtime_network.md:19` to `docs/design/runtime_network.md:18`.
   Expected: exit 1, `docs/cross_engine/cryengine_parity_status.md: kept row docs/design/runtime_network.md:18: kept clause is no longer on the line: '生产客户端预测回滚集成'`.

After restoring, `python3 engine/tests/test_status_ledger.py` exits 0 and `git status --porcelain` is empty.

- [ ] **Step 4: Independent review**

Dispatch a fresh `coder` reviewer with this request (paste it verbatim):

> Review a documentation slice in `/home/timeshift/opensource/break` on `master`. The design is `docs/superpowers/specs/2026-12-21-superseded-status-docs-design.md` and the plan is `docs/superpowers/plans/2026-12-21-status-ledger.md`. The slice adds `docs/cross_engine/cryengine_parity_status.md` (a ledger of delivered capabilities of the World replication line, with a table of open boundaries and a table of statements that stay although stale), `engine/tests/test_status_ledger.py`, `engine/tests/verify_status_ledger.py`, 10 same-line corrections in three documents and a closing section at the end of nine documents. Check, against the tree: (1) every ledger row: is the commit an ancestor of HEAD, did that commit introduce the anchor literal in the anchor file, does the literal exist in the file, is the test registered, and does the capability name overstate what the commit delivered? (2) Every same-line correction: is the new sentence true of the tree, did the line count of the file stay the same, and was anything in a dated delivery record or on a line another document cites by number rewritten? (3) Does any document still present as current a statement that the tree contradicts, and is it either corrected or listed in the kept table? (4) Does each Open row correspond to a real gap, and does each kept row name a statement that is really stale? Report Critical, Important and Minor findings with file and line; say `Ready to merge: Yes` or `No`. Do not edit files.

- [ ] **Step 5: Address the review**

Fix every Critical and Important finding. Record in the `docs/Implementation_Status.md` slice entry which findings were addressed and which Minor findings were deferred with the reason. Re-run `python3 engine/tests/test_status_ledger.py` and `python3 engine/tests/verify_status_ledger.py` after the fixes.

- [ ] **Step 6: Complete gate**

Run, with nothing else running in parallel:

```bash
cmake --build build-predict > /tmp/ledger-gate-build.log 2>&1; echo "build exit=$?"
ctest --test-dir build-predict -j3 --output-on-failure > /tmp/ledger-gate-ctest.log 2>&1; echo "ctest exit=$?"
ctest --test-dir build-predict -R '^(test_repo_naming_contract|test_core_app_naming_contract|test_source_encoding)$' --output-on-failure > /tmp/ledger-gate-contracts.log 2>&1; echo "contracts exit=$?"
tail -4 /tmp/ledger-gate-ctest.log
tail -4 /tmp/ledger-gate-contracts.log
```

Expected: build exit 0; `100% tests passed, 0 tests failed out of 686`; contracts `100% tests passed, 0 tests failed out of 3`. The four configuration skips are unchanged: `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, `test_core_app_nm_symbol_missing_unsupported`.

- [ ] **Step 7: Record the result and commit**

In the `docs/Implementation_Status.md` slice entry, replace the last bullet with the actual numbers from Step 6 and the review outcome from Steps 4-5. Then:

```bash
git add docs/Implementation_Status.md engine/tests/verify_status_ledger.py docs/superpowers/plans/2026-12-21-status-ledger.md
git commit -m "docs: record the status ledger gate and review"
```

- [ ] **Step 8: Push and verify the remote**

```bash
git fetch origin
git push origin master
git fetch origin
git ls-remote origin refs/heads/master
git rev-parse HEAD
git rev-list --left-right --count HEAD...origin/master
git status --porcelain
```

Expected: push exit 0; `ls-remote` equals `HEAD`; `0	0`; empty status. Then `gh run list --repo konyka/break --limit 6 --json databaseId,workflowName,headSha,status,conclusion` and record the actual run ids and conclusions in Step 9; do not write them before they exist.

- [ ] **Step 9: Observe the remote runs**

For the runs triggered by the push, `gh run view <id> --repo konyka/break --json status,conclusion,jobs`. Record the conclusions in the `docs/Implementation_Status.md` slice entry in a follow-up commit only after they are observed. A job that fails for a reason outside this slice (for example a runner image dependency outage) is recorded as such with its log line, not as a pass.
