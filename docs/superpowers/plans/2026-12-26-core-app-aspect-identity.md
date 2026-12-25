# core_app Aspect 持久身份生产启用实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用独立、默认关闭的 `--aspect-identity` 接通 core_app 服务端固定对象 BRA2 发布/入站和正式 remote 身份学习，同时保持默认 BRA1、BRCE、AOI、epoch 与 Snowflake 行为不变。

**Architecture:** 服务端在既有 AOI register/pre-adopt 后绑定 handle 1/2 到 persistent id 1/2；正式 remote 只 pre-adopt，从真实 BRA2 学习身份并附加到只读 state/stats。两条真实验收拓扑分别是生产服务端→独立客户端、canonical peer→生产客户端，不混称双生产端。

**Tech Stack:** C11、CMake/CTest、既有 Aspect/AOI/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、Clang ASan+UBSan+LSan、GCC TSan、Python 状态台账。

## Global Constraints

- 工作树：`.worktrees/core-app-aspect-identity`；普通构建：`build-core-app-aspect-identity`。
- 规格：`docs/superpowers/specs/2026-12-26-core-app-aspect-identity-design.md`；基线 focused **8/8 PASS（24.21 秒）**。
- 不修改 Snowflake 产品源码或 pin，不新增消息 ID，不修改 BRFG/BRWD/BRCE/BRPJ/envelope。
- 默认 `aspect_identity=false`；默认命令和现有 Store 调用继续 BRA1。
- 固定 Aspect id 1/2 不替代 Aspect handle 或 BRCE id `4294967297/4294967298`，不与 World map 自动 join。
- remote 不得预绑定预期 id；专项测试使用非 1/2 id 证明身份来自网络。
- 所有 apply 仍由 owner-thread drain 执行，身份、值和 epoch 原子提交；失败保留 last-good。
- TDD：每个实现步骤先取得实际 RED，再最小 GREEN；不得删除既有 BRA1、战斗、分片或统计断言。
- 全量临时目录使用 `TMPDIR=/dev/shm`；显式 fuzz 构建除 29 个目标外必须包含 `fuzz_editor_remote`。
- QNX 保持暂停，`#326` 未复现、未归因；本切片不关闭长期 CryENGINE parity goal。

## File Structure

- `core_app_net_transport.{h,c}`：服务端配置、Store 创建和固定身份绑定。
- `main.c` 与 `test_core_app_target_contract.cmake`：CLI 帮助、参数解析和依赖检查。
- `test_core_app_net_transport.c`：默认/身份模式的生产 Store、AOI 和 inbound drain 合同。
- `test_core_app_net_client.c` 与 `test_core_app_network.cmake`：真实服务端/独立客户端 BRA1/BRA2 场景。
- `core_app_remote_aspect.{h,c}`、`core_app_remote.{h,c}`：remote 身份学习、state/stats 和配置传递。
- `test_core_app_remote_aspect.c`、`test_core_app_remote_peer.c`、`test_core_app_remote_driver.c`：receiver 单元和 canonical peer/生产客户端验收。
- `engine/CMakeLists.txt`：两条独立真实 CTest 注册。
- `.github/workflows/ci.yml` 与 CI 执行语义合同：Snowflake 精确选择和实际执行覆盖。

---

