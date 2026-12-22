# Status Ledger Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give the World replication line one current-status reference that a test keeps true, correct the statements the documents present as current, and point every document of the line at that reference.

**Architecture:** A new ledger `docs/cross_engine/cryengine_parity_status.md` lists each delivered capability with its commit, an identity anchor in the tree and a registered test, plus the open boundaries and the statements that stay although stale. A new Python contract `test_status_ledger` checks the ledger against the tree without Git, checks that each of the nine documents ends with a section naming the ledger, checks that the clauses corrected in place are gone, and checks that each kept statement is still on its line. Same-line corrections replace false current-state statements in sections the documents present as current, without changing the number of lines, so the 55 line citations that `docs/**/*.md` makes into these documents do not move. Statements that are stale but dated, belong to original design text, or that another document cites by line number stay and are listed in the ledger.

**Tech Stack:** Python 3 (standard library only), Markdown, CMake/CTest, Git.

## Global Constraints

- Implement `docs/superpowers/specs/2026-12-21-superseded-status-docs-design.md` (commits `4c321d1d`, `5d4e3512`, `eff4aa81`, `2e717e45`, `0d68edf8`).
- Work from `/home/timeshift/opensource/break` on authorized `master`. No new worktree, PR, force-push, dependency or branch.
- No production code changes. Under `engine/`, only `engine/tests/test_status_ledger.py` (new) and `engine/CMakeLists.txt` may change.
- Every same-line correction replaces text on one existing line. It never adds or removes a line, never changes the number of `|` characters on a table row, and never rewrites a dated delivery record or original design text. Appended sections go at the end of the file.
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
- Six documents take same-line corrections (`docs/cross_engine/missing_capabilities.md`, `docs/design/online_session_network.md`, `docs/design/runtime_world_aoi_integration.md`, `docs/design/runtime_network.md`, `docs/design/runtime_message_model.md`, `docs/design/session_protocol.md`); all nine get one appended closing section. `docs/design/core_app_integration.md` and `docs/design/ecs_snapshot_replication_aoi.md` are listed in the kept table only.
- `engine/tests/verify_status_ledger.py`: the Git-dependent half of the verification, run once at delivery.
- `docs/Implementation_Status.md`: the slice's own delivery entry, appended at the end like every other slice.

---

### Task 1: Ledger contract (RED)

**Files:**
- Create: `engine/tests/test_status_ledger.py`
- Modify: `engine/CMakeLists.txt:5541` (insert after the `set_tests_properties(test_static_call_order ...)` block)

**Interfaces:**
- Consumes: nothing from earlier tasks.
- Produces: CTest test `test_status_ledger`, labels `headless;platform_contract`, command `python3 engine/tests/test_status_ledger.py <repo root>`. Exit codes: 0 clean, 1 findings, 2 self-test failure or unreadable input. Task 2 turns it from exit 1 to exit 0.

- [x] **Step 1: Write the contract script**

Create `engine/tests/test_status_ledger.py` with exactly this content:

