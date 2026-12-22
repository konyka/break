# Superseded status statements in the replication line: an executable ledger

**Date:** 2026-12-21
**Status:** Revised after verification; selected for a bounded TDD slice under the continuing CryENGINE parity goal

## Problem

The documents of the World replication line were written one slice at a time. Each slice appended a
section with a list of what it did not deliver. Later slices delivered many of those items and did
not return to the earlier lists. A reader who lands on an earlier "still not done" sentence has no
pointer to the delivery that replaced it, and the reader cannot tell which of the documents call
the sentence current and which keep it as history.

The request that opened this slice quoted one such list as the current state of the CryNetwork
row. That sentence is `docs/design/online_session_network.md:189`. The same document already has a
reconciliation list at line 819 that records all four items as delivered, and the cross-engine
document has a summary table at line 1923 with the same status. What was missing was a single place
that states the current status and that a test can check against the tree.

## What verification showed

Before writing this design the tree at `d3e4931e` was scanned mechanically for sentences that
negate a capability the tree now delivers. The scan covered nine documents of the line:
`docs/design/ecs_snapshot_replication_aoi.md`, `docs/design/runtime_world_aoi_integration.md`,
`docs/Implementation_Status.md`, `docs/cross_engine/missing_capabilities.md`,
`docs/design/online_session_network.md`, `docs/design/core_app_integration.md`,
`docs/design/session_protocol.md`, `docs/design/runtime_network.md` and
`docs/design/runtime_message_model.md`. It matched a negating word (仍未, 未交付, 未完成, 未实现, 未接入,
尚未, 仍缺, 没有, ...) governing a capability keyword (AOI, 裁剪, 关卡多用户, 物理角色, 匿名, 身份目录, 三维, World
delta, BRWD, 0x400A, aspect, level rebaseline, 自动换级, 每 epoch, 可靠日志, publication,
snapshot notice, 指标协议, 告警, 客户端物理角色预测, 视角, ...). The scan found 289 lines across the
nine documents, 27 capability groups.

Three consequences decided the design:

1. **Line-level notes at every match are not workable.** 289 insertions across nine documents would
   touch hundreds of lines, the notes would duplicate each other, and the documents already keep
   their history by the rule that the dated log is not rewritten. `docs/Implementation_Status.md`
   alone is an append-only delivery log of 17644 lines; marking its historical boundaries is not
   what a reader needs.
2. **Some scanned matches are not stale at all.** Three examples found by reading the matched lines:
   `docs/cross_engine/missing_capabilities.md:82` says the AOI scope predicate is not called by the
   Publication, the Runtime adapter or `core_app --world-replication`. The AOI scope adapter
   `break_net_entity_scope_keep` is still called only from tests; production uses core_app's own
   predicate `net_world_prediction_keep`. The sentence is true and must not be "corrected".
   `missing_capabilities.md:316` says the default interest culling does not cull the fixed
   diagnostic objects; the flag `--interest-cull-fixed-objects` exists but is off by default, so the
   default behaviour is as stated. Several other matches are words such as 告警 or publication used in
   unrelated contexts. A note written per match would therefore create new false statements.
3. **In-place edits move line numbers that other documents cite.** 55 citations in `docs/**/*.md`
   point into the nine documents (two more sit in source comments). Most are above the stale
   sentences, but `docs/superpowers/plans/2026-11-20-arm64-*.md` cite `missing_capabilities.md:280`,
   which lies after line 208 of the same file. No document outside this slice cites
   `docs/design/online_session_network.md:189`. Editing in the middle of a file shifts those
   citations. A correction that replaces text on the same lines, without adding or removing lines,
   does not shift anything.

## Approach

Three changes, no production code and no new production behaviour.

### 1. A status ledger: `docs/cross_engine/cryengine_parity_status.md`