### Task 1: 服务端配置、固定绑定与 CLI

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.h:38-169`
- Modify: `engine/apps/core_app/core_app_net_transport.c:435-462,1056-1150,4886-4945`
- Modify: `engine/apps/core_app/main.c:85-88,842-854,1057-1085,1099-1135`
- Test: `engine/tests/test_core_app_net_transport.c:321-438,869-1063`
- Test: `engine/tests/test_core_app_target_contract.cmake:120-135,690-790`

**Interfaces:**
- Produces: `CoreAppNetTransportConfig.aspect_identity`（尾部 bool，默认 false）。
- Consumes: `break_aspect_object_bind_identity(store, handle, id)` 和 `break_aspect_object_identity(store, handle)`。
- CLI: 服务端 `--aspect-identity` 要求 `--aspect-replication`；错误文字精确为 `--aspect-identity requires --aspect-replication`。

- [ ] **Step 1: 写服务端 Store/AOI/入站 RED**

在现有 fixture 的完整参数版本尾部增加 `bool aspect_identity`，旧 wrapper 全部传 false；仅新 helper 设置：

```c
fixture->config.aspect_identity = aspect_identity;
```

给 `aspect_queue_packet` 增加尾部 `bool wrong_identity`，旧调用传 false；编码后、分片前执行：

```c
if (wrong_identity) {
    if (packet_size < 28u || memcmp(packet, "BRA2", 4u) != 0) return false;
    packet[20] ^= 1u;
}
```

新增 `aspect_transport_identity_binds_fixed_objects_and_preserves_atomic_inbound`：

```c
ASSERT_TRUE(aspect_fixture_start_identity(&fixture,
    "core_app_aspect_identity.port", true));
ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
for (u32 i = 0u; i < 2u; ++i) {
    ASSERT_EQ(break_aspect_object_identity(view.authoritative, view.objects[i]), i + 1u);
    ASSERT_EQ(break_aspect_object_identity(view.inbound, view.objects[i]), i + 1u);
}
ASSERT_TRUE(aspect_fixture_open(&fixture, 0x5411u));
ASSERT_TRUE(aspect_queue_packet(&fixture, 0x5411u, 1u, 512u, false, true));
aspect_fixture_tick(&fixture);
break_aspect_session_stats(view.session, &stats);
ASSERT_EQ(stats.applied_packets, 0u);
ASSERT_EQ(stats.rejected_packets, 1u);
ASSERT_EQ(break_aspect_object_record_epoch(view.inbound, view.objects[0]), 0u);
ASSERT_TRUE(aspect_queue_packet(&fixture, 0x5411u, 2u, 512u, false, false));
aspect_fixture_tick(&fixture);
break_aspect_session_stats(view.session, &stats);
ASSERT_EQ(stats.applied_packets, 1u);
ASSERT_EQ(stats.rejected_packets, 1u);
ASSERT_EQ(break_aspect_object_record_epoch(view.inbound, view.objects[0]), 1u);
```

沿用现有 sync 测试轮询真实 outbound，身份模式两个对象首片均要求 `memcmp(decoded.data, "BRA2", 4u) == 0`；默认用例仍逐字要求 BRA1，并新增默认身份查询为 0。配置测试先令 `aspect_identity=true`、`aspect_replication=false`，要求 create 返回 NULL，再打开 replication 要求成功。

- [ ] **Step 2: 写 CLI RED 并运行**

在 target contract 增加：

```cmake
expect_exit(aspect_identity_without_aspect 2 ${interest_network} --aspect-identity)
expect_last_error(aspect_identity_without_aspect
    "--aspect-identity requires --aspect-replication")
expect_runtime_failed(aspect_identity_reaches_runtime
    ${interest_network} --aspect-replication --aspect-identity)
if(NOT help_out MATCHES "--aspect-identity")
    record_error("help does not list --aspect-identity: ${help_out}")
endif()
```

Run:
```bash
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3 \
  --target test_core_app_net_transport core_app
```
Expected: 新配置字段或 helper 参数缺失导致编译 RED；不得用空 stub 取得 GREEN。

- [ ] **Step 3: 最小实现服务端配置和绑定**

在两个配置结构尾部增加 `bool aspect_identity`，transport 内部保存副本，并在 create 校验中加入：

```c
(config->aspect_identity && !config->aspect_replication)
```

Store helper 改为接收该 bool：

```c
static bool net_aspect_store_create(BreakAspectStore **out, bool combat,
                                    bool persistent_identity) {
    BreakAspectStoreConfig config = {
        CORE_APP_ASPECT_STORE_OBJECTS, 16u, CORE_APP_ASPECT_PACKET_BYTES,
        persistent_identity};
    /* existing schema registration remains unchanged */
}
```

两个固定对象完成 register/adopt 后，在身份模式绑定：

```c
if (t->aspect_identity &&
    (break_aspect_object_bind_identity(t->aspect_authoritative,
                                       t->aspect_objects[i], i + 1u) != BREAK_RUNTIME_OK ||
     break_aspect_object_bind_identity(t->aspect_inbound,
                                       t->aspect_objects[i], i + 1u) != BREAK_RUNTIME_OK)) {
    return false;
}
```

`main.c` 在 `--aspect-replication` 后解析独立开关，加入 help；服务端校验放在 remote 分支之后：

```c
if (!remote_endpoint && net_config.aspect_identity && !net_config.aspect_replication)
    return cli_error("--aspect-identity requires --aspect-replication");