```python
#!/usr/bin/env python3
"""Status ledger contract.

`docs/cross_engine/cryengine_parity_status.md` is the current-status reference
of the World replication line. This contract checks it against the tree without
Git, so it also runs in a shallow CI checkout and in a clean-room export:

- every Delivered row names a capability, an eight-digit commit, an anchor
  file, an anchor literal that the file contains, and a test that CMake
  registers under that name;
- the Open and Kept tables hold exactly the rows the contract lists, and the
  Delivered table holds every capability the contract lists with its commit;
- a row whose cells do not parse is absent from its table, so the exact
  row sets report it as missing or changed;
- every Kept row (a statement that is stale but stays in place, because it is a
  dated record or original design text, or because another document cites its
  line by number) is still on its line; a later edit of such a line must update
  the ledger;
- each document of the line carries the closing pointer line to the ledger;
- the clauses that the ledger corrected in place are gone, and the pointers
  those corrections added are present.

Git-dependent properties (the commit is an ancestor of HEAD, the commit
introduced the anchor literal) are verified once at delivery time by
`engine/tests/verify_status_ledger.py`, not here: a depth-1 clone cannot
answer them.

Usage: test_status_ledger.py [REPOSITORY_ROOT]
Exit codes: 0 clean, 1 findings, 2 self-test failure or unreadable input.
"""
import re
import sys
import tempfile
from pathlib import Path

LEDGER = 'docs/cross_engine/cryengine_parity_status.md'
ENGINE_CMAKE = 'engine/CMakeLists.txt'
ROW = re.compile(r'^\|\s*(.+?)\s*\|\s*`([0-9a-f]{8})`\s*\|\s*`([^`]+)`\s*\|\s*`([^`]+)`\s*\|\s*`([A-Za-z0-9_]+)`\s*\|$')
KEPT_ROW = re.compile(r'^\|\s*`([^`]+):(\d+)`\s*\|\s*(?:`([^`]+)`|``(.+?)``)\s*\|\s*(.+?)\s*\|$')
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
# Every document of the line carries a line that starts with this text.
CLOSING_POINTER = '本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准'
# The exact row set. A later slice that delivers or retires a capability edits this
# tuple and the ledger in the same change, so a dropped row fails the contract.
DELIVERED = (
    ('8183f552', 'core_app 启用 World 复制'),
    ('a900c257', 'World delta 线上格式与 Session 接线'),
    ('ec6cf06e', '分片 Session 桥与真实 socket loopback'),
    ('64d1c961', '重组超时原语'),
    ('9e70a03a', '重组池超时驱逐'),
    ('a5e5f44f', '重组池周期过期调度'),
    ('f32e3d73', 'core_app aspect 复制与 drain'),
    ('52a2fc2f', 'Runtime World adapter 由 core_app 注册'),
    ('14309349', 'Runtime snapshot notice 数据面'),
    ('592095d2', '服务端自动换级'),
    ('aacb91dc', '生产客户端 level rebaseline'),
    ('fecfdcf8', '可靠每 epoch World 发布'),
    ('a53aac0d', 'adapter 日志模式'),
    ('8d584134', 'core_app --world-reliable 改走 adapter 日志模式'),
    ('491ffa02', 'publication 路径按连接裁剪'),
    ('61381f6e', '可靠日志路径按连接裁剪'),
    ('199e58a2', 'delta CREATE 按 wire 编号放置'),
    ('f2030fbc', '二维预测体（已被三维取代）'),
    ('5a737773', '三维预测体'),
    ('a6ec4303', '按物理距离裁剪 level users'),
    ('de96f8af', '固定诊断对象裁剪'),
    ('5065659f', '按身份组裁剪'),
    ('0f50fb87', '预测槽设备身份'),
    ('075757ac', '匿名预测槽'),
    ('9080ce8f', '身份目录持久化到文件'),
    ('72c63755', '共享文件身份目录'),
    ('a6364b09', '远程 mTLS 身份目录'),
    ('ccf11d16', '重连设备经身份目录回到原槽'),
    ('8223d3ab', '关卡多用户与物理角色'),
    ('920a1bcd', '权威合并接到连接生命周期'),
    ('799e2ce9', '生产客户端发送视角偏航'),
    ('b88d2fde', '视角偏航驱动移动方向'),
    ('7b4bad49', '客户端视角俯仰积分与站立限制'),
    ('9a785098', '客户端视角俯仰按姿态夹取'),
    ('b36ec634', '视角方向驱动开火'),
    ('3c907e3a', '客户端角色预测与校正'),
    ('e593bee5', '服务端步校正的复审修正'),
    ('6875776f', '预测表现 mirror'),
    ('a6b3523f', '跨 World 持久身份映射'),
    ('fa492ae9', 'BRCE 事件线上格式的 source/target 字段采用持久身份 id'),
    ('3f7c10a1', '战斗 Session 从映射表取 BRCE 的 source/target 持久身份 id'),
    ('b6ad7651', 'BRPJ 事件线上格式的 owner/host 字段采用持久身份 id'),
    ('4eed466b', '战斗 Session 用持久身份 id 填 BRPJ 的 owner'),
    ('6a16139e', 'AOI scope 到谓词的适配器'),
    ('baf4a14b', '指标远程传输'),
    ('97271caa', '指标快照历史'),
    ('ee5a62df', '指标告警边沿投递'),
    ('11393b37', '生产远端客户端'),
    ('97406a1a', '只读 World snapshot publication'),
    ('34b882c3', 'BRWD/v1 World delta codec'),
    ('0a13971a', 'aspect completion drain'),
    ('576430fd', 'TLS 传输模式'),
    ('aa57893c', 'AUTH-v2 会话握手'),
    ('d2b62b5f', '生产服务端自动复活（`--combat-auto-revive`）'),
)
OPEN = (
    'editor 的 aspect 接线',
    '权威 simulation 合并',
    '完整资产链',
    '`break_aoi` 网格接入 `core_app`（有意不接）',
    '远端用户的交互、碰撞、渲染与存档',
    '跨机、公网与实体平台验收',
    '多副本目录服务与跨实例状态交接',
    '按连接选择性公开 `key_id`',
    '对端语音混音器接入生产客户端',
    '视线按视角方向结算',
    '梯子、抓重物与趴下圆柱限制',
    'AOI scope 谓词未被生产调用',
    'wire schema negotiation',
    '持久身份 id 未接入 BRWD/aspect 线上格式',
    '通用 epoch reclamation 与 worker cancellation',
)
KEPT = (
    ('docs/design/ecs_snapshot_replication_aoi.md', 3, 'formal runtime/session integration is a separate boundary'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 71, 'Publication is not yet a separate mutex-protected current-snapshot service'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 147, 'The focused API has no timeout or eviction policy'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 153, 'formal runtime/session publication integration'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 154, 'Wire schema/tick fields'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 156, 'client prediction/rollback'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 157, 'Real Snowflake registration/socket send integration'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 158, 'security/authentication'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 160, 'cross-World persistent NetEntityId'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 369, '所以生产路径仍向每个连接发送完整 World'),
    ('docs/design/ecs_snapshot_replication_aoi.md', 750, '姿态相关的俯仰限制在 2026-12-14 当时记录为“趴下、梯子等”未做'),
    ('docs/design/core_app_integration.md', 33, 'CLI 仍未接入'),
    ('docs/design/core_app_integration.md', 41, '当前尚未实现更高 CSNP 的换代和 CLI'),
    ('docs/design/core_app_integration.md', 49, '尚无 World 实例'),
    ('docs/design/core_app_integration.md', 57, '完整生产客户端仍未接入'),
    ('docs/design/core_app_integration.md', 1776, '仍缺：对端语音混音、按对端静音'),
    ('docs/design/runtime_message_model.md', 248, '当前文档明确此 service 尚不存在'),
    ('docs/design/runtime_message_model.md', 250, '当前 reassembler 只支持 reset/destroy，无 timeout/eviction'),
    ('docs/design/runtime_network.md', 19, '生产客户端预测回滚集成'),
    ('docs/design/runtime_network.md', 473, '本项没有自动换级'),
    ('docs/design/runtime_world_aoi_integration.md', 23, '（约 334 行）'),
    ('docs/design/runtime_world_aoi_integration.md', 24, 'break_world_session_publish_snapshot(session, key, lease->snapshot, level)'),
    ('docs/design/runtime_world_aoi_integration.md', 25, '即所有连接收到同一份完整 target'),
    ('docs/design/runtime_world_aoi_integration.md', 172, '未设置 `publish_keep`'),
    ('docs/design/runtime_world_aoi_integration.md', 173, '没有 AOI 数据来源，不属于可接线项'),
    ('docs/design/runtime_world_aoi_integration.md', 228, '仍未交付：多维位置与空间索引'),
    ('docs/design/runtime_world_aoi_integration.md', 245, '仍未交付：按身份或按组的裁剪范围、固定诊断对象的裁剪'),
    ('docs/design/session_protocol.md', 25, 'envelope codec 当前仍以 default registry 为编码/解码入口'),
    ('docs/design/session_protocol.md', 197, 'entry 关闭后不会复用'),
    ('docs/design/session_protocol.md', 332, '没有 BRWD message ID'),
)
# (document, clause) that a same-line correction put on a line in the middle of
# the document, where the closing-section check does not reach. It is a pointer;
# it removes no claim.
REQUIRED = (
    ('docs/design/online_session_network.md',
     '见本文件 2026-12-14 缺口清单'),
    ('docs/design/runtime_world_aoi_integration.md',
     '见文末 2026-11-30 各补充与 `docs/cross_engine/cryengine_parity_status.md`'),
    ('docs/design/runtime_network.md',
     '见 `docs/cross_engine/cryengine_parity_status.md`'),
    ('docs/design/runtime_message_model.md',
     '见 `docs/cross_engine/cryengine_parity_status.md`'),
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
    ('docs/design/runtime_world_aoi_integration.md',
     '同日起改为二维环距离'),
    ('docs/design/runtime_world_aoi_integration.md',
     '## 现状：共享 target fan-out 不裁剪'),
    ('docs/design/runtime_network.md',
     '当前没有 timeout/eviction；上层 scheduler 必须管理半成品 lifetime'),
    ('docs/design/runtime_network.md',
     'timeout/eviction、schema negotiation、认证和安全项仍分别标为未实现'),
    ('docs/design/runtime_network.md',
     '当前没有 mutex-protected current-snapshot service'),
    ('docs/design/runtime_network.md',
     'LogicThread 集成、snapshot publication、authority 与真实子系统接线仍属后续 plan'),
    ('docs/design/runtime_network.md',
     'closed entry 不回收，`max_sessions` 是 manager lifetime capacity'),
    ('docs/design/runtime_network.md',
     'default registry 最大 64 项，目前 AUTH/PING 是已实现定义'),
    ('docs/design/runtime_network.md',
     '认证后端、权限和加密 handshake 不属于当前 Session slice'),
    ('docs/design/runtime_network.md',
     '`max_sessions` 是槽位容量'),
    ('docs/design/runtime_network.md',
     '仍不属于当前 slice，handler 只能发布'),
    ('docs/design/runtime_message_model.md',
     '当前只有 caller-retain contract，没有 mutex-protected current-snapshot service'),
    ('docs/design/runtime_message_model.md',
     '当前 fragment reassembler 无 timeout/eviction'),
    ('docs/design/session_protocol.md',
     '默认 registry 当前包含下表各行（'),
    ('docs/design/online_session_network.md',
     '上述四项的现状'),
    ('docs/design/online_session_network.md',
     '它不链入 `engine`、`engine_demo`、`dxx_break` 或编辑器'),
    ('docs/cross_engine/missing_capabilities.md',
     '尚未接入线上格式'),
    ('docs/cross_engine/missing_capabilities.md',
     '（`core_app_integration.md:2072`）'),
    ('docs/cross_engine/missing_capabilities.md',
     '（`session_protocol.md:332`）'),
    ('docs/cross_engine/missing_capabilities.md',
     '生产服务端 DEATH/REVIVE 新证据仍开放'),
)


class Registry:
    """Names of tests that CMake registers: `add_test(NAME <name>` or
    `add_test(NAME <base>_${<variable>}` over a `foreach(<variable> IN ITEMS …)`.
    A base without one of its cases, and a case name that only a C test defines,
    are not registered tests."""

    def __init__(self, root):
        cmake = (root / ENGINE_CMAKE).read_text(encoding='utf-8', errors='replace')
        self.plain = set()
        self.variables = []
        for match in re.finditer(r'add_test\(NAME\s+([A-Za-z0-9_]+?)_\$\{([A-Za-z0-9_]+)\}'
                                 r'|add_test\(NAME\s+([A-Za-z0-9_]+)', cmake):
            if match.group(3):
                self.plain.add(match.group(3))
            else:
                self.variables.append((match.group(1), match.group(2)))
        self.lists = {}
        for match in re.finditer(r'foreach\((\w+)\s+IN\s+ITEMS\s+([^)]+)\)', cmake):
            self.lists[match.group(1)] = match.group(2).split()

    def has(self, name):
        if name in self.plain:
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
                clause = match.group(3)
                if clause is None:
                    # A clause that itself contains a backtick is written as a
                    # double-backtick code span. One padding space at either end
                    # keeps the inner backtick from touching the delimiter; it
                    # is not part of the clause.
                    clause = match.group(4)
                    if clause.startswith(' '):
                        clause = clause[1:]
                    if clause.endswith(' '):
                        clause = clause[:-1]
                kept.append((match.group(1), int(match.group(2)), clause))
    return delivered, open_rows, kept


def check_fields(capability, commit, anchor_file, text, literal, test, test_registered):
    """Findings for one Delivered row. `text` is None when the file cannot be read."""
    findings = []
    if not capability.strip():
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
    """The document carries the closing pointer: a line of its own that names the
    ledger as the reference for the current status, under some `## ` section. A
    later slice may append sections after it. A sentence that merely cites the
    ledger in the middle of the text does not count."""
    section = False
    for line in text.split('\n'):
        if line.startswith('## '):
            section = True
        elif section and line.startswith(CLOSING_POINTER):
            return None
    return f'no section carries the closing pointer to {LEDGER_NAME}'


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
    ('a row whose capability cell is blank is a Delivered row',
     '## 已交付\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '|   | `8183f552` | `a.c` | `sym` | `t` |\n',
     1, 0, 0),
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
    ('a kept row whose clause contains a backtick is parsed',
     '## 保持原文的过时语句\n| 位置 | 过时语句 | 引用它的行 |\n|---|---|---|\n'
     '| `docs/a.md:3` | ``未设置 `publish_keep` `` | 无 |\n',
     0, 0, 1),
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
    ('a blank capability is a finding',
     (' ', '8183f552', 'a.c', 'sym', 't'), 'sym', True, 1),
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
    if check_document('## 现状核对\n' + CLOSING_POINTER + '；其余。\n') is not None:
        failures.append('a section carrying the closing pointer was rejected')
    if check_document('## 其他\n正文中引用 `docs/cross_engine/cryengine_parity_status.md` 的一句。\n') is None:
        failures.append('a mid-text citation of the ledger was accepted as the closing pointer')
    if check_document('## 其他\n没有指针。\n') is None:
        failures.append('a document without the pointer was accepted')
    if check_document('## 现状核对\n' + CLOSING_POINTER + '。\n'
                      '\n## 后续切片\n新的内容。\n') is not None:
        failures.append('a later section after the pointer was rejected')
    if check_document(CLOSING_POINTER + '。\n') is None:
        failures.append('a pointer before any section heading was accepted')
    if check_document('## 其他\n没有指针。\n\n## 现状核对\n' + CLOSING_POINTER + '。\n') is not None:
        failures.append('a pointer in a later section was rejected')
    kept_text = ('## 保持原文的过时语句\n| 位置 | 过时语句 | 引用它的行 |\n|---|---|---|\n'
                 '| `docs/a.md:3` | ``未设置 `publish_keep` `` | 无 |\n'
                 '| `docs/a.md:4` | `plain` | 无 |\n'
                 '| `docs/a.md:5` | `` `publish_keep` 未设置`` | 无 |\n')
    if parse_rows(kept_text)[2] != [('docs/a.md', 3, '未设置 `publish_keep`'),
                                   ('docs/a.md', 4, 'plain'),
                                   ('docs/a.md', 5, '`publish_keep` 未设置')]:
        failures.append('a kept row with a backtick in its clause was not parsed as written')
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        (root / 'engine').mkdir()
        (root / ENGINE_CMAKE).write_text(
            'add_test(NAME test_alpha COMMAND x)\n'
            'add_test(NAME test_beta_${mode} COMMAND y)\n'
            'foreach(mode IN ITEMS one two)\n', encoding='utf-8')
        registry = Registry(root)
        for name, want in (('test_alpha', True), ('test_beta_one', True), ('test_beta_two', True),
                           ('test_beta_three', False), ('test_beta', False), ('test_alph', False)):
            if registry.has(name) != want:
                failures.append(f'registry: {name} should be {want}')
        (root / 'docs').mkdir()
        (root / 'docs/a.md').write_text('line one\nline two\n', encoding='utf-8')
        for row, want in ((('docs/a.md', 1, 'line one'), []),
                          (('docs/a.md', 0, 'line one'), ['line does not exist']),
                          (('docs/a.md', 9, 'line one'), ['line does not exist']),
                          (('docs/a.md', 2, 'line one'),
                           ["kept clause is no longer on the line: 'line one'"]),
                          (('docs/b.md', 1, 'line one'), ['docs/b.md cannot be read'])):
            got = check_kept(row, root)
            if got != want:
                failures.append(f'kept {row}: want {want}, got {got}')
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
    want_delivered = {(commit, capability) for commit, capability in DELIVERED}
    got_delivered = {(row[2], row[1]) for row in delivered}
    for item in sorted(want_delivered - got_delivered):
        findings.append(f'{LEDGER}: delivered row missing or changed: {item[1]} ({item[0]})')
    for item in sorted(got_delivered - want_delivered):
        findings.append(f'{LEDGER}: delivered row not in the contract: {item[1]} ({item[0]})')
    want_open = set(OPEN)
    got_open = {row[0] for row in open_rows}
    for item in sorted(want_open - got_open):
        findings.append(f'{LEDGER}: open row missing or changed: {item}')
    for item in sorted(got_open - want_open):
        findings.append(f'{LEDGER}: open row not in the contract: {item}')
    want_kept = {(document, number, clause) for document, number, clause in KEPT}
    got_kept = {(row[0], row[1], row[2]) for row in kept}
    for item in sorted(want_kept - got_kept):
        findings.append(f'{LEDGER}: kept row missing or changed: {item[0]}:{item[1]}')
    for item in sorted(got_kept - want_kept):
        findings.append(f'{LEDGER}: kept row not in the contract: {item[0]}:{item[1]}')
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

- [x] **Step 2: Register the test in CMake**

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

- [x] **Step 3: Run the contract directly and confirm RED**

Run: `python3 engine/tests/test_status_ledger.py`
Expected: exit 1, the last line `status ledger: 0 delivered rows, 0 open rows, 0 kept rows, 9 documents, 23 findings`, the first finding `docs/cross_engine/cryengine_parity_status.md: ledger is missing`, and the last finding `docs/design/online_session_network.md: required pointer is missing: 见本文件 2026-12-14 缺口清单`.

Actual result (first pass, commit `a6027fa6`): exit 1 with those three lines. The final contract, run on the same base tree, gives exit 1 with 136 findings: it lists every Delivered, Open and Kept row as missing or changed and names every retired clause and required pointer. Either contract is RED before the ledger exists.

- [x] **Step 4: Reconfigure and confirm CTest fails**

Run: `cmake -S engine -B build-predict && ctest --test-dir build-predict -R '^test_status_ledger$' --output-on-failure`
Expected: `test_status_ledger` fails (`Failed`); `ctest --test-dir build-predict -N | tail -1` prints `Total Tests: 686`.

- [x] **Step 5: Commit**

```bash
git add engine/tests/test_status_ledger.py engine/CMakeLists.txt
git commit -m "test: add the status ledger contract (RED)"
```

---

### Task 2: Ledger, corrections and closing sections (GREEN)

**Files:**
- Create: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/cross_engine/missing_capabilities.md` lines 81, 83, 137, 138, 140, 208, 314, 316 and its end
- Modify: `docs/design/online_session_network.md` lines 11, 189 and its end
- Modify: `docs/design/runtime_world_aoi_integration.md` lines 3, 21 and its end
- Modify: `docs/design/runtime_network.md` lines 27, 113, 125, 127, 140, 307, 312, 321 and its end
- Modify: `docs/design/runtime_message_model.md` lines 305, 307 and its end
- Modify: `docs/design/session_protocol.md` line 110 and its end
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`, `docs/design/core_app_integration.md`, `docs/Implementation_Status.md`: their ends

**Interfaces:**
- Consumes: `test_status_ledger` from Task 1.
- Produces: the ledger, the same-line corrections, nine closing sections. After this task `python3 engine/tests/test_status_ledger.py` exits 0.

- [x] **Step 1: Write the ledger**

Create `docs/cross_engine/cryengine_parity_status.md` with exactly this content:

```markdown
# World 复制线的当前状态

本文是 World 复制、按连接裁剪、权威合并、客户端视角、身份目录与关卡多用户这条线的当前状态单点参考。“交付”表每项给出交付提交、该提交在树中留下的身份锚点、以及覆盖它的已注册测试；“仍开放”表列出各文档仍写作未交付、而树中没有交付的边界；“保持原文的过时语句”表列出按日期追加的记录里已被取代、或被其它文档按行号引用、或属文档首行标明的原设计正文而不能改写的语句；原设计小节的标题另注明设计时点。

阅读规则：各文档按日期追加的交付日志保持原文；它们与本表冲突时以本表为准。本表由 `engine/tests/test_status_ledger.py`（CTest `test_status_ledger`）对树核对，不依赖 Git。Git 相关的两项（提交是 HEAD 的祖先、锚点文本由该提交引入该文件）由 `engine/tests/verify_status_ledger.py` 在交付时于完整克隆中核对。

## 交付

| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |
|---|---|---|---|---|
| core_app 启用 World 复制 | `8183f552` | `engine/apps/core_app/main.c` | `"--world-replication"` | `test_core_app_network_world` |
| World delta 线上格式与 Session 接线 | `a900c257` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_WORLD_DELTA` | `test_world_session` |
| 分片 Session 桥与真实 socket loopback | `ec6cf06e` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT` | `test_break_replication_session` |
| 重组超时原语 | `64d1c961` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembler_expire` | `test_break_replication_fragment` |
| 重组池超时驱逐 | `9e70a03a` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembly_pool_expire` | `test_break_replication_fragment` |
| 重组池周期过期调度 | `a5e5f44f` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembly_pool_set_expiry_schedule` | `test_break_replication_fragment` |
| core_app aspect 复制与 drain | `f32e3d73` | `engine/apps/core_app/main.c` | `"--aspect-replication"` | `test_core_app_network_aspect` |
| Runtime World adapter 由 core_app 注册 | `52a2fc2f` | `engine/apps/core_app/core_app_net_transport.c` | `core_app_net_transport_world_adapter_register` | `test_core_app_net_transport` |
| Runtime snapshot notice 数据面 | `14309349` | `engine/src/runtime/runtime_world_session.c` | `break_runtime_world_session_submit_publish_current` | `test_runtime_world_session` |
| 服务端自动换级 | `592095d2` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_advance_level` | `test_core_app_net_transport` |
| 生产客户端 level rebaseline | `aacb91dc` | `engine/apps/core_app/core_app_remote.c` | `network_client_rebaseline` | `test_core_app_network_remote_world` |
| 可靠每 epoch World 发布 | `fecfdcf8` | `engine/src/ecs/world_session.h` | `break_world_session_publish_from_log` | `test_world_session_recovery` |
| adapter 日志模式 | `a53aac0d` | `engine/src/runtime/runtime_world_session.c` | `runtime_world_drop_reader` | `test_runtime_world_session` |
| core_app --world-reliable 改走 adapter 日志模式 | `8d584134` | `engine/apps/core_app/core_app_net_transport.c` | `publish_log_max_unacked` | `test_core_app_net_transport` |
| publication 路径按连接裁剪 | `491ffa02` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_keep` | `test_core_app_network_world_prediction_interest` |
| 可靠日志路径按连接裁剪 | `61381f6e` | `engine/tests/test_core_app_net_transport.c` | `world_prediction_interest_reliable_culls_every_epoch_per_connection` | `test_core_app_network_world_reliable_prediction_interest` |
| delta CREATE 按 wire 编号放置 | `199e58a2` | `engine/src/ecs/world_delta.c` | `Entity created = world_create_entity_at(world, record->entity);` | `test_ecs_replication` |
| 二维预测体（已被三维取代） | `f2030fbc` | `engine/apps/core_app/core_app_network.c` | `static u64 prediction_ring_distance(i32 from, i32 to) {` | `test_core_app_network` |
| 三维预测体 | `5a737773` | `engine/apps/core_app/core_app_network.h` | `#define CORE_APP_PREDICTION_STATE_BYTES 24u` | `test_core_app_network` |
| 按物理距离裁剪 level users | `a6ec4303` | `engine/apps/core_app/core_app_net_transport.c` | `level_user_interest_radius` | `test_core_app_net_transport` |
| 固定诊断对象裁剪 | `de96f8af` | `engine/apps/core_app/core_app_net_transport.c` | `interest_cull_fixed_objects` | `test_core_app_net_transport` |
| 按身份组裁剪 | `5065659f` | `engine/apps/core_app/core_app_net_transport.c` | `prediction_interest_same_group` | `test_core_app_net_transport` |
| 预测槽设备身份 | `0f50fb87` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_identity` | `test_core_app_net_transport` |
| 匿名预测槽 | `075757ac` | `engine/apps/core_app/main.c` | `"--prediction-anonymous"` | `test_core_app_network_world_prediction_anonymous` |
| 身份目录持久化到文件 | `9080ce8f` | `engine/apps/core_app/main.c` | `"--identity-directory-file"` | `test_core_app_net_transport` |
| 共享文件身份目录 | `72c63755` | `engine/apps/core_app/main.c` | `"--identity-directory-shared-file"` | `test_core_app_network_shared_identity` |
| 远程 mTLS 身份目录 | `a6364b09` | `engine/apps/core_app/main.c` | `"--identity-directory-address"` | `test_core_app_network_identity_directory_remote` |
| 重连设备经身份目录回到原槽 | `ccf11d16` | `engine/apps/core_app/core_app_net_transport.c` | `static void net_reclaim_identity_slots(CoreAppNetTransport *t)` | `test_core_app_net_transport` |
| 关卡多用户与物理角色 | `8223d3ab` | `engine/apps/core_app/main.c` | `"--level-users"` | `test_core_app_network_world_level_users` |
| 权威合并接到连接生命周期 | `920a1bcd` | `engine/apps/core_app/core_app_net_transport.c` | `net_client_view_open` | `test_core_app_network_world_client_view` |
| 生产客户端发送视角偏航 | `799e2ce9` | `engine/apps/core_app/core_app_remote.c` | `view_sent` | `test_core_app_network_remote_client_view` |
| 视角偏航驱动移动方向 | `b88d2fde` | `engine/apps/core_app/core_app_remote_input.c` | `const f64 sy = sin(input->view_yaw);` | `test_core_app_network_remote_turn_move` |
| 客户端视角俯仰积分与站立限制 | `7b4bad49` | `engine/apps/core_app/core_app_remote_input.c` | `core_app_remote_input_view_pitch` | `test_core_app_remote_input` |
| 客户端视角俯仰按姿态夹取 | `9a785098` | `engine/apps/core_app/core_app_remote_input.c` | `#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT` | `test_core_app_remote_input` |
| 视角方向驱动开火 | `b36ec634` | `engine/apps/core_app/core_app_remote_input.c` | `out->max_distance = 2000.0f;` | `test_core_app_network_remote_input_fire` |
| 客户端角色预测与校正 | `3c907e3a` | `engine/apps/core_app/core_app_remote.h` | `predict_reconciles` | `test_core_app_network_remote_level_user_move` |
| 服务端步校正的复审修正 | `e593bee5` | `engine/apps/core_app/core_app_remote.c` | `remote_prediction_first_pending_matches` | `test_core_app_network_remote_level_user_move` |
| 预测表现 mirror | `6875776f` | `engine/apps/core_app/core_app_remote.h` | `core_app_remote_prediction_world` | `test_core_app_network_remote_level_user_move` |
| 跨 World 持久身份映射 | `a6b3523f` | `engine/src/ecs/net_entity_map.h` | `BreakNetEntityId` | `test_net_entity_map` |
| BRCE 事件线上格式的 source/target 字段采用持久身份 id | `fa492ae9` | `engine/src/network/break_combat_wire.h` | `BreakNetEntityId source;` | `test_break_combat_wire` |
| 战斗 Session 从映射表取 BRCE 的 source/target 持久身份 id | `3f7c10a1` | `engine/src/network/break_combat_session.c` | `break_net_entity_map_id(session->entities, session->world_key, entity, out_id)` | `test_break_combat_session` |
| BRPJ 事件线上格式的 owner/host 字段采用持久身份 id | `b6ad7651` | `engine/src/network/break_projectile_replica.h` | `BreakNetEntityId owner_id;` | `test_break_projectile_replica` |
| 战斗 Session 用持久身份 id 填 BRPJ 的 owner | `4eed466b` | `engine/src/network/break_combat_session.c` | `event.owner_id = source_id;` | `test_break_combat_session` |
| AOI scope 到谓词的适配器 | `6a16139e` | `engine/src/ecs/net_entity_map.h` | `break_net_entity_scope_keep` | `test_net_entity_map` |
| 指标远程传输 | `baf4a14b` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_push_http` | `test_runtime_metrics_push_http` |
| 指标快照历史 | `97271caa` | `engine/src/runtime/runtime_metrics.h` | `BreakRuntimeMetricsHistory` | `test_runtime_metrics` |
| 指标告警边沿投递 | `ee5a62df` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_encode_alert_edges` | `test_runtime_metrics` |
| 生产远端客户端 | `11393b37` | `engine/apps/core_app/main.c` | `"--connect"` | `test_core_app_network_remote_world` |
| 只读 World snapshot publication | `97406a1a` | `engine/src/ecs/world_snapshot_publication.h` | `BreakWorldSnapshotPublication` | `test_world_snapshot_publication` |
| BRWD/v1 World delta codec | `34b882c3` | `engine/src/ecs/world_delta_wire.h` | `BREAK_WORLD_DELTA_WIRE_VERSION` | `test_world_delta_wire` |
| aspect completion drain | `0a13971a` | `engine/src/network/break_online_aspect_session.c` | `break_aspect_session_drain` | `test_break_online_aspect_session` |
| TLS 传输模式 | `576430fd` | `engine/src/network/break_net_adapter.h` | `break_net_reactor_set_tls` | `test_break_net_tls` |
| AUTH-v2 会话握手 | `aa57893c` | `engine/src/network/break_session.h` | `break_session_set_auth` | `test_break_session` |
| 生产服务端自动复活（`--combat-auto-revive`） | `d2b62b5f` | `engine/apps/core_app/main.c` | `"--combat-auto-revive"` | `test_core_app_network_remote_input_revive` |

## 仍开放

| 能力 | 文档中的位置 |
|---|---|
| editor 的 aspect 接线 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`:169` |
| 权威 simulation 合并 | `docs/design/ecs_snapshot_replication_aoi.md:278`、`:287`、`docs/cross_engine/missing_capabilities.md:81`、`:1375` |
| 完整资产链 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`docs/cross_engine/missing_capabilities.md:315` |
| `break_aoi` 网格接入 `core_app`（有意不接） | `docs/cross_engine/missing_capabilities.md:97`、`:316`、`docs/design/runtime_world_aoi_integration.md:234` |
| 远端用户的交互、碰撞、渲染与存档 | `docs/Implementation_Status.md:15618`、`docs/cross_engine/missing_capabilities.md:1463`、`docs/design/core_app_integration.md:2264` |
| 跨机、公网与实体平台验收 | `docs/design/online_session_network.md:827` |
| 多副本目录服务与跨实例状态交接 | `docs/cross_engine/missing_capabilities.md:1511`、`:1514` |
| 按连接选择性公开 `key_id` | `docs/Implementation_Status.md:15653`、`docs/cross_engine/missing_capabilities.md:1467` |
| 对端语音混音器接入生产客户端 | `docs/cross_engine/missing_capabilities.md:208`、`:538` |
| 视线按视角方向结算 | `docs/design/ecs_snapshot_replication_aoi.md:750` |
| 梯子、抓重物与趴下圆柱限制 | `docs/design/ecs_snapshot_replication_aoi.md:763` |
| AOI scope 谓词未被生产调用 | `docs/cross_engine/missing_capabilities.md:82` |
| wire schema negotiation | `docs/design/runtime_network.md:96`、`:307`、`docs/design/runtime_message_model.md:249`、`:306` |
| 持久身份 id 未接入 BRWD/aspect 线上格式 | `docs/cross_engine/missing_capabilities.md:81` |
| 通用 epoch reclamation 与 worker cancellation | `docs/design/runtime_network.md:312`、`docs/design/runtime_message_model.md:305` |

## 保持原文的过时语句

| 位置 | 过时语句 | 引用它的行 |
|---|---|---|
| `docs/design/ecs_snapshot_replication_aoi.md:3` | `formal runtime/session integration is a separate boundary` | `docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:71` | `Publication is not yet a separate mutex-protected current-snapshot service` | `docs/design/runtime_hot_reload.md:245`（`61-72`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:90`（`43-72`）、`docs/design/runtime_security.md:93`（`7-18,45-78`） |
| `docs/design/ecs_snapshot_replication_aoi.md:147` | `The focused API has no timeout or eviction policy` | `docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:153` | `formal runtime/session publication integration` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:154` | `Wire schema/tick fields` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:156` | `client prediction/rollback` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:157` | `Real Snowflake registration/socket send integration` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:158` | `security/authentication` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:160` | `cross-World persistent NetEntityId` | 无（现状表自身） |
| `docs/design/ecs_snapshot_replication_aoi.md:369` | `所以生产路径仍向每个连接发送完整 World` | `docs/cross_engine/missing_capabilities.md:82` |
| `docs/design/ecs_snapshot_replication_aoi.md:750` | `姿态相关的俯仰限制在 2026-12-14 当时记录为“趴下、梯子等”未做` | `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md:10` |
| `docs/design/core_app_integration.md:33` | `CLI 仍未接入` | 无；生产远端客户端 Task 4（2026-12-10）小节 |
| `docs/design/core_app_integration.md:41` | `当前尚未实现更高 CSNP 的换代和 CLI` | 无；生产远端客户端 Task 3（2026-12-10）小节 |
| `docs/design/core_app_integration.md:49` | `尚无 World 实例` | 无；生产远端客户端 Task 2（2026-12-10）小节 |
| `docs/design/core_app_integration.md:57` | `完整生产客户端仍未接入` | 无；角色预测的提交 tick（2026-12-10）小节 |
| `docs/design/core_app_integration.md:1776` | `仍缺：对端语音混音、按对端静音` | `docs/cross_engine/missing_capabilities.md:208` |
| `docs/design/runtime_message_model.md:248` | `当前文档明确此 service 尚不存在` | 无；Phase A 正式化顺序（2026-10-22）小节 |
| `docs/design/runtime_message_model.md:250` | `当前 reassembler 只支持 reset/destroy，无 timeout/eviction` | 无；同上 |
| `docs/design/runtime_network.md:19` | `生产客户端预测回滚集成` | `docs/cross_engine/missing_capabilities.md:141`、`docs/cross_engine/missing_capabilities.md:313` |
| `docs/design/runtime_network.md:473` | `本项没有自动换级` | `docs/cross_engine/missing_capabilities.md:81`、`docs/cross_engine/missing_capabilities.md:314` |
| `docs/design/runtime_world_aoi_integration.md:23` | `（约 334 行）` | 无；2026-11-26 原设计正文，小节标题已注明设计时点 |
| `docs/design/runtime_world_aoi_integration.md:24` | `break_world_session_publish_snapshot(session, key, lease->snapshot, level)` | 无；同上 |
| `docs/design/runtime_world_aoi_integration.md:25` | `即所有连接收到同一份完整 target` | 无；同上 |
| `docs/design/runtime_world_aoi_integration.md:172` | `` 未设置 `publish_keep` `` | 无；2026-11-26 原设计正文 |
| `docs/design/runtime_world_aoi_integration.md:173` | `没有 AOI 数据来源，不属于可接线项` | 无；2026-11-26 原设计正文 |
| `docs/design/runtime_world_aoi_integration.md:228` | `仍未交付：多维位置与空间索引` | `docs/cross_engine/missing_capabilities.md:97` |
| `docs/design/runtime_world_aoi_integration.md:245` | `仍未交付：按身份或按组的裁剪范围、固定诊断对象的裁剪` | `docs/cross_engine/missing_capabilities.md:316` |
| `docs/design/session_protocol.md:25` | `envelope codec 当前仍以 default registry 为编码/解码入口` | `docs/design/runtime_message_model.md:323`（`1-19,21-84,174-237`）、`docs/design/runtime_security.md:125`（`21-37,40-84,164-187`）、`docs/design/security_threat_model.md:23`（`21-37`）、`docs/design/security_threat_model.md:169`（`21-37`） |
| `docs/design/session_protocol.md:197` | `entry 关闭后不会复用` | `docs/design/runtime_message_model.md:323`（`1-19,21-84,174-237`） |
| `docs/design/session_protocol.md:332` | `没有 BRWD message ID` | 无；`missing_capabilities.md:138` 已更正，不再引用 |
```

- [x] **Step 2: Apply the same-line corrections in `docs/cross_engine/missing_capabilities.md`**

For each pair, replace the old text with the new text on the same line. Use one replacement per line; the number of lines in the file must not change. Line numbers are the ones at `d3e4931e`.

`docs/cross_engine/missing_capabilities.md` line 81:

old:
```
  - 权威 simulation 合并、inbound 应用到权威 World、共享 live World、跨 World 持久身份（`docs/Implementation_Status.md` 约 14157 行；`docs/design/runtime_network.md:473`）。
```

new:
```
  - 权威 simulation 合并、inbound 应用到权威 World、共享 live World；跨 World 持久身份已由 `a6b3523f` 交付为库，BRCE 的 source/target 与 BRPJ 的 owner 线上字段已用该 id（格式 `fa492ae9`、`b6ad7651`，从映射表取值 `3f7c10a1`、`4eed466b`），未接入 BRWD/aspect 线上格式（`docs/Implementation_Status.md` 约 14157 行；`docs/design/runtime_network.md:473`）。
```

`docs/cross_engine/missing_capabilities.md` line 83:

old:
```
  - 关卡中每连接一个由其输入驱动的用户实体、物理角色、槽实体与持久身份绑定（`core_app_integration.md:2072`）。
```

new:
```
  - 关卡中每连接一个由其输入驱动的用户实体、物理角色与槽实体身份已由 `--level-users`（`8223d3ab`）和组件 10（`0f50fb87`）交付，见 `docs/design/core_app_integration.md` 2026-11-30 各补充。
```

`docs/cross_engine/missing_capabilities.md` line 137:

old:
```
  - 通用 Aspect schema 协商、通用多人/NPC/跨 World 身份和真实远端 Actor 表现；当前固定 combat 8-schema 的 Aspect receive 及 BRCE/Aspect 收敛不再列为完全缺失，BRCE receive 也不再列为完全缺失。生产服务端 DEATH/REVIVE 新证据仍开放。
```

new:
```
  - 通用 Aspect schema 协商、通用多人/NPC/跨 World 身份和真实远端 Actor 表现；当前固定 combat 8-schema 的 Aspect receive 及 BRCE/Aspect 收敛不再列为完全缺失，BRCE receive 也不再列为完全缺失。生产服务端到正式客户端的 DEATH/REVIVE 回路已交付：`--combat-auto-revive`（`d2b62b5f`）与 `test_core_app_network_remote_input_revive`。
```

`docs/cross_engine/missing_capabilities.md` line 138:

old:
```
  - Session/bridge 的完整接线：BRWD message ID、registry、fragment 映射、认证 phase、completion drain（`session_protocol.md:332`）。
```

new:
```
  - Session/bridge 接线已由 `a900c257` 交付：BRWD message ID、registry、fragment 映射、认证 phase、completion drain 都在 `0x400A`/`0x400B` 上，见 `docs/design/session_protocol.md` 2026-11-24 的 BRWD session 补充。
```

`docs/cross_engine/missing_capabilities.md` line 140:

old:
```
  - 2026-12-10 已有独立客户端真实角色预测、权威校正和 pending 回放证据（`test_core_app_network_character_prediction`），使用 76 字节 BRLC、真实 BRCC 和 `BreakPrediction`。仍缺完整生产客户端、预测器与生产 `break_ecs_replication` 快照流的完整接线、跨连接共享 live World，以及跨机/远端验收；本项不再描述为真实角色回滚或生产 World 接收完全未实现。
```

new:
```
  - 2026-12-10 已有独立客户端真实角色预测、权威校正和 pending 回放证据（`test_core_app_network_character_prediction`），使用 76 字节 BRLC、真实 BRCC 和 `BreakPrediction`。生产客户端已由 `11393b37` 交付只读 World 接收器，预测器接线由 `3c907e3a` 交付；仍缺跨连接共享 live World 与跨机/远端验收；本项不再描述为真实角色回滚或生产 World 接收完全未实现。
```

`docs/cross_engine/missing_capabilities.md` line 208:

old:
```
  - 对端混音器未接入应用，`core_app` 没有客户端模式（`core_app_integration.md:1776`）。
```

new:
```
  - 对端混音器未接入应用；`core_app` 自 `11393b37` 起有只读生产客户端 `--connect`，它不接收语音（`core_app_integration.md:1776`）。
```

`docs/cross_engine/missing_capabilities.md` line 314:

old:
```
  - 接收方 inbound 应用到 simulation、共享 live World、预测回滚（`runtime_network.md:473`）。
```

new:
```
  - 接收方 inbound 应用到 simulation、共享 live World；预测回滚已交付生产客户端（`3c907e3a`，`runtime_network.md:473`）。
```

`docs/cross_engine/missing_capabilities.md` line 316:

old:
```
  - `core_app` 的兴趣裁剪默认不裁剪固定诊断对象，需要 `--level-user-interest-radius`（`runtime_world_aoi_integration.md:245`）；`break_aoi` 网格未接入 `core_app`。
```

new:
```
  - `core_app` 的兴趣裁剪默认不裁剪固定诊断对象，需 `--level-user-interest-radius` 加 `--interest-cull-fixed-objects`（`de96f8af`，`runtime_world_aoi_integration.md:245`）；`break_aoi` 网格未接入 `core_app`。
```

- [x] **Step 3: Apply the same-line corrections in the other five documents**

For each pair, replace the old text with the new text on the same line. Use one replacement per line; the number of lines in the file must not change. Line numbers are the ones at `d3e4931e`.

`docs/design/online_session_network.md` line 11:

old:
```
P8 的正式可选静态库是 `break_online`，源码位于 `engine/src/network/break_online_*`。它不链入 `engine`、`engine_demo`、`dxx_break` 或编辑器，消费方显式选择该库。库 PUBLIC 依赖 `Threads::Threads` 与既有 `break_replication_core`；UDP 的 `net_*` 符号继续由既有 `network.c` 在最终消费链接中提供，没有第二套 socket、可靠传输、认证、安全分片或 AOI 实现。
```

new:
```
P8 的正式可选静态库是 `break_online`，源码位于 `engine/src/network/break_online_*`。它不链入 `engine`、`engine_demo`、`dxx_break`；`break_net` 与 `core_app` 显式链接它，编辑器在 Snowflake 构建中经 `break_net` 间接获得。库 PUBLIC 依赖 `Threads::Threads` 与既有 `break_replication_core`；UDP 的 `net_*` 符号继续由既有 `network.c` 在最终消费链接中提供，没有第二套 socket、可靠传输、认证、安全分片或 AOI 实现。
```

`docs/design/online_session_network.md` line 189:

old:
```
完整 Vulkan 注册 **467**，**463 通过、4 条件 skip、0 失败**；OpenGL 注册 **465**，**461 通过、4 条件 skip、0 失败**。四项 skip 不计通过。**core_app 启用、生产 level rebaseline、跨连接共享 World、预测回滚及远端验收仍未完成**；本特性只承诺 at-least-once 和最终一致。
```

new:
```
完整 Vulkan 注册 **467**，**463 通过、4 条件 skip、0 失败**；OpenGL 注册 **465**，**461 通过、4 条件 skip、0 失败**。四项 skip 不计通过。**core_app 启用、生产 level rebaseline、跨连接共享 World、预测回滚及远端验收仍未完成**；本特性只承诺 at-least-once 和最终一致。上述各项的现状见本文件 2026-12-14 缺口清单。
```

`docs/design/runtime_world_aoi_integration.md` line 3:

old:
```
状态：adapter 接入已交付（`BreakRuntimeWorldSessionConfig.publish_keep`，提交 `8aacfc87`、`c091604c`）。core_app 在 2026-11-26 时未接线，原因见文末「core_app 接线的实际结论」；2026-11-30 起 core_app 预测槽已在运行时发布路径上按半径裁剪（`--prediction-interest-radius`），同日起改为二维环距离（每轴 u32 环距离，`dx²+dy² <= N²`），并覆盖可靠日志路径，见文末同日补充。以下为原设计。
```

new:
```
状态：adapter 接入已交付（`BreakRuntimeWorldSessionConfig.publish_keep`，提交 `8aacfc87`、`c091604c`）。core_app 在 2026-11-26 时未接线，原因见文末「core_app 接线的实际结论」；2026-11-30 起 core_app 预测槽已在运行时发布与可靠日志两条路径上按半径裁剪（`--prediction-interest-radius`），同日先改为二维环距离，现为三维（每轴 u32 环距离，三轴平方和 `<= N²`），见文末 2026-11-30 各补充与 `docs/cross_engine/cryengine_parity_status.md`。以下为原设计。
```

`docs/design/runtime_world_aoi_integration.md` line 21:

old:
```
## 现状：共享 target fan-out 不裁剪
```

new:
```
## 现状（2026-11-26 设计时）：共享 target fan-out 不裁剪；现已按连接裁剪
```

`docs/design/runtime_network.md` line 27:

old:
```
- `engine` 静态库没有 snapshot/schema/delta/AoI 源；2026-10-22 起它们由正式可选 `break_ecs_replication`（`engine/CMakeLists.txt:313-324`）承载。`test_ecs_replication` 改经 fault-injection 变体 `break_ecs_replication_test`（`:3235-3249`，`BREAK_WORLD_DELTA_TESTING=1`）编译这些源。formal runtime/session integration 仍未完成。
```

new:
```
- `engine` 静态库没有 snapshot/schema/delta/AoI 源；2026-10-22 起它们由正式可选 `break_ecs_replication`（`engine/CMakeLists.txt:313-324`）承载。`test_ecs_replication` 改经 fault-injection 变体 `break_ecs_replication_test`（`:3235-3249`，`BREAK_WORLD_DELTA_TESTING=1`）编译这些源。formal runtime/session integration 仍未完成（§10.3 判据尚未全部满足，例如 schema negotiation 仍未交付）。
```

`docs/design/runtime_network.md` line 113:

old:
```
当前没有 timeout/eviction；上层 scheduler 必须管理半成品 lifetime。正式 bridge 的设计目标是：每个 connection/stream 有 bounded assembly budget 和 deadline；超时进入 `EXPIRED` 并释放 storage，重复/冲突/校验失败进入可计数的 drop reason。checksum 不得升级为 authentication。完整重组之后仍需回到 LogicThread 做 schema/base/tick/delta validation，再 apply。
```

new:
```
timeout/eviction 已交付（2026-11-23/24）：`break_replication_reassembler_expire` 与 `break_replication_reassembly_pool_expire` 按调用者时钟驱逐空闲未完成 stream 并释放 storage，`break_replication_reassembly_pool_set_expiry_schedule` 给出周期调度，Session bridge 按 `expiry_enabled` 应用并在 tick/收包时推进、被驱逐数计入 `expired_streams`；core_app 的 aspect 与 World 两条 Session 均已开启（间隔 10 ms、空闲 50 ms）。重复/冲突/校验失败仍进入可计数的 drop reason。checksum 不得升级为 authentication。完整重组之后仍需回到 LogicThread 做 schema/base/tick/delta validation，再 apply。
```

`docs/design/runtime_network.md` line 125:

old:
```
`engine/src/network/break_session.{h,c}` 的 `BreakSessionManager` 是 LogicThread-only、非线程安全 opaque handle。状态为 `NEW -> AUTHENTICATING -> AUTHENTICATED -> CLOSING -> CLOSED`，也允许 `NEW -> CLOSING -> CLOSED`。`poll_adapter()` 在 LogicThread 分页消费 adapter queue；只有 event queue 排空后才 finalise close。closed entry 不回收，`max_sessions` 是 manager lifetime capacity，不是并发在线数。
```

new:
```
`engine/src/network/break_session.{h,c}` 的 `BreakSessionManager` 是 LogicThread-only、非线程安全 opaque handle。状态为 `NEW -> AUTHENTICATING -> AUTHENTICATED -> CLOSING -> CLOSED`，也允许 `NEW -> CLOSING -> CLOSED`。`poll_adapter()` 在 LogicThread 分页消费 adapter queue；只有 event queue 排空后才 finalise close。同一 connection key 的 entry 在新 `CONNECTION_OPENED` 证明属于新连接时原地回收并分配新 session ID（epoch 不同，或 CLOSED，或 CLOSING 且 live nonce 不同）；显式 `bind` 仍拒绝已关闭的 key。`max_sessions` 限制 manager 生命期内绑定过的不同 key 数（entry 计数只增不减），不是并发在线数。
```

`docs/design/runtime_network.md` line 127:

old:
```
当前 envelope 是固定 18-byte little-endian prefix，default registry 最大 64 项，目前 AUTH/PING 是已实现定义。Session handler 的 payload 只在 handler 调用期间有效；需要长期保存必须显式复制。当前 custom registry 可用于 Session policy，但 adapter envelope codec 仍使用 default registry；这是真实未决边界，不应在设计中默认为已解决。
```

new:
```
当前 envelope 是固定 18-byte little-endian prefix，registry 最大 64 项；default registry 有 40 项定义（CRYPTO=ON）/ 37 项（OFF）。Session handler 的 payload 只在 handler 调用期间有效；需要长期保存必须显式复制。custom registry 可用于 Session policy；reactor 自 2026-12-02 起经 `break_net_reactor_set_registry` 选择同一 registry 做 envelope 编码/解码，未设置时仍用 default registry。
```

`docs/design/runtime_network.md` line 140:

old:
```
Session 不拥有 socket，不执行 blocking I/O，不从 handler 线程调用 Lua 或 ECS。认证后端、权限和加密 handshake 不属于当前 Session slice；未来 handler 只能发布 `AuthCommand`/`SessionCommand`，由安全域另行批准。
```

new:
```
Session 不拥有 socket，不执行 blocking I/O，不从 handler 线程调用 Lua 或 ECS。CHALLENGE/AUTH-v2 会话认证属于 Session slice（`break_session_set_auth`），TLS handshake 属于 adapter（`break_net_reactor_set_tls`）；认证后端与权限不属于当前 slice；未来 handler 只能发布 `AuthCommand`/`SessionCommand`，由安全域另行批准。
```

`docs/design/runtime_network.md` line 307:

old:
```
- timeout/eviction、schema negotiation、认证和安全项仍分别标为未实现，直到各自 Stage 计划和验收完成。
```

new:
```
- timeout/eviction、TLS 传输与 CHALLENGE/AUTH-v2 会话认证已交付（见 `docs/cross_engine/cryengine_parity_status.md`）；schema negotiation、认证后端与其余安全项仍标为未实现，直到各自 Stage 计划和验收完成。
```

`docs/design/runtime_network.md` line 312:

old:
```
2. **snapshot publication 风险**：当前没有 mutex-protected current-snapshot service，也没有 epoch reclamation；在 publisher contract 交付前禁止跨线程保存裸 snapshot 指针。
```

new:
```
2. **snapshot publication 风险**：mutex-protected current-snapshot service 已由 `BreakWorldSnapshotPublication` 交付（2026-11-25），lease 靠 snapshot 引用计数在 replace/close/destroy 后保持可读；通用 epoch reclamation 仍没有，跨线程只应传递 lease 而不是裸 snapshot 指针。
```

`docs/design/runtime_network.md` line 321:

old:
```
**结论：**当前仓库已经有可验证的 ECS snapshot/replication 和 Snowflake adapter/Session contract，target/ownership/queue/lifecycle 边界正式化已交付（2026-10-22 Tasks 1-2：正式可选 `break_ecs_replication`/`break_replication_core`/`break_net`），Runtime Core 首批 contract 也已交付（2026-10-22/23 Tasks 3-6 的 `runtime_core`）；但它们尚未构成正式 runtime network——各库均不链入 `engine`/`engine_demo`/`dxx_break`，LogicThread 集成、snapshot publication、authority 与真实子系统接线仍属后续 plan。
```

new:
```
**结论：**当前仓库已经有可验证的 ECS snapshot/replication 和 Snowflake adapter/Session contract，target/ownership/queue/lifecycle 边界正式化已交付（2026-10-22 Tasks 1-2：正式可选 `break_ecs_replication`/`break_replication_core`/`break_net`），Runtime Core 首批 contract 也已交付（2026-10-22/23 Tasks 3-6 的 `runtime_core`）；但它们尚未构成正式 runtime network——各库均不链入 `engine`/`engine_demo`/`dxx_break`，LogicThread 集成、authority 与真实子系统接线仍属后续 plan；只读 snapshot publication 已于 2026-11-25 交付（见 `docs/cross_engine/cryengine_parity_status.md`）。
```

`docs/design/runtime_message_model.md` line 305:

old:
```
2. **Snapshot publication**：当前只有 caller-retain contract，没有 mutex-protected current-snapshot service；publication epoch、销毁时序和 worker cancellation 仍待单独设计。
```

new:
```
2. **Snapshot publication**：mutex-protected current-snapshot service 已由 `BreakWorldSnapshotPublication` 交付（2026-11-25），publication epoch 与销毁时序由该 API 规定；worker cancellation 与通用 epoch reclamation 仍待单独设计，本线当前状态见 `docs/cross_engine/cryengine_parity_status.md`。
```

`docs/design/runtime_message_model.md` line 307:

old:
```
4. **Reassembly lifetime**：当前 fragment reassembler 无 timeout/eviction；恶意或失联 peer 可长期占用 16 MiB budget，需 scheduler/authority policy。
```

new:
```
4. **Reassembly lifetime**：fragment reassembler 的 timeout/eviction 已交付并由 Session bridge 调度（2026-11-23/24），空闲未完成 stream 不再长期占用 16 MiB budget；在启用 `expiry_enabled` 时，驱逐阈值是配置给定的固定 `expiry_interval`/`expiry_max_idle`。
```

`docs/design/session_protocol.md` line 110:

old:
```
默认 registry 当前包含下表各行（`BREAK_ENABLE_CRYPTO=ON` 时含 CHALLENGE，OFF 时没有 CHALLENGE、AUTH 收窄为 v1..1）：
```

new:
```
下表列出默认 registry 的 ID 1–3 与 `0x4001`–`0x4008` 共 11 行；编辑器 ID 4..21（18 项）见下文 `0x4001` 段，`0x4009`–`0x400b`、`0x400e`、`0x400f` 见下文各补充，`0x400c`、`0x400d`、`0x4020`–`0x4023` 见 `client_prediction.md` 与 `online_session_network.md`；定义总数为 40（CRYPTO=ON）/ 37（OFF）。下表各行在 `BREAK_ENABLE_CRYPTO=ON` 时含 CHALLENGE，OFF 时没有 CHALLENGE、AUTH 收窄为 v1..1：
```

Lines 33 and 41 of `docs/design/core_app_integration.md` were corrected in the first pass and restored to their original text after the first review; lines 49 and 57 of the same file were never rewritten. All four are listed in the kept table.

- [x] **Step 4: Append one closing section to each of the nine documents**

Append at the end of each file, after a blank line. The heading must start with `## `; later slices may append further sections after it. `docs/Implementation_Status.md` takes the entry text given here; the other eight take the two-line section.

`docs/Implementation_Status.md`:

```markdown
## World 复制线现状台账与当前状态更正（2026-12-22）

- **台账**：新增 `docs/cross_engine/cryengine_parity_status.md`，按能力列出交付提交、树中身份锚点与已注册测试，并列出仍开放的边界与保持原文的过时语句。合同 `engine/tests/test_status_ledger.py`（CTest `test_status_ledger`）对树核对，不依赖 Git；Git 相关的两项由 `engine/tests/verify_status_ledger.py` 在交付时于完整克隆中核对。
- **同位更正**：6 份文档共 23 处同位更正，每处只改该行文本、行数不变；`docs/**/*.md` 对九份文档的 55 处行号引用（另有 2 处在源码注释里），展开多段区间后共 381 个被引用行，无一处文本变化。被其它文档按行号引用的行、按日期追加的交付日志与文档首行标明的原设计正文不改写，改列入"保持原文的过时语句"。
- **首轮复审**：独立复审（`agent-945`）无 Critical、7 项 Important、10 项 Minor，结论 Ready to merge: No。7 项 Important 全部核实属实并修复；10 项 Minor 全部处理，无延后项。首轮更正改过 `core_app_integration.md` 第 33、41 行，修复波把这两行恢复为原文；同文件第 49 行与 `runtime_world_aoi_integration.md` 第 172、173 行从未改写。这五行都登记为保持原文的语句。
- **第二轮复审**：续接复审（`agent-946`）无 Critical、5 项 Important，结论 Ready to merge: No。5 项全部核实属实并修复：`runtime_network.md:125` 改为 `max_sessions` 限制 manager 生命期内绑定过的不同 key 数；`:140` 恢复"未来 handler"（`AuthCommand`/`SessionCommand` 在树中不存在）；被其它文档引用的 `session_protocol.md:25`、`:197`、`core_app_integration.md:1776` 与未登记的 `core_app_integration.md:57` 列入保持原文表；开放行"槽号不按 `key_id` 固定"已由 `ccf11d16` 交付，移入交付表；本条目对首轮修复波的描述更正为上一要点。Minor 全部处理：`0a13971a` 行改名为 aspect completion drain，`runtime_message_model.md:307` 注明阈值只在启用 `expiry_enabled` 时生效，`session_protocol.md:110` 补上编辑器 ID 4..21，结束说明检查改为要求某小节内有以固定句开头的行。
- **测试与门禁**：合同在基线树上为 RED（首次提交的合同 23 findings，最终合同 136 findings）、在最终树上为 GREEN（54 交付行、15 开放行、30 保持原文行、0 findings）；18 项变异全部按预期判红或判绿；`verify_status_ledger.py` 54 行 0 findings。
- **完整门禁（`aef99152`）**：build 退出码 0。第一次未过滤 `ctest -j3` 为 686 项中 1 项失败（467.45 秒）：`test_core_app_network_remote_input_fire_sequence`（#311）检查器报 `missing or out-of-order event`，缺 `event_id=3` 的 damage 事件；本切片只改文档与 Python 合同，不触及该测试的任何输入。该测试单独连跑 20/20 通过；第二次未过滤 `ctest -j3` 为 **100% tests passed, 0 tests failed out of 686（495.07 秒）**，四项配置跳过为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，`test_status_ledger`（#209）两次均通过。这是该测试在完整并行运行中已记录过的时序敏感失败（见 2026-12-20「连续两发夹具的第二发边沿」的残余风险），本切片不归因、不宣称已消除。三项仓库合同 3/3 通过。
- **推送与远端**：`git push origin master` 为 `d3e4931e..df6f13ca`，`ls-remote` = 本地 HEAD，左右计数 `0 0`。按 `gh run view` 实际输出：`windows-d3d12` run `51119291170` success，其触发的 `proton-d3d12` run `51123617969` success；主 `CI` run `51119291192` 结论 failure，20 个作业 success（含 `Linux + GCC (rule engine with native Redis provider)`）、3 个按条件 skipped、5 个 macOS/iOS 作业 cancelled；`QUIC Weak Network` run `51119291019` 唯一作业（macOS）cancelled。6 个 cancelled 作业的注释均为 `The job was not acquired by Runner of type hosted even after multiple attempts`（另有 macOS arm64 容量受限通知），没有运行任何步骤；`gh run rerun` 返回 `Resource not accessible by personal access token`，未能重跑。macOS 与 iOS 在本推送上未验证。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
```

The other eight documents (`docs/design/ecs_snapshot_replication_aoi.md`, `docs/design/runtime_world_aoi_integration.md`, `docs/cross_engine/missing_capabilities.md`, `docs/design/online_session_network.md`, `docs/design/core_app_integration.md`, `docs/design/session_protocol.md`, `docs/design/runtime_network.md`, `docs/design/runtime_message_model.md`):

```markdown
## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
```

- [x] **Step 5: Run the contract and confirm GREEN**

Run: `python3 engine/tests/test_status_ledger.py`
Expected: exit 0, one line `status ledger: 54 delivered rows, 15 open rows, 30 kept rows, 9 documents, 0 findings`.

- [x] **Step 6: Verify no line moved**

Run from the repository root, with the slice's base revision as the comparison point:

```bash
python3 - <<'PY'
import os, pathlib, re, subprocess
BASE = 'd3e4931e'
NINE = ['docs/design/ecs_snapshot_replication_aoi.md', 'docs/design/runtime_world_aoi_integration.md',
        'docs/Implementation_Status.md', 'docs/cross_engine/missing_capabilities.md',
        'docs/design/online_session_network.md', 'docs/design/core_app_integration.md',
        'docs/design/session_protocol.md', 'docs/design/runtime_network.md',
        'docs/design/runtime_message_model.md']
CITE = re.compile(r'([A-Za-z0-9_./-]+\.md):(\d+(?:-\d+)?(?:,\d+(?:-\d+)?)*)')

def spans(text):
    for part in text.split(','):
        if '-' in part:
            a, b = part.split('-')
            yield int(a), int(b)
        else:
            yield int(part), int(part)

files = [f for f in subprocess.run(['git', 'ls-tree', '-r', '--name-only', BASE],
                                   capture_output=True, text=True).stdout.split()
         if f.endswith(('.md', '.c', '.h', '.txt', '.cmake', '.py', '.yml'))]
cover = {}
for f in files:
    text = subprocess.run(['git', 'show', f'{BASE}:{f}'], capture_output=True, text=True).stdout
    for m in CITE.finditer(text):
        full = m.group(1) if m.group(1) in NINE else next(
            (n for n in NINE if os.path.basename(n) == m.group(1)), None)
        if not full:
            continue
        for a, b in spans(m.group(2)):
            for n in range(a, min(b, a + 2000) + 1):
                cover.setdefault((full, n), set()).add(f)
moved = []
for f in NINE:
    old = subprocess.run(['git', 'show', f'{BASE}:{f}'], capture_output=True, text=True).stdout.split('\n')
    new = pathlib.Path(f).read_text(encoding='utf-8').split('\n')
    growth = len(new) - len(old)
    expected = 12 if f.endswith('Implementation_Status.md') else 4
    if growth != expected:
        moved.append((f, f'grew by {growth}, expected {expected}'))
    for i, (o, n) in enumerate(zip(old, new), 1):
        if o != n and (f, i) in cover:
            moved.append((f, i))
print('cited (document, line) pairs:', len(cover))
print('moved:', moved)
PY
```

Expected: `cited (document, line) pairs: 381` and `moved: []`. Each of the eight documents grows by 4 lines (a blank line, the heading, a blank line, the sentence); `docs/Implementation_Status.md` grows by 12 (a blank line, the heading, a blank line, seven bullets, a blank line and the closing sentence).

Actual result: `cited (document, line) pairs: 381`, `moved: []`. The parser also reads multi-range citations such as `file.md:1-20,43-78,100-159`; a first version that did not saw only 268 pairs.

- [x] **Step 7: Run the three repository contracts**

Run: `ctest --test-dir build-predict -R '^(test_repo_naming_contract|test_core_app_naming_contract|test_source_encoding)$' --output-on-failure`
Expected: 3 tests, 3 passed.

- [x] **Step 8: Commit**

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

- [x] **Step 1: Write the Git-dependent verification script**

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

- [x] **Step 2: Run the Git half and keep the output**

Run: `python3 engine/tests/verify_status_ledger.py | tee /tmp/ledger-git-half.log`
Expected: exit 0, `status ledger git half: 54 rows, 0 findings`.

- [x] **Step 3: Mutation checks on the contract**

Each mutation is applied to a temporary copy of the ledger, the nine documents, `engine/CMakeLists.txt`, the contract and the anchor files; the worktree is never edited. The copy must first pass (exit 0, no findings). The cases:

1. Anchor literal altered: `out->max_distance = 2000.0f;` → `out->max_distance = 2001.0f;`. Expected exit 1, one finding `视角方向驱动开火: anchor literal 'out->max_distance = 2001.0f;' not found in …`.
2. Anchor file unreadable: `engine/src/ecs/world_delta_wire.h` → `engine/src/ecs/world_delta_wire_missing.h`. Expected exit 1, `anchor file cannot be read: engine/src/ecs/world_delta_wire_missing.h`.
3. Test renamed to an unregistered name: `test_core_app_network_identity_directory_remote` → `…_missing`. Expected exit 1, `test is not registered: …`.
4. Test column names a C case that CMake does not register: `test_break_combat_wire` → `fragment_round_trip_reordered_and_checksum`. Expected exit 1, `test is not registered: …`.
5. Delivered row dropped. Expected exit 1, `delivered row missing or changed: 指标告警边沿投递`.
6. Delivered row added. Expected exit 1, `delivered row not in the contract: 新增行`.
7. Delivered capability renamed: `TLS 传输模式` → `TLS 模式`. Expected exit 1, two findings (`missing or changed` and `not in the contract`).
8. Commit upper-cased: `576430fd` → `576430FD`. The row stops parsing. Expected exit 1, `delivered row missing or changed: TLS 传输模式`.
9. Open row dropped. Expected exit 1, `open row missing or changed: wire schema negotiation`.
10. Kept row line number changed: `runtime_network.md:19` → `:18`. Expected exit 1, three findings, one of them `kept row missing or changed: docs/design/runtime_network.md:19`.
11. Kept clause removed from its line: remove `。当前文档明确此 service 尚不存在。` from `runtime_message_model.md` line 248. Expected exit 1, `kept row docs/design/runtime_message_model.md:248: kept clause is no longer on the line`.
12. Cited kept line edited: replace the kept half of `ecs_snapshot_replication_aoi.md` line 750. Expected exit 1, `kept row …:750: kept clause is no longer on the line`.
13. Retired clause restored in `missing_capabilities.md` line 208. Expected exit 1, `retired clause is back`.
14. Retired clause restored in `runtime_network.md` line 125. Expected exit 1, `retired clause is back`.
15. Retired clause restored in `runtime_network.md` line 140. Expected exit 1, `retired clause is back`.
16. Required pointer removed from `runtime_message_model.md` line 305. Expected exit 1, `required pointer is missing`.
17. Closing section removed from `session_protocol.md`. Expected exit 1, `no section carries the closing pointer to cryengine_parity_status.md`.
18. A later section appended after the pointer in `Implementation_Status.md`. Expected exit 0, no findings.

Actual result: 18 of 18 cases behaved as required. The contract's self-tests were probed the same way: a parser that ignores a double-backtick kept clause, or does not strip its padding space, or takes the clause from the wrong group, and an `empty capability` check that is not reachable through the parser each make the self-tests fail with exit 2.

After the mutations, `python3 engine/tests/test_status_ledger.py` exits 0 and the worktree is unchanged.

- [x] **Step 4: Independent review**

Dispatch a fresh `coder` reviewer with this request (paste it verbatim):

> Review a documentation slice in `/home/timeshift/opensource/break` on `master`. The design is `docs/superpowers/specs/2026-12-21-superseded-status-docs-design.md` and the plan is `docs/superpowers/plans/2026-12-21-status-ledger.md`. The slice adds `docs/cross_engine/cryengine_parity_status.md` (a ledger of delivered capabilities of the World replication line, with a table of open boundaries and a table of statements that stay although stale), `engine/tests/test_status_ledger.py`, `engine/tests/verify_status_ledger.py`, same-line corrections in six documents and a closing section at the end of nine documents. Check, against the tree: (1) every ledger row: is the commit an ancestor of HEAD, did that commit introduce the anchor literal in the anchor file, does the literal exist in the file, is the test registered, and does the capability name overstate what the commit delivered? (2) Every same-line correction: is the new sentence true of the tree, did the line count of the file stay the same, and was anything in a dated delivery record or on a line another document cites by number rewritten? (3) Does any document still present as current a statement that the tree contradicts, and is it either corrected or listed in the kept table? (4) Does each Open row correspond to a real gap, and does each kept row name a statement that is really stale? Report Critical, Important and Minor findings with file and line; say `Ready to merge: Yes` or `No`. Do not edit files.

- [x] **Step 5: Address the review**

Fix every Critical and Important finding. Record in the `docs/Implementation_Status.md` slice entry which findings were addressed and which Minor findings were deferred with the reason. Re-run `python3 engine/tests/test_status_ledger.py` and `python3 engine/tests/verify_status_ledger.py` after the fixes.

Actual result for the first review (`agent-945`, **Ready to merge: No**, no Critical, seven Important, ten Minor): all seven Important findings were verified against the tree and fixed. Three were fixed in the first pass (the wrong commit for the delta CREATE row; three rows naming a test that does not exercise the anchor; the kept clause on `ecs_snapshot_replication_aoi.md:750`). The other four (current-state statements the tree contradicts; two sentences of the same class in `core_app_integration.md`; a contract that could not detect a dropped row; a closing-section check that fails on the next slice) and the ten Minors were fixed in the review fix wave, which also

- tightened `Registry` to the names CMake registers, and `DELIVERED`, `OPEN` and `KEPT` to exact row sets;
- restored two dated lines of `core_app_integration.md` (33, 41), which the first pass had corrected, to their original text, and listed them, line 49 of the same file and two lines of original design text in `runtime_world_aoi_integration.md` (172, 173), none of which had been rewritten, in the kept table;
- completed the kept table's citing column with a parser that reads multi-range citations, and added the three stale lines it had missed (`runtime_world_aoi_integration.md:173`, `runtime_world_aoi_integration.md:245`, `runtime_network.md:473`);
- gave the contract self-tests for `Registry`, for every branch of `check_kept` and for a kept clause that contains a backtick.

After the fix wave `python3 engine/tests/test_status_ledger.py` prints `status ledger: 53 delivered rows, 16 open rows, 26 kept rows, 9 documents, 0 findings` and `python3 engine/tests/verify_status_ledger.py` prints `status ledger git half: 53 rows, 0 findings`. No Minor finding was deferred.

Actual result for the second review (`agent-946`, resumed, **Ready to merge: No**, no Critical, five Important): all five were verified against the tree and fixed. `runtime_network.md:125` said `max_sessions` is a slot capacity; `manager->count` only grows, so the line now says it limits the distinct keys bound over the manager's lifetime. `runtime_network.md:140` had dropped "future" before the handler commands, which do not exist in the tree; the word is back. Four stale lines that other documents cite or that the first pass missed (`session_protocol.md:25`, `:197`, `core_app_integration.md:57`, `:1776`) are listed in the kept table. The Open row on slot numbers not following `key_id` was delivered by `ccf11d16` and moved to the delivered table. The status entry had said the first fix wave restored lines 49 and 57 of `core_app_integration.md` and lines 172 and 173 of `runtime_world_aoi_integration.md`; only lines 33 and 41 had been rewritten, and the entry, this plan and the design now say so. The Minors were all handled: the `0a13971a` row is renamed to aspect completion drain (the schema-hash check came from an earlier commit), `runtime_message_model.md:307` and `session_protocol.md:110` gained same-line qualifiers, and `check_document` now requires a line that starts with the closing pointer, so a mid-text citation of the ledger no longer counts. After the second wave the contract prints `status ledger: 54 delivered rows, 15 open rows, 30 kept rows, 9 documents, 0 findings` and the Git half prints `status ledger git half: 54 rows, 0 findings`.

- [x] **Step 6: Confirm the CI network boundary**

The design's Assumptions leave `docs/cross_engine/missing_capabilities.md:30` as written ("network not executed in CI"). Confirm it against the remote runs of the slice base:

```bash
gh run view 50787756880 --repo konyka/break --json jobs \
  --jq '.jobs[] | select(.name | test("Snowflake")) | {name, conclusion, steps: [.steps[] | "\(.conclusion) \(.name)"]}'
grep -l "BREAK_ENABLE_SNOWFLAKE=ON\|CORE_APP_ENABLE_NETWORK=ON\|BREAK_ENABLE_QUIC=ON" .github/workflows/*.yml
gh run view 50780277923 --repo konyka/break --json jobs \
  --jq '.jobs[] | {name, conclusion, steps: [.steps[] | "\(.conclusion) \(.name)"]}'
```

Expected: in run `50787756880` the job `macOS Snowflake replication (Clang)` shows `Check Snowflake read access` success, every checkout, install, configure, build and test step skipped, and `Record unavailable dependency boundary` success; only `.github/workflows/ci.yml` and `.github/workflows/quic-weak-network.yml` enable a network option; the QUIC job of run `50780277923` likewise skips every test step and records the unavailable boundary.

Actual result: as expected. The QUIC lane sets `BREAK_ENABLE_SNOWFLAKE=ON` and `BREAK_ENABLE_QUIC=ON` but not `CORE_APP_ENABLE_NETWORK`, so the statement that the macOS Snowflake lane is the only one enabling both options holds.

- [x] **Step 7: Complete gate**

Run, with nothing else running in parallel:

```bash
cmake --build build-predict > /tmp/ledger-gate-build.log 2>&1; echo "build exit=$?"
ctest --test-dir build-predict -j3 --output-on-failure > /tmp/ledger-gate-ctest.log 2>&1; echo "ctest exit=$?"
ctest --test-dir build-predict -R '^(test_repo_naming_contract|test_core_app_naming_contract|test_source_encoding)$' --output-on-failure > /tmp/ledger-gate-contracts.log 2>&1; echo "contracts exit=$?"
tail -4 /tmp/ledger-gate-ctest.log
tail -4 /tmp/ledger-gate-contracts.log
```

Expected: build exit 0; `100% tests passed, 0 tests failed out of 686`; contracts `100% tests passed, 0 tests failed out of 3`. The four configuration skips are unchanged: `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, `test_core_app_nm_symbol_missing_unsupported`.

Actual result on `aef99152`: build exit 0. The first unfiltered run had one failure out of 686 (467.45 s), `test_core_app_network_remote_input_fire_sequence` (#311, `missing or out-of-order event`, damage `event_id=3` absent), a timing-sensitive test this slice does not touch; it passed 20/20 in isolation, and the second unfiltered run gave `100% tests passed, 0 tests failed out of 686` (495.07 s) with the same four configuration skips. Contracts 3/3.

- [x] **Step 8: Record the result and commit**

In the `docs/Implementation_Status.md` slice entry, replace the last bullet with the actual numbers from Step 7 and the review outcome from Steps 4-5. Then:

```bash
git add docs/Implementation_Status.md engine/tests/verify_status_ledger.py docs/superpowers/plans/2026-12-21-status-ledger.md
git commit -m "docs: record the status ledger gate and review"
```

- [x] **Step 9: Push and verify the remote**

```bash
git fetch origin
git push origin master
git fetch origin
git ls-remote origin refs/heads/master
git rev-parse HEAD
git rev-list --left-right --count HEAD...origin/master
git status --porcelain
```

Expected: push exit 0; `ls-remote` equals `HEAD`; `0	0`; empty status. Then `gh run list --repo konyka/break --limit 6 --json databaseId,workflowName,headSha,status,conclusion` and record the actual run ids and conclusions in Step 10; do not write them before they exist.

- [x] **Step 10: Observe the remote runs**

For the runs triggered by the push, `gh run view <id> --repo konyka/break --json status,conclusion,jobs`. Record the conclusions in the `docs/Implementation_Status.md` slice entry in a follow-up commit only after they are observed. A job that fails for a reason outside this slice (for example a runner image dependency outage) is recorded as such with its log line, not as a pass.
