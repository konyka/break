# Projectile Server Firing Origin Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 注册 `shooter_origin` 时，弹丸也从服务端起点、朝客户端声称命中点发射（不截断飞行），对应 Cry CBullet 的 `NetShoot`→`NetShootEx`→`Launch`。

**Architecture:** 提取 hitscan 已有替换逻辑为文件内 `resolve_server_aim()`，hitscan 与弹丸共用；弹丸分支在任何副作用前调用，失败拒绝；`pending->request` 与 BRPJ SPAWN 使用服务端发射参数。NULL 回调逐位兼容。core_app 已注册回调，无新接线。

**Tech Stack:** C11、CMake/CTest、break_combat Session、core_app combat runtime、测试客户端/真实 core_app 两进程。

规格：`docs/superpowers/specs/2026-12-12-combat-projectile-server-origin-design.md`。工作目录：`/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote`。构建目录 `build-baseline`、`build-combat-asan`、`build-combat-tsan`。

## Global Constraints

- 基线 `576b839200a8df83eda17a9066988a53b456755f`；detached worktree；不合入 master、不改写历史、不强推、不建 PR。
- Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改；BRCF/BRCE/BRPJ wire、消息 id、registry 不变。
- `shooter_origin == NULL` 时 hitscan 与弹丸逐位兼容。
- 弹丸拒绝（回调失败、非 finite、声称点重合、方向退化）发生在占用 pending、调用继承速度、扣弹、发事件、mark replay 之前，不退回客户端起点。
- 弹丸飞行不按声称点截断。
- 每任务先真实 RED 再 GREEN；不得放宽既有断言；文档证据只写实际取得结果。

---

### Task 1: Session 共用 helper 与弹丸替换

**Files:**
- Modify: `engine/src/network/break_combat_session.c`（hitscan 替换段、弹丸分支 :402-429、emit_projectile_spawn :292-310）
- Test: `engine/tests/test_break_combat_session.c`

- [ ] **Step 1: RED。** 反转 `projectile_path_ignores_server_origin`（改名 `projectile_launches_from_server_origin_toward_claimed_hit`）：projectile fixture 注册回调，server_origin=(0,0,0)，客户端 origin=(0,0,4)、direction=(0,0,2)、max=100；断言 origin_calls=1，SPAWN initial_position=(0,0,0)、initial_direction≈(0,0,1)，飞行后正常 IMPACT/DAMAGE。新增：
  - `projectile_server_origin_rejections_have_no_side_effects`：四种拒绝子情形，断言 rejected++、projectiles_launched 不变、无 SPAWN/SHOT、弹匣不变、pending 未占用（随后同 sequence 合法重投被接受）。
  - `projectile_without_origin_callback_keeps_client_launch`：未注册回调，SPAWN 等于客户端值。
  - `projectile_completion_uses_server_launch_origin`（Task 3 由 `_launch_request` 改名）：IMPACT 完成时 DAMAGE/RETIRE 关联正确（pending 保存服务端版本，可通过 SPAWN 与后续事件一致性或已有 seam 断言）。
  运行 `cmake --build build-baseline --target test_break_combat_session -j3 && ctest --test-dir build-baseline --output-on-failure -R '^test_break_combat_session$'`，保存 `build-baseline/projectile-origin/task1-red.log`。
- [ ] **Step 2: 实现。** 提取 `resolve_server_aim()`，hitscan 改为调用它（行为不变）；弹丸分支在 `find_pending_free` 之前调用（回调为 NULL 跳过），用结果构造 launch，并令 `pending->request` 为 origin/direction 替换后的副本；`emit_projectile_spawn` 使用 `pending->request` 或显式传入的服务端值。
- [ ] **Step 3: GREEN 与回归。** `ctest -R '^(test_break_combat_session|test_break_kernel_combat|test_core_app_combat)$'` 全过；`git diff --check`。
- [ ] **Step 4: 提交** `feat(combat): launch projectiles from the server firing origin`。

### Task 2: 测试客户端校验更新、弹丸 tamper 真实回路与回归

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`（SPAWN 校验 :1934-1946；新增弹丸 tamper 模式）
- Modify: `engine/CMakeLists.txt`、相关 cmake 脚本（注册新 CTest）

- [ ] **Step 1: RED。** 先只更新独立客户端 SPAWN 校验为服务端规则（initial_position 与发送后某帧 User 眼位一致、容差 0.01；direction 与客户端声称命中点共线），并新增 `combat-projectile-origin-tamper` 模式（客户端 origin 置于 Chaser 旁，期望 SPAWN 位置为服务端眼位）。在 Task 1 之前的提交上运行不可行时，以“新 tamper 在暂时禁用 core_app 回调注册的工作副本上 RED”作为证据，或直接记录 Task 1 提交前后对比；保存日志。
- [ ] **Step 2: GREEN。**
```bash
cmake --build build-baseline --target core_app test_core_app_net_client test_break_combat_session -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_network_combat.*|test_core_app_network_remote_input_fire.*|test_core_app_network_remote_projectile_production.*|test_core_app_network_remote_combat.*|test_core_app_combat|test_break_combat_session)$'
```
全部 PASS，既有数值断言不放宽；新 tamper 连跑 5 次稳定。
- [ ] **Step 3: 提交** `test(network): verify projectile server origin end to end`。

### Task 3: 变异、CI、文档

- [ ] 变异（sha256 before/mutated/restored，日志 `build-baseline/projectile-origin/`）：删除弹丸替换；失败退回客户端起点；只替换 hitscan。各实际 RED 并精确恢复 GREEN。
- [ ] CI：新 CTest 加入 `.github/workflows/ci.yml` Snowflake 正则与计数，同步 `test_ci_execution_semantics.cmake`，文档计数同步（macOS 只写配置）。
- [ ] 文档：新增 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`；更新规格 §6 所列文档的信任边界表述；规格/计划追加执行记录；全量/sanitizer/HEAD 合同/CI/推送写 PENDING，不预写自身 SHA。
- [ ] focused + 仓库合同，`git diff --check`，提交 `docs(combat): record projectile server origin evidence`。

