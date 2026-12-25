# 生产双端 Aspect BRA2 身份回路实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在现有生产服务端/生产 remote/独立开火端三进程拓扑上增加独立 BRA2 身份验收，同时保留全部生产 BRA1 回归。

**Architecture:** 仅参数化共享 CMake driver 和两个既有 launcher；生产开关、BRA2 编解码和 Session 路径已经交付。新 CTest 复用全部战斗/Aspect 断言并增加实际学习 id 1/2 的统计检查。

**Tech Stack:** CMake/CTest、现有 core_app/Snowflake TLS/AUTH/BRFG/BRA2、Clang ASan+UBSan+LSan。

## Global Constraints

- 工作树 `.worktrees/aspect-identity-production-loop`，构建 `build-aspect-identity-production-loop`，基线 `3d54bc2b`。
- Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不得修改其产品源码。
- 不修改生产 C/C++、协议、消息 ID、BRCE、AOI 或 epoch。
- 默认四项生产场景保持 BRA1 和身份 0/0；新场景独立 opt-in 并学习 1/2。
- TDD：先取得新场景行为 RED，再接 launcher；不得删改既有断言来取得 GREEN。
- 全量使用 `TMPDIR=/dev/shm`，显式 fuzz 包含 `fuzz_editor_remote`。

### Task 1: 三进程 driver 与独立 CTest

**Files:**
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/tests/test_core_app_remote_server_launch.cmake`
- Modify: `engine/CMakeLists.txt:7176-7227`

- [ ] **Step 1: 添加身份断言和新注册，保留 launcher 未接线以取得 RED**

在 driver 顶部增加：

```cmake
if(NOT DEFINED ASPECT_IDENTITY)
    set(ASPECT_IDENTITY 0)
endif()
```

在现有 final stats 检查后增加完整 stats 行检查：

```cmake
if(ASPECT_IDENTITY)
    set(expected_aspect_identities "aspect_source_identity=1 aspect_target_identity=2")
else()
    set(expected_aspect_identities "aspect_source_identity=0 aspect_target_identity=0")
endif()
string(REGEX MATCH "event=network_client_stats[^\n]*${expected_aspect_identities}"
    aspect_identity_stats "${production_trace}")
if("${aspect_identity_stats}" STREQUAL "")
    message(FATAL_ERROR "incorrect production Aspect identities: ${expected_aspect_identities}\n${production_trace}")
endif()
```

新增 `test_core_app_network_remote_projectile_production_aspect_identity`，参数与原 default 相同，但增加 `-DASPECT_IDENTITY=1`、独立 work directory 和 `aspect` label。重新 configure 后运行新 CTest。

Expected RED: launcher 尚未传开关，实际生产 BRA1 身份为 0/0，身份断言失败；不得通过删除该断言处理。

- [ ] **Step 2: 最小接通 launcher**

服务端 launcher 在 execute_process 前构造：

```cmake
set(aspect_identity_args "")
if(ASPECT_IDENTITY)
    set(aspect_identity_args --aspect-identity)
endif()
```

在现有 `--aspect-replication` 后展开 `${aspect_identity_args}`。共享 driver 向两个 launcher 分别传：

```cmake
-DASPECT_IDENTITY=${ASPECT_IDENTITY}
-DCLIENT_ASPECT_IDENTITY=${ASPECT_IDENTITY}
```

其中第一个给 server launch，第二个给 remote launch。无需修改 `test_core_app_remote_launch.cmake`，它已支持 `CLIENT_ASPECT_IDENTITY`。

- [ ] **Step 3: GREEN、默认回归和敏感性**

Run:
```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-identity-production-loop \
  --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_aspect_identity)$'
```
Expected: 2/2 PASS；default id 0/0，identity id 1/2，applied=acks、Aspect applied=drained 和最终 convergence 全保留。

临时只把共享 driver 的 `CLIENT_ASPECT_IDENTITY` 改为 `OFF`，服务端仍发 BRA2；新场景必须因生产 remote 拒绝而 RED。恢复精确文本后再次 2/2 GREEN，不提交变异。

- [ ] **Step 4: 提交**

```bash
git add engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/tests/test_core_app_remote_server_launch.cmake engine/CMakeLists.txt
git commit -m "test: verify aspect identities between production endpoints"
```

### Task 2: CI 与文档

**Files:**
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`

- [ ] **Step 1: CI RED/GREEN**

先把语义合同的新名称和计数改为 80，运行应 RED；再把新 CTest 加入 workflow 同一 Snowflake 正则，并把注册/执行断言 79→80。运行语义合同和从 workflow 提取的完整正则 `ctest -N`，要求 1/1 PASS、Total Tests: 80、名称无重复。

- [ ] **Step 2: 文档修正与提交**

明确原四项已经是生产双端 BRA1 Aspect 证据，新项补的是同拓扑 BRA2 身份证据。记录实际 RED/GREEN、id 1/2、默认 0/0、战斗/收敛不变和 NOT RUN 边界。不得把独立开火端称为第三个生产客户端，不新增台账产品交付行。

```bash
git add .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake \
  docs/design/online_session_network.md docs/design/core_app_integration.md \
  docs/cross_engine/missing_capabilities.md \
  docs/cross_engine/cryengine_parity_status.md docs/Implementation_Status.md
git commit -m "docs: record production aspect identity loopback"
```

### Task 3: 独立审查与最终门禁

- [ ] **Step 1: 独立 scoped review**

检查两种模式参数传递、默认兼容、身份确实来自线上、敏感性 RED 是否恢复、CI 注册/执行一致和文档拓扑表述。无开放 Critical/Important 后继续。

- [ ] **Step 2: focused sanitizer**

用 Clang、OpenGL、固定 Snowflake 配置 ASan+UBSan，构建 core_app/test client，并在 `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1` 下运行新项、原 default 和 `test_core_app_network_remote_combat_aspect_identity`，要求 3/3 PASS、无诊断。

- [ ] **Step 3: 完整普通门禁**

构建默认全部目标和 30 个显式 fuzz target，运行未过滤 OpenGL/fuzz CTest。若只新增本项，注册数为 **731 = 727 PASS + 4 个既有条件 SKIP**，0 FAIL、0 Not Run；fuzz label 37/37。数量不同按实际差集解释。

- [ ] **Step 4: 最终合同、推送和收据**

运行七项合同、两个台账半边和 `git diff --check`。提交后 compat/config 必须归档最终 HEAD。独立审查和全部门禁通过后，fetch 检查上游，只普通 fast-forward 推送并核对 `git ls-remote`。追加实际 CI/Windows/Proton/QUIC/Snowflake 收据，取消、依赖 unavailable 和 NOT RUN 分开记录；纯收据提交不循环预写自身工作流。

保留动态迁移、共享 live World、跨机、QNX、`#326` 和完整 CryENGINE parity；长期 goal 不 complete。