A new document that states, in one table, each capability of the line, the commit that delivered
it, the identity anchor in the tree that the delivery left, and the registered test that exercises
it. The identity anchor is a symbol or literal added by the delivery commit that can be searched in
the tree, for example the public API name `break_world_session_publish_from_log` or the constant
`CORE_APP_PREDICTION_STATE_BYTES`. The table is the single "current status" reference that the
per-document notes point to; it does not replace the existing per-document current-status sections,
it is the place that is checked.

The ledger is a new file next to the existing `docs/cross_engine/missing_capabilities.md`; `docs/design/cryengine_parity.md` is a behaviour-contract ledger with its own per-contract ids and is not changed. The ledger has three tables:

- **Delivered**, one row per capability: `capability | commit | anchor (file + text) | test`.
- **Still open**, one row per known open boundary that the line's documents still describe as
  missing and that the tree does not deliver: for example the editor aspect wiring, the full asset
  chain, authoritative simulation merge, the `break_aoi` grid in `core_app` (deliberately not
  used), remote user presentation and interaction, cross-machine
  acceptance, the multi-replica directory service. Each row names the document and sentence it
  corresponds to.

### 2. Correct the statements the documents present as current

Only sentences in sections that a document presents as its current state are corrected, only where
the sentence is false, and only where no other document cites that line by number. The text on the
line changes; the number of lines stays the same, so no citation shifts.

| Document | Location | Presented as current by | Correction |
|---|---|---|---|
| `docs/cross_engine/missing_capabilities.md` | line 30, cross-module boundary | heading "跨模块的共同边界（2026-12-06）" | the network CI lane statement is accurate (no credential, no test ran; verified on run 50787756880); leave it |
| same | line 137 | section "6. 网络", 仍缺 | the production DEATH/REVIVE loop to the production client is delivered (`d2b62b5f`, `test_core_app_network_remote_input_revive`) |
| same | line 81 | section "2. ECS / 实体", 仍缺 | "跨 World 持久身份" is delivered as a library (`a6b3523f`); keep the other three items |
| same | line 83 | section "2. ECS / 实体", 仍缺 | a per-connection level user, its physics character and the slot identity are delivered (`8223d3ab`, `0f50fb87`) |
| same | line 138 | section "6. 网络", 仍缺 | BRWD message id, registry, fragment mapping, authenticated phase and completion drain are delivered (`a900c257`) |
| same | line 140 | section "6. 网络", 仍缺 | "仍缺完整生产客户端" is false since `11393b37`; the production client exists and is read-only for World |
| same | line 208 | section "10. 音频", 仍缺 | "`core_app` 没有客户端模式" is false since `11393b37`; the client does not receive voice |
| same | line 314 | section "17. 大世界 / 流式", 仍缺 | prediction rollback is delivered to the production client (`3c907e3a`); the other two items stay |
| same | line 316 | section "17. 大世界 / 流式", 仍缺 | the default still does not cull the fixed objects, but the reason is the dedicated flag `--interest-cull-fixed-objects` (`de96f8af`), not `--level-user-interest-radius` |
| `docs/design/online_session_network.md` | line 189 | dated 2026-11-24 section | add a same-line pointer to the reconciliation list at line 819; the sentence itself stays as the dated record |
| same | line 11 | section "1. 目标与边界" | `break_net` and `core_app` link `break_online`; the editor gets it through `break_net` in Snowflake builds |
| `docs/design/runtime_world_aoi_integration.md` | lines 3, 21 | status line and the "现状" heading | the fan-out is culled per connection since 2026-11-30; the heading now names its design date |
| `docs/design/runtime_network.md` | lines 27, 113, 125, 127, 140, 307, 312, 321 | sections 1.2, 4.3, 5.2, 5.3, 10.3, 11 | timeout/eviction, TLS, AUTH-v2, the registry contents, session reclaim and the read-only snapshot publication are delivered |
| `docs/design/runtime_message_model.md` | lines 305, 307 | section 9 | same two deliveries as in `runtime_network.md` |
| `docs/design/session_protocol.md` | line 110 | section "Envelope wire format" | the table lists IDs 1–3 and `0x4001`–`0x4008`; the registry holds 40 (CRYPTO=ON) / 37 (OFF) definitions |
| `docs/design/core_app_integration.md` | lines 33, 41 | sections "生产远端客户端 Task 4" and "Task 3" (2026-12-10) | dated delivery records; first corrected, then restored and listed in the kept table after review |
| `docs/design/session_protocol.md` | lines 21-25, 当前仍没有 | heading 当前仍没有 | the listed items are still open (account backend, Lua callback, editor RPC, online update, anti-tamper); no change. Line 25 also says the codec uses only the default registry, which is stale; other documents cite it, so it is listed in the kept table |