```

不要把 `aspect_identity` 加进 remote server-only 冲突，也不要从 `world_identity` 推导它。

- [ ] **Step 4: GREEN 与默认回归**

Run:
```bash
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3 \
  --target test_core_app_net_transport core_app && \
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity --output-on-failure \
  --no-tests=error -R '^(test_core_app_net_transport|test_core_app_target_contract)$'
```
Expected: 2/2 PASS；默认 BRA1 outbound 和现有 CLI 负例不回归。

- [ ] **Step 5: 提交**

```bash
git add engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c engine/apps/core_app/main.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_target_contract.cmake
git commit -m "feat: bind core app aspect identities"
```

### Task 2: 生产服务端与独立客户端真实 BRA2 回路

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c:12-14,51-53,1560-1793,8120-8489`
- Modify: `engine/tests/test_core_app_network.cmake:502-520,550-622,842-850,1572-1600`
- Modify: `engine/CMakeLists.txt:7242-7254`

**Interfaces:**
- Consumes: Task 1 的服务端 `--aspect-replication --aspect-identity`。
- Produces: 独立客户端模式 `aspect-identity` 和 CTest `test_core_app_network_aspect_identity`；旧 `aspect` 模式保持 BRA1。

- [ ] **Step 1: 参数化测试客户端并添加身份 RED**

将现有 Store 初始化提取为：

```c
static bool aspect_peer_init_config(AspectPeer *peer, bool combat,
                                    bool persistent_identity);
```

旧 `aspect_peer_init_mode(peer, combat)` 调用它并传 false。`AspectPeer` 增加 `bool persistent_identity`；config 初始化使用：

```c
BreakAspectStoreConfig config = {
    3u, 16u, NET_CLIENT_ASPECT_PACKET_BYTES, persistent_identity};
peer->persistent_identity = persistent_identity;
```

接收仍使用同一个 reassembly/apply，但 magic 检查按模式区分：

```c
const char *magic = peer->persistent_identity ? "BRA2" : "BRA1";
applied = payload && payload_size >= 12u && memcmp(payload, magic, 4u) == 0 &&
          le64(payload + 4u) == peer->schema_hash &&
          break_aspect_apply(peer->store, payload, payload_size) == BREAK_RUNTIME_OK;
```

将原 `scenario_aspect` 提取为 `scenario_aspect_mode(bool persistent_identity)`，旧入口传 false，新入口传 true。身份模式在两个对象应用后额外检查：

```c
for (u32 i = 0u; i < 2u; ++i) {
    BreakOnlineHandle found = {0u, 0u};
    if (break_aspect_object_identity(peer->store, peer->handles[i]) != i + 1u ||
        break_aspect_object_find_identity(peer->store, i + 1u, &found) != BREAK_RUNTIME_OK ||
        found.index != peer->handles[i].index ||
        found.generation != peer->handles[i].generation) return false;
}
```

报告在身份模式使用独立行，默认行保持原字节：

```c
if (persistent_identity) {
    fprintf(g_report,
            "aspect_identity applied=%u values=%d source_identity=%llu target_identity=%llu"
            " valid_fragments=%u duplicates=%u mismatch_fragments=%u\n",
            peer.applied, values_match ? 1 : 0,
            (unsigned long long)break_aspect_object_identity(peer.store, peer.handles[0]),
            (unsigned long long)break_aspect_object_identity(peer.store, peer.handles[1]),
            valid_fragments, duplicates, mismatch_fragments);
} else {
    fprintf(g_report,
            "aspect applied=%u values=%d valid_fragments=%u duplicates=%u"
            " mismatch_fragments=%u\n",
            peer.applied, values_match ? 1 : 0, valid_fragments, duplicates,
            mismatch_fragments);
}
```

身份模式继续原反序、重复、schema mismatch、回传 source 和 clock barrier；由于 source 已从网络绑定 id 1，回传编码自然为 BRA2。