### Task 4: 终审、fresh 门禁与推送

- [ ] 整分支独立终审（BASE `576b8392`），一次修复波 + scoped 复审。
- [ ] fresh：完整构建 + 全部 fuzz targets、未过滤 CTest、`-L fuzz`、ASan+UBSan/LSan（新 tamper ≥10 次）、TSan、两种 no-tests、仓库合同；生产全进程 Lua/core_app TSan NOT RUN。
- [ ] 验证提交 + 该 HEAD 三项合同（`test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)`）。
- [ ] fetch + ancestor 检查 + 普通 push + `ls-remote`；记录 `gh run list`/`gh pr list`；最终状态文档提交（不含自身 SHA），重跑三项合同后再 fast-forward。

---

## 执行记录

- Task 1：`19d22cda`（`feat(combat): launch projectiles from the server firing origin`）。提取 `resolve_server_aim()`，弹丸在占用 pending 前替换起点/方向；Session RED 42/45 → GREEN 45/45。`network_combat_projectile` 按预期因旧逐位 SPAWN 校验 RED（protocol_errors=2），留给 Task 2。
- Task 2：`f3ae4e21`（`test(network): verify projectile server origin end to end`）。独立客户端 SPAWN 改为服务端规则校验，新增 `test_core_app_network_combat_projectile_origin_tamper`（spawn_to_tampered 2.906，连续 5 次相同）；禁用 core_app 回调时 tamper RED；回归 22/22。
- Task 3：测试提交 `test(combat): name projectile origin evidence precisely`（完成用例改名为 `projectile_completion_uses_server_launch_origin`；`projectile_spawn_verify` 注释写明“一次一发”配对前提与发射帧 CSNP 须先于 RETIRE 到达的限制（终审修复波更正了最初“同帧发射命中”的表述））。三项计划变异均实际 RED 并精确恢复 GREEN：删除弹丸替换（Session 3 例 + tamper 3 项）、失败退回客户端起点（拒绝用例）、只替换 hitscan（Session 3 例 + tamper 3 项）；诚实模式三项中均 PASS。追加“`pending->request` 保存客户端副本”实际全绿，记为不可观测。CI Snowflake 50→51，`test_ci_execution_semantics` 先 RED 后 GREEN。文档提交 `docs(combat): record projectile server origin evidence`。
- 终审修复波（不预写自身 SHA）：F1–F5 文档校正；新增不共线 Session 用例 `projectile_direction_points_from_server_origin_to_claimed_hit`（46/46），“服务端起点+客户端方向”变异仅该用例在 Session 中 RED、两进程 honest/tamper 也 RED，精确恢复后 GREEN；详见规格 §8 与 `.superpowers/sdd/2026-12-12-combat-projectile-server-origin/final-fix-report.md`。
- 终审：整分支终审（BASE `576b8392`）With fixes，无 Critical/Important；修复波后 scoped 复审全部 ADDRESSED，Ready to merge。
- Task 4 fresh 门禁（代码 HEAD `34b91b38`，详见规格 §9）：完整构建与 31 个 fuzz target rc=0；未过滤 **675 = 671 PASS + 4 SKIP + 0 FAIL（385.10 秒）**；fuzz **36/36**；ASan+UBSan/LSan **37/37（63.48 秒）**，0 诊断，`projectile_origin_tamper`/`origin_tamper` 各 10/10、`combat_projectile`/`_drop`/`_lifecycle` 各 5/5；TSan 直接 **157/157**、canonical fire 7/7；普通树 `projectile_origin_tamper` 0/20 失败；两种 no-tests 与复建通过；仓库合同 6/6。
- 既有测试稳定性问题：`test_core_app_network_remote_projectile_production_lethal` 门禁内 1/10 失败；基线 `576b8392` 上 8/120、HEAD 上 3/190 失败，均为第 16 发（Chaser 死后）RETIRE 为 BLOCKED 而非 IMPACT，测试只等待 IMPACT；不是本切片引入，本切片未改该测试，留给下一切片修复（规格 §9）。
- 验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`：验证提交精确 HEAD 三项合同 **3/3 PASS（179.01 秒）**。
- 首轮交付：首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。
- 剩余：本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产全进程 Lua/core_app TSan NOT RUN；macOS 51 仅配置。
