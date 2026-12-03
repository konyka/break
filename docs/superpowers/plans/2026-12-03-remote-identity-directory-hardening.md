# Remote Identity Directory Hardening Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 清除远程身份目录最终评审留下的非阻断但真实的协议、诊断和测试缺口，同时保持已经交付的默认兼容与持久化语义。

**Architecture:** 沿用现有 wire/cache/Remote/client/core_app 分层，不增加公共服务或依赖。每项先在当前实现上取得 RED，再做最小 GREEN 和定向变异；独立评审后才进入全量矩阵和直接推送。

**Tech Stack:** C11、CMake/CTest、OpenSSL、现有 Snowflake pinned reactor、Python 3 场景、仓库 TEST/ASSERT_* 宏。

## Global Constraints

- 基线为 `origin/master` 的 `0a74d97569da499ea86dbe0eecddfa6a04fed8ed`；使用现有隔离工作区和 `build-aoi-net`/`build-aoi-asan`/`build-aoi-tsan`，并行度 `-j2`。
- 不修改 Snowflake 外部检出，不新增依赖，不改变旧默认 registry、默认关闭、本地目录、设备 TLS+AUTH v2 或已批准的四消息字节布局。
- 所有行为先 RED 后 GREEN；测试 seam 只存在于既有测试编译域。每个任务做独立规格与质量评审。
- 持久性未知不得返回成功，pending 不得进入 RESOLVE/SNAPSHOT，first-commit-wins、epoch、revision、base+overlay 和 session 隔离不变。
- 新代码遵循 C11、现有命名和 Google 风格；文档只按日期追加中文记录，不覆盖历史。
- 用户确认当前没有可用的两台实体主机。不再执行 SSH 重试；物理跨机器和原生 macOS/Windows 验证保持 NOT RUN，不作为本地任务的虚假通过项。
- 服务发现、多副本、活跃租约/fencing、历史回收、跨实例状态交接、客户端物理预测和 Windows 强持久化服务端仍是独立后续项目，不在本计划扩张实现。
- 完成所有本地任务后同步远端、处理冲突、验证并直接 `git push origin HEAD:master`；不创建 PR、不强推、不使用旧 CI 收据代替新提交结果。

---

### Task 1: FULL 零 epoch 与 SNAPSHOT 状态准入

**Files:**
- Modify: `engine/src/network/break_identity_directory_wire.c:71-95`
- Modify: `engine/src/network/break_identity_directory_cache.c:197-223`
- Modify: `engine/tests/test_break_identity_directory_wire.c`
- Modify: `engine/tests/test_break_identity_directory_cache.c`
- Modify: `engine/tests/test_core_app_identity_remote.c`

**Interfaces:**
- Consumes: `break_identity_directory_{encode,decode}_snapshot_result`、`break_identity_directory_cache_apply_snapshot`、既有 Remote snapshot 事件注入。
- Produces: 所有 SNAPSHOT 响应必须具有非零 epoch；`RETRY_LATER` 仍是唯一可重试的非 OK/UNCHANGED 状态，语义 INVALID 与不可能的 CAPACITY_FULL 进入明确冲突终止。

- [ ] **Step 1: 写零 epoch 和异常状态的失败测试**

新增 `snapshot_result_rejects_zero_epoch`：构造 `count=0/revision=0`、全零 epoch、合法空快照 hash，要求 encode 和 decode 都拒绝；将仅 epoch 改为非零后必须接受。直接 cache 入口也要求零 epoch FULL 返回 `BREAK_IDENTITY_DIRECTORY_CACHE_INVALID` 且整个 cache 逐字节不变。

新增 `snapshot_only_retry_later_is_transient`：对具有非零 epoch、count 0 的 `INVALID` 和 `CAPACITY_FULL`，直接 cache 分别返回 INVALID/CONFLICT 且不修改内存；Remote 收到当前 generation/correlation 的这两类响应后进入 content conflict、无 in-flight、不再排队 SNAPSHOT。`RETRY_LATER` 则保持缓存、允许退避重试且不得进入 content conflict。

