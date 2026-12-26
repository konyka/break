# Aspect 显式跨 handle 身份切换实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 交付 owner 显式调用、同 Store 原子的 persistent-id 跨 handle 切换，并以真实 Session 证明旧退休、显式 cutover、新 BRA2 baseline 的完整顺序。

**Architecture:** Store API 全量前置校验后一次性退休 source、初始化 target 并写入同一 id；不搬值或 epoch。AOI/Session 仍使用现有退休和 fresh-baseline 路径，应用必须在发送新 baseline 前显式切换接收 Store。

**Tech Stack:** C11、Aspect BRA2/AOI/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CMake/CTest、sanitizers。

## Global Constraints

- 工作树 `.worktrees/aspect-identity-migration`；规格 `docs/superpowers/specs/2026-12-26-aspect-identity-migration-design.md`。
- 不修改 Snowflake、BRA1/BRA2/BRFG、消息 ID、schema hash 或线上 epoch 规则。
- API 只支持同 Store、非零 id、owner 显式调用；target 同槽必须严格下一代，不同槽必须 unused。
- 所有失败在修改前返回且状态原子不变；成功提交路径无分配/I/O/回调。
- 成功不搬值、active mask、revision 或 record epoch/hash；target 从 fresh epoch 1 baseline 开始。
- 旧 source 包/gen1 永远 STALE；新包在 cutover 前也必须 STALE，不自动恢复。
- 不实现自动、多连接编排、跨 World、core_app 自动替换或共享 live World。
- 严格 TDD；变异只用于测试敏感性并精确恢复；全量 `TMPDIR=/dev/shm`，显式 fuzz 含 `fuzz_editor_remote`。

### Task 1: Store 原子跨 handle API

**Files:**
- Modify: `engine/src/network/break_online_aspect.h:53-66`
- Modify: `engine/src/network/break_online_aspect.c:332-445`
- Test: `engine/tests/test_break_online_aspect.c`
- Test: `engine/tests/test_public_api_cpp20.cpp`

**Interface:**
```c
BreakRuntimeError break_aspect_object_migrate_identity(
    BreakAspectStore *store, BreakOnlineHandle source,
    BreakOnlineHandle target, u64 identity);
```

- [ ] **Step 1: 添加成功/失败 RED**

直接 identity Store 测试：
1. source 绑定 id、设置 health 并应用 epoch 1；同槽 target=gen2 调用成功，source 查询 0/STALE，target id 正反映射，值/active/revision/record epoch 清零；target 设置新值后 epoch 1 BRA2 可编码/应用，旧 gen1 包 STALE。
2. 不同槽 unused target 成功，source 槽退休，target 同 id fresh baseline。
3. 错误矩阵逐项：非 owner/disabled、零 id、非法/相同 handle、source stale/未绑定/id 不符、不同槽 used target（含空 placeholder）、target 旧代、同槽非下一代、gen max、防御性 id 冲突。每项断言失败前后身份、值、active、revision、record epoch 不变。

先构建取得缺 API 编译 RED，不加 stub。

- [ ] **Step 2: 实现预校验和无失败提交**

在 Store 内新增私有提交 helper：memset 目标 AspectObject、写 used/generation/identity、清目标值存储、保持 schema_locked=true。

预校验使用 source 指针和原始 target 槽：
- 同槽要求 `target.generation==retire_generation(source.generation)`；source gen max 返回 OVERLOAD。
- 不同槽要求 target `used=false` 且 target generation 不低于槽退休 generation。
- source 必须 live 且 id 匹配；`find_live_identity` 若非 source 则防御性 REJECTED。

提交时同槽直接写 target；不同槽先按 destroy 规则写 source（used=false、退休 generation、active/revision=0），再写 target。所有可能失败分支必须位于任何写入之前。

- [ ] **Step 3: GREEN、C++20 和默认回归**

运行 direct/public-api；确认 BRA1 golden、绑定冲突、gen2 旧测试全过。提交：
```bash
git add engine/src/network/break_online_aspect.h \
  engine/src/network/break_online_aspect.c \
  engine/tests/test_break_online_aspect.c engine/tests/test_public_api_cpp20.cpp
git commit -m "feat: migrate aspect identities between handles"
```

### Task 2: AOI 退休 + 显式 cutover 组合

