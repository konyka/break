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
    ('b36ec634', '开火方向取客户端视角（BRCF 方向由 `view_yaw/view_pitch` 生成）'),
    ('c6f2833f', '远端关卡用户进出载具（交互键经 BRPI 第三轴）'),
    ('c578e208', '生产客户端混音对端语音（`0x4007` → `BreakVoiceMixer`）'),
    ('de78776e', '远端关卡用户 kernel Actor 与 Area enter/leave'),
    ('55d49a12', '远端关卡用户 Area/Flow 自身背包（targeted post 与旧代取消）'),
    ('81234a93', '生产 prediction slot 持久身份 scope 校验'),
    ('f536d925', '生产客户端对端语音 PCM 播放'),
    ('5ec11149', '生产客户端接收服务端原生语音并播放'),
    ('c181bc60', '生产客户端采集处理并上行语音'),
    ('bdd6607e', '按连接仅公开自己的预测槽身份'),
    ('8ca03865', 'BRWD/v2 每连接持久身份接收'),
    ('7333dc3e', 'core_app 权威映射的 BRWD/v2 生产发布'),
    ('af63fbea', 'Aspect 持久身份绑定与 BRA2 线上编码'),
    ('39dfa21a', 'core_app Aspect 持久身份生产启用'),
    ('1a75065f', 'Aspect AOI Real 两阶段退休'),
    ('2591fbec', 'Aspect 显式跨 handle 身份切换'),
    ('145858cf', 'Aspect 显式跨 Store 身份 handoff'),
    ('8ce7ef59', 'Aspect 显式跨 Store 状态接续'),
    ('43198d75', 'Aspect 换级每连接 baseline'),
    ('1fda992f', '服务端武器射程上限'),
    ('a05c689d', 'Projectile 服务端实际射程'),
    ('5a68bb5c', 'core_app 零冷却自动开火'),
    ('8a7d6847', 'core_app 权威客户端视角只读快照'),
    ('f5f9dbbf', '远端载具进入的权威视角目标门'),
    ('8f8a4270', '远端载具视线段/AABB fallback'),
    ('467bfb17', 'Cry兼容255关节容量'),
    ('7f2f1c39', 'Cry兼容16层CPU动画混合容量'),
    ('b89a83e5', 'Cry兼容整层关节遮罩'),
    ('755268d3', 'Cry兼容单位区间additive weight'),
    ('d26b0bd0', 'Cry兼容二值multilayer门控'),
    ('22fb2500', 'Cry兼容线性layer blend包络'),
    ('4db9474d', 'Cry兼容两项顺序动画队列'),
    ('415341cc', 'Cry兼容动态顺序FIFO存储'),
    ('9bf9ffd8', 'Cry兼容FIFO超16项性能告警'),
    ('ea621756', 'Cry兼容两项活动override transition'),
    ('80f90312', 'Cry兼容三项活动override transition'),
    ('6a201d32', 'Cry兼容四项活动override transition'),
    ('00f440e5', 'Cry兼容五项活动override transition'),
    ('66825c69', 'Cry兼容六项活动override transition'),
    ('294b59f2', 'Cry兼容七项活动override transition'),
    ('5e7ce59f', 'Cry兼容八项活动override transition'),
    ('94079efc', 'Cry兼容两项活动additive transition'),
    ('72fa4f86', 'Cry兼容三项活动additive transition'),
    ('e4980f11', 'Cry兼容四项活动additive transition'),
    ('dc8c3f05', 'Cry兼容五项活动additive transition'),
    ('e2516b3f', 'Cry兼容六项活动additive transition'),
    ('ea2c5654', 'Cry兼容七项活动additive transition'),
    ('824ef510', 'Cry兼容八项活动additive transition'),
    ('c28becc7', 'Cry兼容动画repeat-last-key'),
    ('467d227b', 'Cry兼容动画start-after后继激活'),
    ('b2a5a79d', 'Cry兼容动画start-at-keytime后继激活'),
    ('11e80d36', 'Cry兼容空层首项keytime seek'),
)
OPEN = (
    'editor 的 aspect 接线',
    '权威 simulation 合并',
    '完整资产链',
    '`break_aoi` 网格接入 `core_app`（有意不接）',
    '远端 trigger 的通用 Flow 目标映射、完整物品实体拾取与表现、chaser 的交互，用户间碰撞、渲染与存档',
    '跨机、公网与实体平台验收',
    '多副本目录服务与跨实例状态交接',
    '对端语音真实听测与声卡验收',
    '服务端读取合并的视角组件 19/20（交互与视线）',
    '梯子、抓重物与趴下圆柱限制',
    'break_aoi_compute 输出到 BreakNetEntityScope 的组装（有意不接 core_app）',
    'wire schema negotiation',
    'Aspect 自动跨 Store/跨 World 持久化与共享 live World 仍开放',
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
    ('docs/design/ecs_snapshot_replication_aoi.md', 763, '服务端仍没有用视角方向结算开火或视线'),
    ('docs/design/core_app_integration.md', 33, 'CLI 仍未接入'),
    ('docs/design/core_app_integration.md', 41, '当前尚未实现更高 CSNP 的换代和 CLI'),
    ('docs/design/core_app_integration.md', 49, '尚无 World 实例'),
    ('docs/design/core_app_integration.md', 57, '完整生产客户端仍未接入'),
    ('docs/design/core_app_integration.md', 1776, '仍缺：对端语音混音、按对端静音'),
    ('docs/design/core_app_integration.md', 2264, '不是关卡 World 实体、不注册 kernel actor'),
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
        if match and section in ('交付', '已交付'):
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
    ('a row outside the delivery section is not a Delivered row',
     '## 历史归档\n| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |\n|---|---|---|---|---|\n'
     '| x | `8183f552` | `a.c` | `sym` | `t` |\n',
     0, 0, 0),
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