That is 23 same-line corrections in six documents. Lines 33 and 41 of `core_app_integration.md`
were corrected in the first pass and restored after the first review: they are dated delivery
records of 2026-12-10 and were true when written, so they belong in the kept table. Lines 49 and 57
of the same file are records of the same kind; they were never rewritten and are listed there too.

**Statements that stay although they are stale.** A dated delivery record keeps its original text by
the documents' own rule, and a line that another document cites by number is not rewritten, because
the citing sentence depends on what the cited line said. The ledger lists such statements in a
third table, "保持原文的过时语句", with its position, the clause that is stale and the citing lines.
The contract checks that the clause is still on that line, so that a later edit of the line cannot
leave the ledger behind. The rows are:

| Position | Stale clause | Cited by |
|---|---|---|
| `ecs_snapshot_replication_aoi.md:3` | "formal runtime/session integration is a separate boundary" | `docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`） |
| `ecs_snapshot_replication_aoi.md:71` | "Publication is not yet a separate mutex-protected current-snapshot service" | `docs/design/runtime_hot_reload.md:245`（`61-72`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:90`（`43-72`）、`docs/design/runtime_security.md:93`（`7-18,45-78`） |
| `ecs_snapshot_replication_aoi.md:147` | "The focused API has no timeout or eviction policy" | `docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `ecs_snapshot_replication_aoi.md:153` | "formal runtime/session publication integration" | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `ecs_snapshot_replication_aoi.md:154` | "Wire schema/tick fields" | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `ecs_snapshot_replication_aoi.md:156` | "client prediction/rollback" | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `ecs_snapshot_replication_aoi.md:157` | "Real Snowflake registration/socket send integration" | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `ecs_snapshot_replication_aoi.md:158` | "security/authentication" | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `ecs_snapshot_replication_aoi.md:160` | "cross-World persistent NetEntityId" | 无（现状表自身） |
| `ecs_snapshot_replication_aoi.md:369` | "所以生产路径仍向每个连接发送完整 World" | `docs/cross_engine/missing_capabilities.md:82` |
| `ecs_snapshot_replication_aoi.md:750` | "姿态相关的俯仰限制在 2026-12-14 当时记录为“趴下、梯子等”未做" | `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md:10` |
| `core_app_integration.md:33` | "CLI 仍未接入" | 无；生产远端客户端 Task 4（2026-12-10）小节 |
| `core_app_integration.md:41` | "当前尚未实现更高 CSNP 的换代和 CLI" | 无；生产远端客户端 Task 3（2026-12-10）小节 |
| `core_app_integration.md:49` | "尚无 World 实例" | 无；生产远端客户端 Task 2（2026-12-10）小节 |
| `core_app_integration.md:57` | "完整生产客户端仍未接入" | 无；角色预测的提交 tick（2026-12-10）小节 |
| `core_app_integration.md:1776` | "仍缺：对端语音混音、按对端静音" | `docs/cross_engine/missing_capabilities.md:208` |
| `runtime_message_model.md:248` | "当前文档明确此 service 尚不存在" | 无；Phase A 正式化顺序（2026-10-22）小节 |
| `runtime_message_model.md:250` | "当前 reassembler 只支持 reset/destroy，无 timeout/eviction" | 无；同上 |
| `runtime_network.md:19` | "生产客户端预测回滚集成" | `docs/cross_engine/missing_capabilities.md:141`、`docs/cross_engine/missing_capabilities.md:313` |
| `runtime_network.md:473` | "本项没有自动换级" | `docs/cross_engine/missing_capabilities.md:81`、`docs/cross_engine/missing_capabilities.md:314` |
| `runtime_world_aoi_integration.md:23` | "（约 334 行）" | 无；2026-11-26 原设计正文，小节标题已注明设计时点 |
| `runtime_world_aoi_integration.md:24` | "break_world_session_publish_snapshot(session, key, lease->snapshot, level)" | 无；同上 |
| `runtime_world_aoi_integration.md:25` | "即所有连接收到同一份完整 target" | 无；同上 |
| `runtime_world_aoi_integration.md:172` | "未设置 `publish_keep`" | 无；2026-11-26 原设计正文 |
| `runtime_world_aoi_integration.md:173` | "没有 AOI 数据来源，不属于可接线项" | 无；2026-11-26 原设计正文 |
| `runtime_world_aoi_integration.md:228` | "仍未交付：多维位置与空间索引" | `docs/cross_engine/missing_capabilities.md:97` |
| `runtime_world_aoi_integration.md:245` | "仍未交付：按身份或按组的裁剪范围、固定诊断对象的裁剪" | `docs/cross_engine/missing_capabilities.md:316` |
| `session_protocol.md:25` | "envelope codec 当前仍以 default registry 为编码/解码入口" | `docs/design/runtime_message_model.md:323`（`1-19,21-84,174-237`）、`docs/design/runtime_security.md:125`（`21-37,40-84,164-187`）、`docs/design/security_threat_model.md:23`（`21-37`）、`docs/design/security_threat_model.md:169`（`21-37`） |
| `session_protocol.md:197` | "entry 关闭后不会复用" | `docs/design/runtime_message_model.md:323`（`1-19,21-84,174-237`） |
| `session_protocol.md:332` | "没有 BRWD message ID" | 无；`missing_capabilities.md:138` 已更正，不再引用 |

