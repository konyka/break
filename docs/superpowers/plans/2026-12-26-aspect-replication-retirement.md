# Aspect AOI Real 两阶段退休实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 Aspect AOI 调度器交付显式、可重试的 Real 退休 API，在所有相关连接收尾后才退休本地 generation，为后续跨 handle 身份迁移建立安全生命周期基础。

**Architecture:** Real 增加 retiring 状态；retire 先移出空间索引并武装每连接 DESTROY，现有 sync/pending-leave 负责发送和重试。完成扫描只在所有可见 Ghost 清理后调用 Store destroy 并清 Real，运行路径不分配内存。

**Tech Stack:** C11、现有 Aspect/AOI/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CMake/CTest、ASan/UBSan/LSan/TSan。

## Global Constraints

- 工作树 `.worktrees/aspect-replication-retirement`，规格 `docs/superpowers/specs/2026-12-26-aspect-replication-retirement-design.md`。
- 不修改 Snowflake、BRA1/BRA2、BRFG、消息 ID、record epoch/hash 或远端 DESTROY 语义。
- 非 owner REJECTED、非法 INVALID、未知/已完成 STALE；pending 中重复 retire 幂等 OK。
- retiring Real 不得从旧 AOI enter/stay 重新 baseline，普通 setter/set_flags 返回 STALE。
- 已见 baseline 的 Ghost 收 DESTROY；未见 baseline 的 Ghost 直接清零。DORMANT pending 必须升级为 DESTROY。
- 预算/发送失败保留 pending；A 连接不得因 B 未完成而重复 DESTROY；disconnect 可促成完成。
- 最终完成才 Store destroy + 清 Real；之后允许 gen2 复用，旧 gen1 不得复活。
- 远端 DESTROY 仍只清 active mask、保留 identity，不自动 adopt gen2。
- 不交付跨 handle/World 自动迁移、core_app 自动退休、共享 live World 或完整 parity。
- 每个实现步骤先 RED 后最小 GREEN；全量 `TMPDIR=/dev/shm`，显式 fuzz 包含 `fuzz_editor_remote`。

### Task 1: Real/Ghost 退休状态与单连接推进

**Files:**
- Modify: `engine/src/network/break_online_aspect_replication.h:29-38`
- Modify: `engine/src/network/break_online_aspect_replication.c:14-110,176-205,239-275,341-357,436-534`
- Test: `engine/tests/test_break_online_aspect_replication.c`
- Test: `engine/tests/test_public_api_cpp20.cpp`

**Interfaces:**
```c
BreakRuntimeError break_aspect_object_retire(
    BreakAspectReplication *replication, BreakOnlineHandle object);
bool break_aspect_object_retirement_pending(
    const BreakAspectReplication *replication, BreakOnlineHandle object);
```

- [ ] **Step 1: 添加 API/行为 RED**

新增直接测试：无连接 retire 立即完成且旧 handle STALE；再次 retire 已完成的 handle 为 STALE；register 复用同 index 得 gen2。再测一个已 baseline 连接：retire 后 pending=true、重复 retire OK、setter STALE、零预算 sync 不发送且 pending 保持，足够预算发送一个 DESTROY，远端 active=0，pending=false，后续 sync 无重复。

编译运行：
```bash
TMPDIR=/dev/shm cmake --build build-aspect-retirement --parallel 3 \
  --target test_break_online_aspect_replication
```
Expected: 缺两个 API 编译 RED，不加空 stub。

- [ ] **Step 2: 实现内部状态与扫描**

Real 增加 `bool retiring`。保留 raw `find_real` 给 retire/query，新增 active wrapper 给 setter/set_flags： retiring 返回 STALE。`find_real_id` 只返回 `used && !retiring`。

实现无分配扫描：
```c
static void finalize_retiring(BreakAspectReplication *r) {
    for (u32 i = 0u; i < r->max_objects; ++i) {
        AspectReal *real = &r->objects[i];
        bool blocked = false;
        if (!real->used || !real->retiring) continue;
        for (u32 c = 0u; c < r->max_connections; ++c) {
            AspectGhost *ghost;
            if (!r->connections[c].used) continue;
            ghost = ghost_at(r, c, i);
            if (ghost->baseline_sent || ghost->pending_leave) {
                blocked = true;
                break;
            }
        }
        if (!blocked) {
            BreakOnlineHandle handle = real->handle;
            if (break_aspect_object_destroy(r->store, handle) == BREAK_RUNTIME_OK)
                memset(real, 0, sizeof(*real));
        }
    }
}
```

Store destroy 对有效 owner/handle 必须成功；若意外失败，保留 Real/retiring，不伪装完成。

- [ ] **Step 3: 实现 retire/query 并接入 sync/disconnect**

retire 用 raw find 区分非法/STALE；已 retiring 幂等 OK。首次先 remove index，失败则 FAILED 且不改 Real。随后标 retiring：可见 Ghost 的 `pending_leave=BREAK_ASPECT_DESTROY`，不可见 Ghost 清零，再扫描完成。query 只对当前 owner 的匹配 retiring Real 返回 true。

在每次 sync 全部成功返回前、disconnect 清 Ghost 后调用扫描。sync 错误路径不扫描。pending-leave 循环继续直接读 used Real；enter/stay/leave 的 `find_real_id` 会跳过 retiring。