- [ ] **Step 2: 注册新场景并先取得行为 RED**

`test_core_app_network.cmake` 增加独立 mode 映射，不把旧 mode 改名：

```cmake
elseif(MODE STREQUAL "aspect_identity")
    set(client_mode aspect-identity)
```

服务端参数：

```cmake
if(MODE STREQUAL "aspect")
    set(aspect_args --aspect-replication)
elseif(MODE STREQUAL "aspect_identity")
    set(aspect_args --aspect-replication --aspect-identity)
```

将 aspect 统计公共断言覆盖两种 mode；身份模式额外精确匹配完整的 `aspect_identity applied=2 values=1 source_identity=1 target_identity=2 valid_fragments=N duplicates=1 mismatch_fragments=M` 行，并要求 N/M 至少为 2；默认仍匹配原完整 `aspect applied=2 values=1 valid_fragments=N duplicates=1 mismatch_fragments=M` 行。`default-off` 排除列表同时包含两种显式 aspect mode。

在 `engine/CMakeLists.txt` 复制现有 aspect 测试注册，只替换：

```cmake
add_test(NAME test_core_app_network_aspect_identity COMMAND ${CMAKE_COMMAND}
    -DMODE=aspect_identity
    -DCORE_APP=$<TARGET_FILE:core_app>
    -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
    -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
    -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_aspect_identity
    -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
    -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
set_tests_properties(test_core_app_network_aspect_identity PROPERTIES
    LABELS "network;snowflake;core_app;aspect" TIMEOUT 180)
```

先只让新客户端要求 BRA2、服务端 Task 1 绑定暂时移除做一次受控变异，运行新场景必须因身份缺失/格式不匹配 RED；恢复 Task 1 绑定后再 GREEN。记录变异只用于验证测试区分性，不提交。

- [ ] **Step 3: 构建并运行新旧真实回路**

Run:
```bash
TMPDIR=/dev/shm cmake -S engine -B build-core-app-aspect-identity \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin && \
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3 \
  --target core_app test_core_app_net_client && \
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity --output-on-failure \
  --no-tests=error -R '^(test_core_app_network_aspect|test_core_app_network_aspect_identity)$'
```
Expected: 2/2 PASS；旧场景报告仍是 BRA1，新场景 source/target id 为 1/2，服务端 applied=1、rejected=1、drained=2、duplicates=1。

- [ ] **Step 4: 提交**

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt
git commit -m "test: verify core app aspect identity loopback"
```

### Task 3: 正式 remote 身份学习与 BRCE 兼容

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h:18-48,160-201`
- Modify: `engine/apps/core_app/core_app_remote_aspect.h:14-18`
- Modify: `engine/apps/core_app/core_app_remote_aspect.c:15-64,91-181,240-284`
- Modify: `engine/apps/core_app/core_app_remote.c:2150-2195,3774-3780` 及最终 stats trace 输出
- Modify: `engine/apps/core_app/main.c:1057-1061`
- Test: `engine/tests/test_core_app_remote_aspect.c`
- Test: `engine/tests/test_core_app_remote_peer.c:405-533,775-913`
- Test: `engine/tests/test_core_app_remote_driver.c:1128-1350,1860-1900`
- Modify: `engine/tests/test_core_app_remote_launch.cmake:26-59`
- Create: `engine/tests/test_core_app_remote_combat_aspect_identity.cmake`
- Modify: `engine/CMakeLists.txt:6931-6941`

**Interfaces:**
- Produces: `CoreAppRemoteConfig.aspect_identity`、`CoreAppRemoteAspectState.{source_identity,target_identity}`、`CoreAppRemoteStats.{aspect_source_identity,aspect_target_identity}`。
- Signature:
  ```c
  BreakRuntimeError core_app_remote_aspect_open(
      CoreAppRemoteAspectReceiver **out, BreakConnectionKey connection,
      BreakNetEntityId source, BreakNetEntityId target,
      const BreakNetEnvelope *first, bool persistent_identity);
  ```
- Test identities: source `0x1122334455667788`，target `0x2233445566778899`，都不得等于 1/2 或 BRCE handle 数值。

- [ ] **Step 1: 写 receiver 学习与原子性 RED**