Every other matched sentence lies in a dated delivery record or in original design text and stays as
written. That includes `missing_capabilities.md:538`, which says "core_app 没有客户端模式" (without
backticks) inside the dated audio entry of 2026-11-19: the document's own reading rule keeps dated
entries as written, so only line 208 in the current-status section is corrected. The contract's
retired clause for that sentence is the backticked form `` `core_app` 没有客户端模式 ``, which
occurs only on line 208. The 30 kept rows are the stale statements another document cites by number
(17), the two dated lines this slice corrected and then restored (`core_app_integration.md:33`,
`:41`), dated or original-design lines that were never rewritten (9), one line whose only citer
this slice corrected (`session_protocol.md:332`), and one row of a document's own status table
(`ecs_snapshot_replication_aoi.md:160`).
Each of the nine documents gets one section appended at its end, in its own style, that says the
current status of the line is in the ledger and that dated sections keep their original text.
Appending at the end shifts no line.

### 3. A contract test: `engine/tests/test_status_ledger.py`

`test_status_ledger.py`, registered as `test_status_ledger` with labels `headless;platform_contract`,
reads `docs/cross_engine/cryengine_parity_status.md` and checks every Delivered row against the
tree:

- the capability name is non-empty and unique;
- the commit is eight lower-case hexadecimal digits;
- the anchor **file** exists and its text contains the anchor literal;
- the test name is registered in `engine/CMakeLists.txt` (`add_test(NAME <name>` or
  `add_test(NAME <name>_${...}` over a `foreach` list); a name that only a C test defines is not a
  registered test;
- the Delivered, Open and Kept tables hold exactly the rows the contract lists.