```c
BreakIdentityDirectorySnapshotResult result;
memset(&result, 0, sizeof(result));
result.status = BREAK_IDENTITY_DIRECTORY_OK;
ASSERT_TRUE(break_identity_directory_compute_hash(
    &result.snapshot.epoch, 0u, NULL, 0u, &result.snapshot.hash));
ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
    &result, encoded, sizeof(encoded), &encoded_size));
result.snapshot.epoch.bytes[0] = 1u;
ASSERT_TRUE(break_identity_directory_compute_hash(
    &result.snapshot.epoch, 0u, NULL, 0u, &result.snapshot.hash));
ASSERT_TRUE(break_identity_directory_encode_snapshot_result(
    &result, encoded, sizeof(encoded), &encoded_size));
```

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_break_identity_directory_wire test_break_identity_directory_cache test_core_app_identity_remote && ./build-aoi-net/test_break_identity_directory_wire && ./build-aoi-net/test_break_identity_directory_cache && ./build-aoi-net/test_core_app_identity_remote`
Expected: 零 epoch 和异常状态用例因当前接受/无限重试而失败；不得用编译失败代替行为 RED。

- [ ] **Step 3: 最小实现**

在 `valid_snapshot_result` 的任何状态分支之前拒绝全零 epoch；保留初始 SNAPSHOT **请求**的全零身份例外。cache 用显式状态分支返回：

```c
if (status == BREAK_IDENTITY_DIRECTORY_INVALID)
    return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
if (status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL)
    return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
if (status == BREAK_IDENTITY_DIRECTORY_RETRY_LATER)
    return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
```

随后保留现有 UNCHANGED 完整条件。Remote 继续把 CACHE_INVALID/CACHE_CONFLICT 汇入现有 content-conflict 终止，只让 RETRY_LATER 走现有退避。

- [ ] **Step 4: GREEN、回归、提交与变异**

Run: Step 2 的三个可执行文件，以及 `ctest --test-dir build-aoi-net --output-on-failure -R '^(test_break_identity_directory_wire|test_break_identity_directory_cache|test_core_app_identity_remote|test_break_identity_directory_client|test_core_app_net_transport)$' -j2`。
Expected: 全部通过。分别去掉零 epoch 检查和把 INVALID 恢复为可重试，新增测试必须失败。恢复只从 HEAD 还原故意变异文件。
Commit: `network: reject invalid identity snapshot state`

### Task 2: TLS read 分类与显式 port 0

**Files:**
- Modify: `engine/src/network/break_identity_directory_client.c:537-557`
- Modify: `engine/src/network/break_identity_directory_client.h:86-117`
- Modify: `engine/src/network/break_identity_directory_client.c` 的既有 BREAK_NET_TESTING 区域
- Modify: `engine/tests/test_break_identity_directory_client.c`
- Modify: `engine/apps/core_app/main.c:410-417`
- Modify: `engine/tests/test_core_app_target_contract.cmake:417-429`

**Interfaces:**
- Consumes: `SSL_read`/`SSL_get_error`、`BreakIdentityDirectoryClientStats.tls_failures`、既有 test-only 状态观察。
- Produces: `SSL_ERROR_SSL` 映射 `BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED`；显式 `--identity-directory-port 0` 无论是否携带其他远程字段都立即以 usage 2 拒绝。

- [ ] **Step 1: 写分类与单独 port 0 的 RED**

新增 `client_tls_record_read_failure_is_tls_fault`：真实 mTLS READY 后，通过仅在 BREAK_NET_TESTING 中存在的 read-error 注入，让一次实际 `SSL_read <= 0` 的 `SSL_get_error` 结果确定为 `SSL_ERROR_SSL`。要求返回/事件为 TLS_FAILED、`tls_failures` 恰增 1，connect/protocol/timeout/clock 不增。另保留 `SSL_ERROR_SYSCALL && result == 0` 的 DISCONNECTED 分类。

在 target contract 增加：

```cmake
expect_exit(remote_port_zero_alone 2 --identity-directory-port 0)
expect_last_error(remote_port_zero_alone "--identity-directory-port requires 1..65535")
```

Run: `cmake --build build-aoi-net -j2 --target test_break_identity_directory_client core_app && ./build-aoi-net/test_break_identity_directory_client && ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_target_contract$'`
Expected: read 用例观察到 CONNECT_FAILED/零 TLS 计数；单独 port 0 被当前远程检测遗漏。