将 source fixture 参数化为 identity=false/true；identity=true 时两个 handle 分别绑定上述常量。旧 `test_fixture_init` 和 `test_open_baseline` wrapper 继续传 false，新增 mode helper 才传 true。

新增 direct 用例：

```c
ASSERT_TRUE(test_fixture_init_identity(&fixture));
ASSERT_TRUE(test_open_baseline_identity(&fixture, 93, 0u, 10u, &result));
ASSERT_EQ(result, BREAK_RUNTIME_OK);
ASSERT_TRUE(core_app_remote_aspect_receiver_state(fixture.receiver, &state));
ASSERT_EQ(state.source_identity, 0u);
ASSERT_EQ(state.target_identity, TEST_TARGET_IDENTITY);
ASSERT_EQ(state.target, TEST_TARGET_ID);

/* A real user BASELINE through the same BRFG/drain path learns source id. */
ASSERT_TRUE(test_accept_record(&fixture, fixture.user, BREAK_ASPECT_BASELINE, 1u,
    break_aspect_active_mask(fixture.source, fixture.user), TEST_PACKET_CAPACITY,
    11u, &result, &last_sequence));
ASSERT_EQ(result, BREAK_RUNTIME_OK);
core_app_remote_aspect_write_stats(fixture.receiver, &stats);
ASSERT_EQ(stats.aspect_source_identity, TEST_SOURCE_IDENTITY);
ASSERT_EQ(stats.aspect_target_identity, TEST_TARGET_IDENTITY);
ASSERT_EQ(stats.aspect_target, TEST_TARGET_ID);
```

再编码 target epoch 2，修改 `packet[20] ^= 1u` 后走 `test_packet_fragments`/accept，要求 REJECTED，身份、health 和 epoch 保持 last-good。调用 invalidate 后 health valid=0 而两个 id 保留。用 identity Store 生成的 BRA2 打开 `persistent_identity=false` receiver，要求 INVALID 且输出 receiver 为 NULL。

- [ ] **Step 2: 最小实现 remote config、getter 和 stats**

`remote_aspect_store_create` 接收 bool 并写入 Store config；receiver 增加 `source_handle`，open 只 adopt 不 bind。getter：

```c
*out = receiver->state;
out->source_identity = break_aspect_object_identity(receiver->store,
                                                    receiver->source_handle);
out->target_identity = break_aspect_object_identity(receiver->store,
                                                    receiver->target_handle);
```

stats 在 NULL receiver 分支显式把两个新字段清零，非 NULL 分支同样从 Store 查询。两个新 stats 字段放在 struct 最尾部，最终 trace 行也在原最后字段后追加：

```c
" aspect_source_identity=%llu aspect_target_identity=%llu\n"
```

更新 NULL-writer 单元测试的保留区间，以 `offsetof(CoreAppRemoteStats, aspect_source_identity)` 为终点；不要把两个应清零的新字段纳入“原样保留”区域。

`main.c` 复制配置：

```c
remote_config.aspect_identity = net_config.aspect_identity;
```

多分片首记录可能先创建只有 pending fragment 的 receiver。`remote_aspect_envelope` 必须在首个 completed packet 于任何成功 Aspect apply/epoch projection 前被拒绝时销毁该 receiver 并置 NULL，再写 stats；这样 disabled ready 负例的 Aspect receiver 统计、投影和身份全部归零，同时保留已提交的 World/BRCE prelude。已有 Aspect commit 的 receiver 保持原 last-good/错误路径。

`test_core_app_remote_launch.cmake` 增加：

```cmake
if(CLIENT_ASPECT_IDENTITY)
    list(APPEND client_input_args --aspect-identity)
endif()
```

- [ ] **Step 3: 运行 direct GREEN 和默认 remote 回归**

Run:
```bash
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3 \
  --target test_core_app_remote_aspect test_core_app_remote_driver core_app && \
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity --output-on-failure \
  --no-tests=error -R '^(test_core_app_remote_aspect|test_core_app_network_remote_combat_aspect)$'
```
Expected: 2/2 PASS；旧 BRA1 六次投影、五次 convergence 和 BRCE 顺序完全保留。

- [ ] **Step 4: 添加 canonical peer 正例与未启用客户端负例**