The contract does not run Git. A CI checkout is shallow by default (no `fetch-depth` in
`.github/workflows/ci.yml`), and in a depth-1 clone `git merge-base --is-ancestor <old commit> HEAD`
fails with exit 128 and `git log -S` answers with the only commit present. The clean-room lane
exports with `git archive`, which has no Git metadata at all. The two Git-dependent properties are
therefore verified once, at delivery time, by a script the plan runs in the full clone and the
independent reviewer re-checks:

- the commit is an ancestor of `HEAD` (`git merge-base --is-ancestor`, exit 0);
- the anchor literal was introduced in the anchor file by that commit (`git log --reverse -S
  <literal> -- <file>` lists it first).

Both properties held for all 42 rows at `5d4e3512`, where the table was first verified, and for
all 54 rows of the final ledger at HEAD. The contract keeps the tree-checkable half true on every
lane.

It also checks the coherency of the documentation:

- the ledger file exists and holds the exact Delivered, Open and Kept row sets the contract lists
  (54, 15 and 30 rows);
- each of the nine documents has, under some `## ` section, a line that starts with the closing
  pointer `` 本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准 ``; a
  sentence that only cites the ledger in the middle of the text does not count;
- the statements corrected in place no longer contain the false clause (for example
  `missing_capabilities.md` line 208 no longer contains "没有客户端模式");
- every Kept row names a line that exists and still carries its stale clause.

Exit codes: 0 clean, 1 findings, 2 self-test failure or unreadable input.

The contract is what makes this TDD: on the unchanged tree it is RED for every Delivered row
because the ledger does not exist, and for every appended section because the sections are not
there. It turns GREEN when the ledger, the same-line corrections and the appended sections are in
place. A mutation that breaks one anchor, one commit, one test name, one row or one appended
section fails the contract.

### Why a ledger rather than per-sentence notes

| Option | Trade-off |
|---|---|
| **Ledger + in-place correction of current-state sections + closing pointer (chosen)** | One checked current-status reference; the log keeps its history; line numbers do not move; a test keeps every row true. |
| Per-statement notes at all 289 matches | Unworkable: hundreds of duplicate notes; reading showed the scan includes true statements and unrelated matches; inserted lines shift 55 citations. |
| One reconciliation section appended to each document | Duplicated tables per document drift apart; no single checked reference. |
| Rewrite the dated sections | Loses the record the documents keep on purpose; no test can tell an intended rewrite from a mistake. |

## Ledger rows

The Delivered table is generated from the verified capability list. Each row was checked by

- `git merge-base --is-ancestor <commit> HEAD` exit 0;
- the anchor text present in the tree at a named file;
- the test registered in `engine/CMakeLists.txt`.