**Files:**
- Test: `engine/tests/test_break_online_aspect_replication.c`
- Modify: `engine/src/network/break_online_aspect.c`（仅测试揭示缺陷时）

- [ ] **Step 1: 同槽 gen2 直接组合**

旧 Real 绑定 id 并 baseline 到 remote；retire 并发送 DESTROY，本地完成；authority register 新 Real（同槽 gen2）、绑定同 id、写新值。先发送一次新 baseline 而不 cutover，remote apply 必须 STALE，不得自动 adopt。新 fixture/连接重跑干净主验收：在发送前显式 migrate，再发送并 apply，同 id 反查 gen2、新值正确、旧 gen1 baseline/dirty/DESTROY 重放均 STALE。

主验收不把“先拒绝后手工补发”当自动恢复；拒绝顺序单独作为负例。

- [ ] **Step 2: 不同槽 replacement**

用另一个已占用槽防止 source 槽成为首个空闲位置，使替代 Real 落在不同 index；重复显式 cutover，验证 source/target index 不同、id 不变、fresh epoch 1、旧槽 STALE。

- [ ] **Step 3: 敏感性与回归**

若新组合在现有实现上立即 GREEN，临时让 migrate 不退休 source 或不重置 target epoch，取得区分性 RED，精确恢复后 GREEN。不得提交变异。提交测试和必要修复。

### Task 3: 真实 Session gen2 身份切换

**Files:**
- Test: `engine/tests/test_break_online_aspect_session.c`
- Test: `engine/tests/test_break_online_aspect_session_link.c`（运行）

- [ ] **Step 1: 真实 AUTH/BRFG/TCP 主路径**

复用现有退休 fixture：旧 BRA2 baseline drain 后 id/value 可读；retire DESTROY 到达但 drain 前不变，drain 后 active=0、本地退休完成。authority 注册同槽 gen2、绑定同 id、设置新值；remote owner 显式 migrate 后再让 authority AOI enter 发新 baseline。

网络到达但 drain 前 target epoch/值不变，drain 后同 id 反查 gen2、新值和 active 可读，target record epoch=1。旧 gen1 包仍 STALE，后续 sync 无重复。

- [ ] **Step 2: 计数和负例**

精确检查 baseline/DESTROY/baseline 三种发送与 applied/drained/rejected 计数；completion 只来自真实 socket。另以未 migrate 的独立 fixture 证明 gen2 baseline 被拒，不能用主路径后续成功掩盖该负例。

- [ ] **Step 3: focused 与提交**

运行 direct/replication/session/link/public-api 5/5。若生产无需变更，用临时变异证明真实测试敏感并恢复。提交真实测试和必要修复。

### Task 4: 文档、独立审查与最终门禁

**Files:**
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

- [ ] **Step 1: 台账 RED/GREEN 与文档**

新增“Aspect 显式跨 handle 身份切换”交付行，实际 API 实现 commit 为锚点。开放行从“跨 World/跨 handle 迁移与共享 live World”收窄为“自动/跨 World 迁移与共享 live World”；交付行由 69 增至 70，开放行数量不变。先让树合同 RED，再同步 0 findings。

明确 fresh baseline、不搬值/epoch、目标槽规则、先 cutover 后发送、单连接显式编排和多连接/跨 World 非目标。

- [ ] **Step 2: 独立审查**

逐任务和 whole-branch 检查错误原子性、同槽/异槽 generation、id 冲突、旧包、fresh epoch、先拒绝负例、真实 socket 顺序和文档收窄。Critical/Important 先 RED/GREEN 修复并复审；延期 Minor 必须终审 triage。

- [ ] **Step 3: Sanitizer 和完整门禁**

Clang ASan+UBSan+LSan focused 5/5；纯库 TSan direct/replication 2/2。构建默认全部目标和 30 个显式 fuzz target，运行未过滤 OpenGL/fuzz CTest、fuzz label、七项合同、两个台账半边和 diff check。无新增 CTest，注册数保持当前实际值。

- [ ] **Step 4: 最终 HEAD、推送与收据**

最终提交后 compat/config 归档 HEAD。全部门禁和审查通过后普通 fast-forward 推送，核对远端 SHA 和实际 CI/Windows/Proton/QUIC/Snowflake；取消/依赖 unavailable/NOT RUN 分开记录。跨 World、自动迁移、共享 live World、QNX、`#326` 和完整 parity 继续开放，长期 goal 不 complete。