- [ ] **Step 2: 最小实现**

把 read 非 WANT、非干净 EOF 分支中的结果明确分流，socket 错误仍保持原分类：

```c
if (error == SSL_ERROR_SSL)
    return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED);
```

测试注入只在 `#ifdef BREAK_NET_TESTING` 内覆盖错误观察点，不改变正式 BIO/SSL_read 字节路径。port 解析改为 `port == 0u || port > 65535u` 即拒绝，不新增隐藏的状态变量。

- [ ] **Step 3: GREEN、提交与变异**

Run: `./build-aoi-net/test_break_identity_directory_client && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_core_app_target_contract|test_core_app_net_transport|test_core_app_identity_remote)$' -j2`。
Expected: 全部通过，正式 `libbreak_net.a` 不含新 read-error 测试符号。分别把 SSL_ERROR_SSL 改回 CONNECT_FAILED、删除 port==0，两个用例必须判红。
Commit: `core_app: correct directory fault and port validation`

### Task 3: Registry 防御回退与关键测试债务

**Files:**
- Modify: `engine/src/network/break_net_adapter.c:210-215` 及 BREAK_NET_TESTING 区域
- Modify: `engine/src/network/break_net_adapter.h:199-285`
- Modify: `engine/tests/test_break_net_registry.c`
- Modify: `engine/tests/test_break_identity_directory_client.c`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/fuzz_break_identity_directory_cache.c`

**Interfaces:**
- Consumes: `break_net_message_registry_default`、现有 BREAK_NET_TESTING、真实 CA/cert fixture、Remote/core 测试观察入口。
- Produces: NULL reactor 的防御选择回退默认 registry；错误 server-CA 单变量负例；异步关闭未完成时禁止迁移；默认关闭 schema/trace 显式兼容断言；core 侧 terminal/conflict/OVERLOAD 分支；非空 base 和同键改偏好的 cache fuzz。

- [ ] **Step 1: 逐项取得 RED**

新增 `null_reactor_registry_selection_uses_default`：通过只在 break_net_test 编译的选择器观察入口，以 NULL 调用并要求结果等于 `break_net_message_registry_default()`；旧实现的空指针崩溃即为该缺陷 RED，ASan 再给出明确栈。

把 wrong-CA 负例改为只替换 `ca_file`，client cert/key 仍使用服务端信任的 client.pem/client.key；错误客户端证书保持独立用例。加强异步关闭迁移：在 target 的 World transition/admission 尚未释放时先 pump 多个 tick 并断言源槽不变，再释放并等待迁移。默认关闭测试显式比较既有消息 registry/schema 与完整预期 trace 序列，而非只检查一个 listening 事件。

在 core 接线测试分别注入 CAPACITY_FULL、CONTENT_CONFLICT 和临时 OVERLOAD，要求终态清 pending 且不重复请求、临时 OVERLOAD 保持 pending，诊断计数准确。cache fuzz 在非空 base 后交错合法新键 RESOLVE，并加入同 epoch 已确认键的 changed-preference 变异；后者必须拒绝且 cache 逐字节不变。

Run: `cmake --build build-aoi-net -j2 --target test_break_net_registry test_break_identity_directory_client test_core_app_net_transport fuzz_break_identity_directory_cache && ./build-aoi-net/test_break_net_registry && ./build-aoi-net/test_break_identity_directory_client && ./build-aoi-net/test_core_app_net_transport && ./build-aoi-net/fuzz_break_identity_directory_cache --seed 97 --iterations 20000`
Expected: 每个新增 oracle 在未修实现上失败；旧 registry 崩溃路径由测试进程失败证明，不把它写成普通断言失败。

- [ ] **Step 2: 最小实现与夹具修正**

registry 唯一生产修正是：

```c
return reactor != NULL && reactor->registry != NULL
           ? reactor->registry : break_net_message_registry_default();