| Capability | Commit | Anchor (file + text) |
|---|---|---|
| core_app enables World replication (`--world-replication`) | `8183f552` | `engine/apps/core_app/main.c` + `"--world-replication"` |
| World delta on the wire and in a session (`0x400A`, `0x400B`) | `a900c257` | `engine/src/network/break_net_message_registry.h` + `BREAK_NET_MESSAGE_ID_WORLD_DELTA` |
| Fragment session bridge (`0x4009`) and real socket loopback | `ec6cf06e` | `engine/src/network/break_net_message_registry.h` + `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT` |
| 重组超时原语 | `64d1c961` | `engine/src/network/break_replication_fragment.h` + `break_replication_reassembler_expire` |
| 重组池超时驱逐 | `9e70a03a` | `engine/src/network/break_replication_fragment.h` + `break_replication_reassembly_pool_expire` |
| Reassembly pool expiry schedule | `a5e5f44f` | `engine/src/network/break_replication_fragment.h` + `break_replication_reassembly_pool_set_expiry_schedule` |
| core_app aspect replication and drain (`--aspect-replication`) | `f32e3d73` | `engine/apps/core_app/main.c` + `"--aspect-replication"` |
| Runtime World adapter registered by core_app | `52a2fc2f` | `engine/apps/core_app/core_app_net_transport.c` + `core_app_net_transport_world_adapter_register` |
| Runtime snapshot notice data plane | `14309349` | `engine/src/runtime/runtime_world_session.c` + `break_runtime_world_session_submit_publish_current` |
| Server automatic level advance | `592095d2` | `engine/apps/core_app/core_app_net_transport.c` + `net_world_advance_level` |
| Production client level rebaseline | `aacb91dc` | `engine/apps/core_app/core_app_remote.c` + `network_client_rebaseline` |
| Reliable per-epoch World publish (`--world-reliable`) | `fecfdcf8` | `engine/src/ecs/world_session.h` + `break_world_session_publish_from_log` |
| Adapter log mode (log reader per connection) | `a53aac0d` | `engine/src/runtime/runtime_world_session.c` + `runtime_world_drop_reader` |
| core_app `--world-reliable` through the adapter log mode | `8d584134` | `engine/apps/core_app/core_app_net_transport.c` + `publish_log_max_unacked` |
| Per-connection culling on the publication path | `491ffa02` | `engine/apps/core_app/core_app_net_transport.c` + `net_world_prediction_keep` |
| Per-connection culling on the reliable log path | `61381f6e` | `engine/tests/test_core_app_net_transport.c` + `world_prediction_interest_reliable_culls_every_epoch_per_connection` |
| delta CREATE 按 wire 编号放置 | `199e58a2` | `engine/src/ecs/world_delta.c` + `Entity created = world_create_entity_at(world, record->entity);` |
| Two-dimensional prediction body (superseded by 3D) | `f2030fbc` | `engine/apps/core_app/core_app_network.c` + `static u64 prediction_ring_distance(i32 from, i32 to) {` |
| Three-dimensional prediction body | `5a737773` | `engine/apps/core_app/core_app_network.h` + `#define CORE_APP_PREDICTION_STATE_BYTES 24u` |
| Cull level users by physics distance | `a6ec4303` | `engine/apps/core_app/core_app_net_transport.c` + `level_user_interest_radius` |
| Fixed-object cull (`--interest-cull-fixed-objects`) | `de96f8af` | `engine/apps/core_app/core_app_net_transport.c` + `interest_cull_fixed_objects` |
| Identity-group culling (`--prediction-interest-same-group`) | `5065659f` | `engine/apps/core_app/core_app_net_transport.c` + `prediction_interest_same_group` |
| Device identity on prediction slots (component 10) | `0f50fb87` | `engine/apps/core_app/core_app_net_transport.c` + `net_world_prediction_identity` |
| Anonymous prediction slots (`--prediction-anonymous`) | `075757ac` | `engine/apps/core_app/main.c` + `"--prediction-anonymous"` |
| Identity directory persisted to a file | `9080ce8f` | `engine/apps/core_app/main.c` + `"--identity-directory-file"` |
| Shared-file identity directory | `72c63755` | `engine/apps/core_app/main.c` + `"--identity-directory-shared-file"` |
| Remote mTLS identity directory | `a6364b09` | `engine/apps/core_app/main.c` + `"--identity-directory-address"` |
| A reconnecting device returns to its slot through the identity directory | `ccf11d16` | `engine/apps/core_app/core_app_net_transport.c` + `static void net_reclaim_identity_slots(CoreAppNetTransport *t)` |
| Level users and physics characters (`--level-users`) | `8223d3ab` | `engine/apps/core_app/main.c` + `"--level-users"` |
| Authority merge wired to the connection lifecycle (client view) | `920a1bcd` | `engine/apps/core_app/core_app_net_transport.c` + `net_client_view_open` |
| Production client sends its view yaw | `799e2ce9` | `engine/apps/core_app/core_app_remote.c` + `view_sent` |
| View yaw drives the movement direction | `b88d2fde` | `engine/apps/core_app/core_app_remote_input.c` + `const f64 sy = sin(input->view_yaw);` |
| 客户端视角俯仰积分与站立限制 | `7b4bad49` | `engine/apps/core_app/core_app_remote_input.c` + `core_app_remote_input_view_pitch` |
| 客户端视角俯仰按姿态夹取 | `9a785098` | `engine/apps/core_app/core_app_remote_input.c` + `#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT` |
| View direction drives fire | `b36ec634` | `engine/apps/core_app/core_app_remote_input.c` + `out->max_distance = 2000.0f;` |
| Client-side character prediction and reconciliation | `3c907e3a` | `engine/apps/core_app/core_app_remote.h` + `predict_reconciles` |
| Server-step reconciliation review fix | `e593bee5` | `engine/apps/core_app/core_app_remote.c` + `remote_prediction_first_pending_matches` |
| Prediction presentation mirror | `6875776f` | `engine/apps/core_app/core_app_remote.h` + `core_app_remote_prediction_world` |
| Cross-World persistent identity map (library) | `a6b3523f` | `engine/src/ecs/net_entity_map.h` + `BreakNetEntityId` |
| BRCE 事件线上格式的 source/target 字段采用持久身份 id | `fa492ae9` | `engine/src/network/break_combat_wire.h` + `BreakNetEntityId source;` |
| 战斗 Session 从映射表取 BRCE 的 source/target 持久身份 id | `3f7c10a1` | `engine/src/network/break_combat_session.c` + `break_net_entity_map_id(session->entities, session->world_key, entity, out_id)` |
| BRPJ 事件线上格式的 owner/host 字段采用持久身份 id | `b6ad7651` | `engine/src/network/break_projectile_replica.h` + `BreakNetEntityId owner_id;` |
| 战斗 Session 用持久身份 id 填 BRPJ 的 owner | `4eed466b` | `engine/src/network/break_combat_session.c` + `event.owner_id = source_id;` |
| AOI scope to filter predicate adapter (library) | `6a16139e` | `engine/src/ecs/net_entity_map.h` + `break_net_entity_scope_keep` |
| Metrics remote transport | `baf4a14b` | `engine/src/runtime/runtime_metrics_push_http.h` + `break_runtime_metrics_push_http` |
| Metrics snapshot history | `97271caa` | `engine/src/runtime/runtime_metrics.h` + `BreakRuntimeMetricsHistory` |
| Metrics alert edges delivery | `ee5a62df` | `engine/src/runtime/runtime_metrics_push_http.h` + `break_runtime_metrics_encode_alert_edges` |
| Production remote client (`core_app --connect`) | `11393b37` | `engine/apps/core_app/main.c` + `"--connect"` |
| Read-only World snapshot publication | `97406a1a` | `engine/src/ecs/world_snapshot_publication.h` + `BreakWorldSnapshotPublication` |
| BRWD/v1 World delta codec | `34b882c3` | `engine/src/ecs/world_delta_wire.h` + `BREAK_WORLD_DELTA_WIRE_VERSION` |
| Aspect completion drain | `0a13971a` | `engine/src/network/break_online_aspect_session.c` + `break_aspect_session_drain` |
| TLS transport mode | `576430fd` | `engine/src/network/break_net_adapter.h` + `break_net_reactor_set_tls` |
| AUTH-v2 session handshake | `aa57893c` | `engine/src/network/break_session.h` + `break_session_set_auth` |
| 生产服务端自动复活（`--combat-auto-revive`） | `d2b62b5f` | `engine/apps/core_app/main.c` + `"--combat-auto-revive"` |