- [ ] **Step 4: GREEN 与旧回归**

运行 direct/public-api，新增旧 AOI enter/stay 重用例，确认 retiring 不重新 baseline；未见 baseline 的连接无控制；已有 DORMANT pending 改发 DESTROY。默认既有 direct 测试全部通过。

- [ ] **Step 5: 提交**

```bash
git add engine/src/network/break_online_aspect_replication.h \
  engine/src/network/break_online_aspect_replication.c \
  engine/tests/test_break_online_aspect_replication.c \
  engine/tests/test_public_api_cpp20.cpp
git commit -m "feat: retire aspect replication objects through sync"
```

### Task 2: 多连接、失败和 BRA2 生命周期

**Files:**
- Test: `engine/tests/test_break_online_aspect_replication.c`
- Modify: `engine/src/network/break_online_aspect_replication.c`（仅测试揭示缺口时）

- [ ] **Step 1: 多连接 RED/GREEN**

A/B 都 baseline 后 retire：A sync 成功只清 A，pending=true，A 再 sync 无重复；B `fail_connection` 首次失败，pending=true；B 重试成功后 pending=false。统计各连接 DESTROY 恰一次（测试 sink 的失败后重试若已记录片段，按既有发送语义区分 callback 次数和成功 apply 次数，不伪造 exactly-once）。

- [ ] **Step 2: disconnect 与多 Real**

B pending 时 disconnect 清 Ghost 并最终完成；A 已完成的对端仍保持 active=0。两个 Real 同时 retiring，预算只允许一个时另一个保持 pending，后续预算恢复完成；任何 Real 不得提前 Store destroy。

- [ ] **Step 3: BRA2 边界**

identity Store 下 baseline 学习 id，retire/DESTROY 后远端 active=0 而 identity/find_identity 保持原 handle；本地最终完成后 gen2 可复用槽位，旧 gen1 包返回 STALE。远端不会自动 adopt gen2，测试必须显式拒绝把旧远端身份查询解释成迁移。

- [ ] **Step 4: 提交测试和必要修复**

```bash
git add engine/src/network/break_online_aspect_replication.c \
  engine/tests/test_break_online_aspect_replication.c
git commit -m "test: verify aspect retirement across connections"
```

### Task 3: 真实 Session 验收

**Files:**
- Test: `engine/tests/test_break_online_aspect_session.c`
- Test: `engine/tests/test_break_online_aspect_session_link.c`（只运行）
- Modify: `engine/src/network/break_online_aspect_replication.c`（仅真实回路发现缺陷时）

- [ ] **Step 1: 真实 socket RED/GREEN**

复用现有 AUTH/AOI/BRFG/socket fixture：baseline drain 后远端值/id 可读；retire 后、sync 前 pending=true 且远端不变；sync 后、远端 drain 前仍不变，drain 后 active=0、identity 保留，pending=false。不得直接注入 completion。

- [ ] **Step 2: 双连接与 close**

A 先完成控制，B 尚未 sync 时 pending=true；A 不重复；B close/disconnect 后完成。close/reopen 原有 bridge epoch/high-water 断言保持不变。

- [ ] **Step 3: focused 与提交**

```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-retirement --output-on-failure \
  --no-tests=error -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
```
Expected: 5/5 PASS。提交真实回路测试和必要产品修复。

### Task 4: 文档、独立审查与最终门禁

**Files:**
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

- [ ] **Step 1: 台账与设计同步**

新增“Aspect AOI Real 两阶段退休”交付行，实际实现 commit 为锚点；保留“Aspect 跨 World/跨 handle 迁移与共享 live World”开放行。先让树台账因缺行 RED，再同步到 0 findings。文档明确本地 generation 退休不等于远端 generation/身份迁移。

- [ ] **Step 2: 独立 scoped/whole-branch 审查**

重点检查 stale AOI、pending DORMANT 升级、每连接重复、callback 部分发送、disconnect、最终完成扫描、gen2、BRA2 identity 和文档边界。Critical/Important 必须 RED/GREEN 修复并 scoped 复审。

- [ ] **Step 3: Sanitizer focused**

Clang ASan+UBSan+LSan 跑 direct/replication/session/link/public-api 5/5；GCC TSan 只跑 direct/replication 纯库 2/2，不冒充全进程 socket TSan。

- [ ] **Step 4: 完整构建、CTest、fuzz 和合同**

构建默认全部目标与 30 个显式 fuzz target，未过滤 OpenGL/fuzz CTest 和 fuzz label 全跑；注册总数保持当前实际值（本切片不新增 CTest），0 FAIL、0 Not Run。运行七项合同、两个台账半边和 `git diff --check`。最终提交后 compat/config 必须归档最终 HEAD。

- [ ] **Step 5: 普通推送与收据**

独立审查和全部门禁通过后 fetch 检查上游，只普通 fast-forward 推送并核对远端 SHA。追加实际 CI/Windows/Proton/QUIC/Snowflake 收据；取消、依赖 unavailable、NOT RUN 分开。长期跨 handle/World 迁移、共享 live World、QNX、`#326` 和完整 parity 继续开放，goal 不 complete。