```

选择器观察入口和任何故障入口仅存在于测试库。其他改动优先修正测试隔离、时序和独立 fuzz 模型；只有真实生产缺陷被 RED 证明时才修改对应生产分支，不通过放宽断言取得绿色。

- [ ] **Step 3: GREEN、回归、提交与变异**

Run: Step 1 全部命令，再加 `ctest --test-dir build-aoi-net --output-on-failure -R '^(test_break_net_adapter|test_break_session|test_core_app_identity_remote|test_core_app_network_identity_directory_(remote|recovery|concurrent))$' -j2`。
Expected: 全部通过。分别恢复 registry NULL 解引用、core 临时 OVERLOAD 清 pending，并让 fuzz 跳过同键 changed-preference 变异，目标测试/fuzz 必须判红；旧 registry 行为若使进程崩溃，记录实际信号/ASan 结果。wrong-CA 是夹具隔离修正，不虚构“恢复双变量后测试必须失败”的变异门。
Commit: `test: close identity directory review debt`

### Task 4: 独立终审、全量矩阵、文档与交付

**Files:**
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/security_threat_model.md`
- Modify: `docs/testing/cross_platform_matrix.md`
- Modify: `docs/superpowers/specs/2026-12-02-remote-identity-directory-design.md`（只追加实现记录）

**Interfaces:**
- Consumes: Tasks 1–3 的提交、RED/GREEN、变异与独立评审。
- Produces: 可直接推送的后续硬化提交及新提交 CI 收据。

- [ ] **Step 1: 全分支独立评审**

评审范围从 `0a74d97569da499ea86dbe0eecddfa6a04fed8ed` 到当前 HEAD，并同时核对旧终审的 deferred-minor triage。任何 Critical/Important 先写 RED 修复并范围复审；不得用解释掩盖真实缺陷。

- [ ] **Step 2: 普通、ASan+UBSan、TSan 和 fuzz**

Run:

```bash
cmake --build build-aoi-net -j2
ctest --test-dir build-aoi-net --output-on-failure -R 'identity_directory|test_break_net_registry|test_break_net_adapter|test_break_session|test_break_net_tls|test_core_app_net_transport' -j2
ctest --test-dir build-aoi-net --output-on-failure -j2
cmake --build build-aoi-asan -j2
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ctest --test-dir build-aoi-asan --output-on-failure -R 'identity_directory|test_break_net_registry|test_break_net_adapter|test_break_session|test_core_app_net_transport' -j2
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/fuzz_break_identity_directory_wire --seed 97 --iterations 20000
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/fuzz_break_identity_directory_cache --seed 97 --iterations 20000
cmake --build build-aoi-tsan -j2
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-aoi-tsan --output-on-failure -R '^(test_break_net_registry|test_break_net_adapter|test_break_session|test_break_identity_directory_wire|test_core_app_identity_directory_store|test_core_app_identity_directory_server|test_break_identity_directory_client|test_break_identity_directory_cache|test_core_app_identity_remote|test_core_app_net_transport)$' -j2
```

Expected: 所有实际执行项 0 失败、无 sanitizer 诊断；用 `ctest -N` 记录新注册数。条件 skip、既有 Lua 警告和 Fedora full-process Lua longjmp exit-66 单独记录。

- [ ] **Step 3: 追加文档并提交**

追加实际接口行为、测试/变异、全部计数和评审结论。明确实体主机当前不存在，不再 SSH 重试，旧 NOT RUN 记录保留；不得把本地 fuzz/CI 配置写成物理跨机结果。
Commit: `docs: record identity directory hardening`

- [ ] **Step 4: 同步、推送与新 CI**

Run: `git diff --check && git fetch origin`。若远端前进，合并双方有效修改并重跑受影响验证。随后 `git push origin HEAD:master`，使用新 HEAD 查询主 CI、windows-d3d12、QUIC 和适用 proton 结果。追加真实收据到 core_app_integration 与 cross_platform_matrix，单独以 `docs: record identity directory hardening ci` 提交并推送；runner 取消、私有依赖 UNAVAILABLE 和代码失败分别记录。
