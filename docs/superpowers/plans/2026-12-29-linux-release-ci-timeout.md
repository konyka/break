# Linux Release CI 时限修正实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 Linux Release 的完整 headless 测试在 checkout 和构建存在正常波动时仍能完成，不再被 20 分钟作业上限提前取消。

**Architecture:** 仅提高 `lane-headless-linux-clang` 的作业时间预算，构建命令、测试选择、失败重试、证据收据和上传流程保持原样。以既有本地合同检查和新工作流的实际完成结果共同验收。

**Tech Stack:** GitHub Actions YAML、CTest、CMake 合同脚本、GitHub CLI。

## Global Constraints

- 遵循 `docs/superpowers/specs/2026-12-29-linux-release-ci-timeout-design.md`。
- `lane-headless-linux-clang` 的目标值为 `timeout-minutes: 30`。
- 不修改测试命令、排除标签、测试阈值、失败重试、证据收据或上传步骤。
- 不新增依赖，不创建空提交；用户已明确要求在当前 `master` 上修正并推送。
- 新工作流未实际完成前，不宣称时限修正已通过端到端验收。

---

### Task 1: 调整 Linux Release 作业时间预算

**Files:**
- Modify: `.github/workflows/ci.yml:46`
- Reference: `docs/superpowers/specs/2026-12-29-linux-release-ci-timeout-design.md`

**Interfaces:**
- Consumes: 现有 `lane-headless-linux-clang` 作业定义及 `test_ci_execution_semantics`、`test_status_ledger` 两个 CTest 合同。
- Produces: 同一作业的 30 分钟时间预算；其它 YAML 内容保持原样。

- [ ] **Step 1: 保留取消作业的基线证据**

Run:

```bash
gh api repos/konyka/break/actions/jobs/162282490759 --jq '{started_at,completed_at,conclusion,steps:[.steps[]|{name,conclusion,started_at,completed_at}]}'
gh run view 52296203876 --json jobs --jq '.jobs[]|select(.name|contains("Linux + Clang/LLD"))|{databaseId,conclusion,startedAt,completedAt}'
```

Expected: 被取消作业恰好约 20 分钟；此前同产品源码作业约 9 分 49 秒成功。CTest 原始日志在取消前已到 540/568，未显示断言失败。

- [ ] **Step 2: 只修改作业时限**

将 `.github/workflows/ci.yml` 中 `lane-headless-linux-clang` 的配置改为：

```yaml
    timeout-minutes: 30
```

该作业其它字段，包括容器、Configure、Build、Test、失败重跑和证据收据，不做修改。

- [ ] **Step 3: 验证既有合同**

Run:

```bash
git diff --check
ctest --test-dir build-vk --output-on-failure -R '^(test_ci_execution_semantics|test_status_ledger)$'
```

Expected: 两项合同通过，diff 检查无错误；配置差异仅为 `timeout-minutes: 20` 改为 `timeout-minutes: 30`。

- [ ] **Step 4: 提交配置修正**

Run:

```bash
git add -- .github/workflows/ci.yml
git diff --cached --check
git commit -m "ci: allow time for Linux Release validation"
```

### Task 2: 记录根因并以真实 CI 验收

**Files:**
- Modify: `docs/testing/cross_platform_matrix.md`
- Modify: `docs/superpowers/plans/2026-12-29-linux-release-ci-timeout.md`

**Interfaces:**
- Consumes: Task 1 的配置提交，以及新触发的 GitHub Actions 工作流。
- Produces: 可追溯的取消根因、时限修正和实际 CI 结果。

- [ ] **Step 1: 推送并监视新工作流**

Run:

```bash
git fetch --all --tags --prune
git status --short --branch
git push origin master
RUN_ID=$(gh run list --workflow ci.yml --branch master --limit 1 --json databaseId --jq '.[0].databaseId')
gh run watch "$RUN_ID" --interval 30 --exit-status
```

Expected: 普通推送成功。监视期间逐项检查 `lane-headless-linux-clang` 的 Configure、Build、完整 headless CTest 和收据上传，不能把 UNAVAILABLE 收据当作通过。另检查 Windows D3D12 与 Proton 工作流；其它平台问题单独归因。

- [ ] **Step 2: 更新验证文档**

在 `docs/testing/cross_platform_matrix.md` 追加本次取消根因和实际结果，包含：作业 `162282490759` 的 20 分钟取消、checkout 约 8 分 27 秒、此前成功作业约 9 分 49 秒、20→30 分钟配置修正，以及新工作流的 run ID 和各阶段实际结果。不要预写成功计数或时间。

同步勾选本计划已实际完成的步骤；只写已执行证据。

- [ ] **Step 3: 最终检查并提交文档**

Run:

```bash
git diff --check
git status --short --branch
ctest --test-dir build-vk --output-on-failure -R '^test_status_ledger$'
```

Expected: 文档合同通过，没有临时日志或构建输出进入提交。提交实际文档差异并普通推送，最后确认本地与远端 `master` 一致。