The ledger's `test` column holds the name CMake registers for the test that exercises the anchor;
when one test covers several rows it is repeated. Rows added after the first verification use the
ledger's own capability names.

Two rows name a capability that a later commit superseded. The two-dimensional body was replaced by
the three-dimensional body in `5a737773`; its anchor is the ring-distance helper that the 2D commit
introduced and the 3D commit kept. The `break_prediction_insert_steps` API was added in `4b0a0cd0`
and corrected by `e593bee5`; the ledger row is the correction, whose anchor is the pending-entry
check the correction added to the production client.

An anchor must be a literal that the named commit introduced in the named file. `git log --reverse
-S <literal> -- <file>` must list that commit first. The plan verifies this for every row; the
contract checks that the literal is present in the file at test time.

The Open table lists at least these rows, each with the document and sentence that still says so:
editor aspect wiring; authoritative simulation merge; full asset chain; the `break_aoi` grid in
`core_app` (deliberately not used, 8 slots compared pairwise);
remote user presentation, interaction, collision and saving; cross-machine and physical-device
acceptance; the multi-replica directory service; per-connection selection of `key_id` visibility;
the aspect voice mixer in the production client (the library `BreakVoiceMixer` exists; `core_app
--connect` receives no voice); `missing_capabilities.md:538` keeps its dated wording.