给 `RemoteAspectSource` 初始化增加 identity mode；仅 identity mode 绑定两个非 1/2 常量。提取可按 object 编码的内部 helper，旧 `peer_send_aspect_record` 仍发送 chaser：

```c
static bool peer_send_aspect_object_record(RemoteTestPeer *peer,
    RemoteAspectSource *source, BreakOnlineHandle object, u8 kind,
    u64 record_epoch, u64 delta_id, i32 health, u32 flags,
    bool duplicate_first, bool wrong_base, bool first_only);
```

新增 `combat_aspect_identity` 顺序：snapshot/full/ACK → SHOT 1 → DAMAGE 2(health 93) → chaser BRA2 baseline(epoch 1，重复首片) → user BRA2 baseline(epoch 1) → DAMAGE 3(health 92) → chaser BRA2 dirty(epoch 2) → clock barrier。最终应有 3 个 applied/drained、1 个 duplicate、2 个 target projection、1 个 convergence edge，BRCE id 仍是原 handle 数值。

新增 `combat_aspect_identity_ready`，对启用/未启用身份的正式 CLI 使用同一进程场景：snapshot/full/ACK → SHOT 1 → DAMAGE 2(health 93) → 一个完整 chaser BRA2 BASELINE(epoch 1，health 93，合法重复首片) → 直接 clean close，不发送 clock barrier。启用方要求 applied/drained=1/1、duplicates=1、source identity=0、target identity=`0x2233445566778899`、target=4294967298、epoch=1、health=93、convergences=1；未启用方要求 rc=2、errors=1，保留 World applied=1、combat shots=1、damage=1、health=93，Aspect initializations/applied/rejected/drained/projection/identities 全为 0。CSNP 前 `first_only` 首片只覆盖通用 accepted_level 顺序，不得再作为 disabled BRA2 证据。

remote driver 新增 `aspect_identity` 模式，设置：

```c
config.aspect_identity = true;
```

它执行与 CLI 相同的公开 run/state/stats API，精确检查 applied=3、rejected=0、drained=3、target epoch=2、health=92、flags=0、source/target 两个自定义 id、BRCE target=4294967298、converged=1、convergences=1。默认 `driver_aspect_stats_zero` 同时检查两个新 stats 字段为 0。

新建 CMake driver 运行四组真实进程。正例生产 CLI：

```cmake
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity
    COMMAND "${CMAKE_COMMAND}" -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/identity.port -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/identity.trace -DCLIENT_ASPECT_IDENTITY=ON
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE identity_results OUTPUT_VARIABLE identity_out
    ERROR_VARIABLE identity_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
```

组件正例复用同一 peer mode：

```cmake
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity-component.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/identity-component.port"
            "${WORK_DIR}/identity-component.report" aspect_identity --ca "${TLS_CERT}"
    RESULTS_VARIABLE component_results OUTPUT_VARIABLE component_out
    ERROR_VARIABLE component_err TIMEOUT 120)
```

ready 配对启用方：

```cmake
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity-ready-enabled.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity_ready
    COMMAND "${CMAKE_COMMAND}" -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/identity-ready-enabled.port -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/identity-ready-enabled.trace -DCLIENT_ASPECT_IDENTITY=ON
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE ready_enabled_results OUTPUT_VARIABLE ready_enabled_out
    ERROR_VARIABLE ready_enabled_err TIMEOUT 120)
```

ready 配对未启用方：

```cmake
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity-ready-disabled.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity_ready
    COMMAND "${CMAKE_COMMAND}" -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/identity-ready-disabled.port -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/identity-ready-disabled.trace -DEXPECTED_RC=2
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE disabled_results OUTPUT_VARIABLE disabled_out
    ERROR_VARIABLE disabled_err TIMEOUT 120)
```

四组都在各自 `execute_process` 前设置并在之后清除同一个测试 PSK 环境变量。所有组都检查 peer/client 返回码、port file 清理和精确 stats/trace；disabled ready 必须保留相同 World/BRCE prelude，同时无 Aspect/convergence 事件且全部 Aspect receiver 统计和身份为 0。注册 `test_core_app_network_remote_combat_aspect_identity`，labels 与旧 remote aspect 相同，TIMEOUT 180。

- [ ] **Step 5: 运行真实正/负回路与完整 focused**

先临时让正式 remote 忽略 `config.aspect_identity`，正例必须因 BRA2 拒绝 RED；恢复后运行原门禁。最终修正还必须临时把两个 open 调用的配置参数都改为 `true`，使 disabled ready 配对方实际接受 BRA2 并 RED；精确恢复生产 bytes、核对 hash/cmp 后再运行下列 GREEN：

```bash
TMPDIR=/dev/shm cmake -S engine -B build-core-app-aspect-identity \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin && \
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3 \
  --target core_app test_core_app_remote_peer test_core_app_remote_driver && \
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity --output-on-failure \
  --no-tests=error -j2 -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_core_app_net_transport|test_core_app_network_aspect|test_core_app_network_aspect_identity|test_core_app_remote_aspect|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat_aspect_identity|test_public_api_cpp20)$'
```
Expected: 10/10 PASS；默认 remote combat/aspect 不回归。

- [ ] **Step 6: 提交**

```bash
git add engine/apps/core_app/core_app_remote.h \
  engine/apps/core_app/core_app_remote_aspect.h \
  engine/apps/core_app/core_app_remote_aspect.c \
  engine/apps/core_app/core_app_remote.c engine/apps/core_app/main.c \
  engine/tests/test_core_app_remote_aspect.c \
  engine/tests/test_core_app_remote_peer.c \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_launch.cmake \
  engine/tests/test_core_app_remote_combat_aspect_identity.cmake \
  engine/CMakeLists.txt
git commit -m "feat: receive aspect identities in core app remote"
```

### Task 4: CI、文档、独立审查与最终门禁

**Files:**
- Modify: `.github/workflows/ci.yml:1520-1529`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`（按该文件现有 Snowflake 列表解析方式同步两个名称）
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Tasks 1–3 的实际提交、真实 trace 和测试输出。
- Produces: `test_core_app_network_aspect_identity` 与 `test_core_app_network_remote_combat_aspect_identity` 的 CI 执行合同；交付行关闭“core_app aspect 持久身份生产启用”，开放行仍保留跨 World/跨 handle 迁移和共享 live World。

- [ ] **Step 1: CI 选择 RED/GREEN**

当前 Snowflake 选择式实际要求 **77** 项。把两个新 CTest 名称加入同一正则，并把：

```cmake
grep -Fqx 'Total Tests: 77' snowflake-replication-registration.log
```

改为：

```cmake
grep -Fqx 'Total Tests: 79' snowflake-replication-registration.log
```

先只改 CI/语义合同、运行合同应因缺名称 RED；补全名称后：

```bash
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity -N --no-tests=error \
  -R '^(test_core_app_network_aspect_identity|test_core_app_network_remote_combat_aspect_identity)$'
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity --output-on-failure \
  --no-tests=error -R '^test_ci_execution_semantics$'
```
Expected: 新注册 2 项，语义合同 1/1 PASS；完整 Snowflake 正则本地 `ctest -N` 为 79。

- [ ] **Step 2: 同步设计、状态与台账**

文档必须记录：独立开关、服务端 id 1/2、remote 只 pre-adopt 后学习、自定义非 1/2 验收 id、两种不同拓扑、BRCE id 不变、默认 BRA1、未启用客户端负例、实际测试计数和 NOT RUN。不得预写推送或 CI 成功。

台账先更新预期再运行取得差异 RED，然后同步文档行。新交付行的 commit 锚点从实际实现提交取得：

```bash
git log -1 --format=%h -- engine/apps/core_app/core_app_remote_aspect.c
python3 engine/tests/verify_status_ledger.py
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity --output-on-failure \
  --no-tests=error -R '^test_status_ledger$'