Two sentences that the scan flagged were checked against the code and are not open:
`online_session_network.md:156` says the completion drain must verify `BRA1.schema_hash ==
expected_base` before apply; `break_aspect_apply` verifies the hash against the store's schema
(`engine/src/network/break_online_aspect.c`, `schema_hash != break_aspect_schema_hash(store)`).
`missing_capabilities.md:82` says the AOI scope predicate is not called by the Publication, the
Runtime adapter or `core_app --world-replication`; `break_net_entity_scope_keep` is still called
only from `engine/tests/test_net_entity_map.c`, and production uses core_app's own
`net_world_prediction_keep`. Both stay as written.

## Exact corrections

The implementation plan fixes the exact before/after text of each same-line correction and each
appended section. The rule for each correction: the replacement sentence must be true of the tree,
name the delivery commit or the ledger, and keep the line count of the paragraph unchanged.

## Verification

- RED: `python3 engine/tests/test_status_ledger.py` on the unchanged tree prints findings for the
  absent ledger and the absent closing sections and exits 1; CTest `test_status_ledger` fails after
  `cmake -S engine -B build-predict`.
- GREEN: after the ledger, the corrections and the appended sections, the same command exits 0.
- Mutation: remove one ledger row's anchor text from its file, rename one test, drop one ledger
  row, drop one closing section, restore one retired clause, change one Kept row's line number;
  each must fail the contract with that row or document named; restore. The commit half is checked
  by the delivery script, not by a mutation: `git merge-base --is-ancestor` on a commit that is not
  an ancestor returns 1.
- Repository contracts: `test_repo_naming_contract` (STAGE 4 scans every edited document),
  `test_core_app_contract_compat` and `test_source_encoding` (mojibake scan).
- Line-number citations: after the edits, a script compares every `file.md:NNN` citation found in
  `docs/` against the cited line before and after; the cited line's content must be unchanged.
  Appended sections at end of file do not shift; the corrections keep the line count.
- Complete unfiltered gate: `cmake --build build-predict`, then
  `ctest --test-dir build-predict -j3 --output-on-failure`: 686 tests expected, 0 failures, the four
  configuration skips unchanged.
- Delivery script (full clone, run once): for every row `git merge-base --is-ancestor <commit>
  HEAD` exits 0 and `git log --reverse -S <literal> -- <file>` lists `<commit>` first; the output
  is kept with the gate logs.
- An independent `coder` reviewer checks every ledger row against the commit, the anchor and the
  test, and every correction against the code.

## Assumptions

- The ledger's language is Chinese for prose and the existing documents' terms, with the anchor
  literals in English as they appear in the code.
- `docs/cross_engine/missing_capabilities.md:30` (network not executed in CI) is accurate and is
  left as written; the plan verifies that the Snowflake CI job still records UNAVAILABLE without a
  credential and that no other CI lane enables the network (checked on run 50787756880).
- Line numbers in this design are the ones at `d3e4931e`.
- The dated spec `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md` is not
  edited; because the corrections keep line counts and the appended sections are at the end, its
  citation to `ecs_snapshot_replication_aoi.md:750` does not move and needs no change.
- The ledger is a live document: a later slice that delivers an Open row moves it to Delivered in
  the same change and the contract keeps it verifiable.