```
Expected: 树与 Git 台账均 0 findings；开放项只移除本切片完成的固定 core_app 接线，不删除迁移/共享 World。

- [ ] **Step 3: 独立 scoped 与 whole-branch 审查**

顺序派发只读 reviewer，分别检查 Task 1 服务端、Tasks 2–3 真实回路、最终全分支。必须覆盖默认兼容、绑定时机、启动失败回收、身份学习来源、NULL stats、BRCE 不迁移、负例、CI 选择及文档边界。Critical/Important 先添加可复现 RED、最小修复并 scoped 复审；最终无开放 Critical/Important，Minor 若延期必须记录理由。

- [ ] **Step 4: Sanitizer focused**

```bash
CC=clang CXX=clang++ TMPDIR=/dev/shm cmake -S engine \
  -B build-core-app-aspect-identity-asan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON -DENGINE_RHI_BACKEND=opengl \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity-asan --parallel 3 \
  --target test_core_app_net_transport test_core_app_remote_aspect core_app \
  test_core_app_net_client test_core_app_remote_peer test_core_app_remote_driver \
  test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-core-app-aspect-identity-asan --output-on-failure \
  --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_remote_aspect|test_core_app_network_aspect|test_core_app_network_aspect_identity|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat_aspect_identity|test_public_api_cpp20)$'
```
Expected: 7/7 PASS，无 address/leak/UB 诊断。GCC TSan 只配置并运行 direct/replication 纯库：

```bash
CC=gcc CXX=g++ TMPDIR=/dev/shm cmake -S engine \
  -B build-core-app-aspect-identity-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_USE_TSAN=ON -DENGINE_RHI_BACKEND=opengl
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity-tsan --parallel 3 \
  --target test_break_online_aspect test_break_online_aspect_replication
TSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-core-app-aspect-identity-tsan --output-on-failure \
  --no-tests=error -R '^(test_break_online_aspect|test_break_online_aspect_replication)$'
```
Expected: 2/2 PASS；不宣称 Snowflake/core_app 全进程 TSan。

- [ ] **Step 5: 完整构建、未过滤 CTest 与 fuzz**

```bash
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3
TMPDIR=/dev/shm cmake --build build-core-app-aspect-identity --parallel 3 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity \
  --output-on-failure --no-tests=error -j3
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity \
  --output-on-failure --no-tests=error -j3 -L fuzz
```
Expected: 若仅本切片新增两项，注册数为 **730**；执行通过数按实际 SKIP 计算，既有四项条件 SKIP 不计 PASS，0 FAIL、0 Not Run。fuzz-label 既有 37 项应全部执行通过；数量不同须按实际差集解释，不改断言凑数。

- [ ] **Step 6: 七项合同、最终 HEAD archive 与干净树**

```bash
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity \
  --output-on-failure --no-tests=error -j3 \
  -R '^(test_ci_execution_semantics|test_ci_image_contract|test_ci_image_fix2|test_ci_image_fix2_windows_launch|test_core_app_target_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py
git diff --check
git status --short --branch
```
Expected: 7/7 PASS、台账 0 findings、无 whitespace error。提交实现文档后，在最终提交再次运行 compat/config，因为它们使用 `git archive HEAD`：

```bash
TMPDIR=/dev/shm ctest --test-dir build-core-app-aspect-identity \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```
Expected: 2/2 PASS。若之后代码或相关合同输入改变，必须重新执行受影响门禁。

- [ ] **Step 7: 提交文档、普通推送与远端收据**

```bash
git add .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake \
  docs/design/online_session_network.md docs/design/ecs_snapshot_replication_aoi.md \
  docs/design/runtime_network.md docs/design/core_app_integration.md \
  docs/cross_engine/missing_capabilities.md \
  docs/cross_engine/cryengine_parity_status.md docs/Implementation_Status.md \
  engine/tests/test_status_ledger.py
git commit -m "docs: record core app aspect identity delivery"
```

先 `git fetch origin`，检查主树与远端新增提交；有上游变更时普通 merge/rebase 按现有历史选择，不强推。集成结果需重跑受影响门禁。确认工作区干净后以普通 fast-forward 推送 `master`，用 `git ls-remote origin master` 核对 SHA，并跟踪该 SHA 的主 CI、Windows、Proton、QUIC/Snowflake。

最终收据只追加实际结果，成功、skip、cancelled、依赖 unavailable 和 NOT RUN 分开记录。纯收据提交自身不循环预写工作流结果。最终保留动态 Aspect 身份分配、跨 World/跨 handle 迁移、共享 live World、QNX、`#326`、跨机、实体平台和完整 CryENGINE parity 为开放边界。
