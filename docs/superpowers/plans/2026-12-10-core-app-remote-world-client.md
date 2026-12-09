# Core App Remote World Client Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让正式 `core_app` 二进制以单连接只读客户端通过 Snowflake、TLS、AUTH-v2 和既有 World 协议重建 full/delta，并在同一连接接受更高关卡的 full。

**Architecture:** 新增独立 `core_app_remote` C11 组件，直接拥有 SnowSocket/SnowPoller/TLS/envelope、单连接 World Session、staging World 与 presentation World。先提取共享 BRWC 控制编码，再实现认证、World 接收、换代和 CLI；不扩展 accepted-only 的服务端 reactor，不把测试客户端提升为生产代码。

**Tech Stack:** C11、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、OpenSSL、既有 Break envelope/AUTH/World Session/ECS、CTest、Clang ASan+UBSan/LSan、适用 GCC TSan。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-core-app-remote-world-client-design.md`。本计划只实现只读生产接收器，不宣称完整游戏客户端或 CryENGINE 全模块 parity。
- 不修改 `/home/timeshift/opensource/snowflake`，不更换 pin，不自造 socket、TLS、加密或 World wire 协议。
- 保持当前 worktree `.worktrees/cryengine-behavior-parity` 和分支 `cryengine-behavior-parity`；逐任务 RED→GREEN、复审、提交，不直接推 master、不自动合并。
- 生产组件不得包含 POSIX socket/header、测试报告后门或全局静态接收缓冲；测试 driver 可以沿用现有非 Windows loopback 限制，但不能进入生产目标。
- CA 校验、随机 AUTH nonce、唯一 welcome、有限 I/O、有界 World/fragment/completion 是强制条件。缺配置、错误 CA/PSK、重复 sequence、错误代际均 fail-closed。
- 网络回调/收包不能修改 presentation World；唯一应用点是显式 drain 到 staging，验证后原子提交。新 full 成功前可见旧 World 保持。
- 不改既有 BRWD/BRFG/BRWC 格式，不删除现有测试。`net_world_advance_level()` 已经交付服务端自动换代，不重复实现。
- 文档只记录实际结果；空远端 run 列表不是 PASS，实体平台、跨机和公网仍须单列为 NOT RUN。

## 文件结构与责任

- `engine/src/ecs/world_session.{h,c}`：共享 BRWC v1/v2 控制编码，不改变发送语义。
- `engine/apps/core_app/core_app_remote.{h,c}`：唯一新增生产客户端模块；配置、I/O、AUTH、应用分发、World 重建、统计与生命周期。
- `engine/tests/test_world_session.c`：独立控制 golden、失败原子性和既有收发回归。
- `engine/tests/test_core_app_remote_driver.c`：只在测试中调用正式组件；支持 `--self-test`、auth、world 模式并输出真实 stats。
- `engine/tests/test_core_app_remote.cmake`：真实生产服务端与组件/生产 CLI 的认证、World、换代、错误 CA/PSK 验收。
- `engine/apps/core_app/main.c`：只增加参数解析、模式互斥和远程运行入口；不把网络逻辑塞入现有服务端 transport。
- `engine/CMakeLists.txt`：正式库与测试目标；正式库位于 `ENGINE_BUILD_TESTS` 外。
- `.github/workflows/ci.yml`、`engine/tests/test_ci_execution_semantics.cmake`：两个真实 CTest 的选择和 **27→29** 注册门禁。
- 规格指定的设计/现状文档随对应任务更新。

---

### Task 1: 共享 BRWC 控制编码，保持既有线上字节

**Files:**
- Modify: `engine/src/ecs/world_session.h`
- Modify: `engine/src/ecs/world_session.c:481-535`
- Test: `engine/tests/test_world_session.c`

**Interfaces:**
- Consumes: `BreakWorldSession`、`BreakWorldSessionControl`、既有 `world_session_control_valid()`。
- Produces: 后续无 reactor 客户端使用的纯编码接口。

```c
/* Returns 32 for the initial-level v1 control, 40 for a rebaselined v2
 * control. Returns 0 without changing out for invalid input/capacity. */
usize break_world_session_encode_control(const BreakWorldSession *session,
                                         const BreakWorldSessionControl *control,
                                         u8 *out, usize capacity);
```

- [x] **Step 1: 写独立 v1/v2 golden 与失败原子性 RED**

在 `test_world_session.c` 增加不调用生产编码器的 `reference16/reference64`。构造 `Fixture`，首代 ACK 为 kind=2、delta=7、target=11、tick=20、level=7，期望 32 字节中 magic=`BRWC`、v1、字段按既有偏移且没有 level 尾部。随后 `break_world_session_rebaseline(session, 8)`，同字段 level=8 必须得到 40 字节、v2、offset 32 的 `u64le(8)`。NEED_FULL 的 delta=0 合法；kind=0、ACK delta=0、短缓冲、错误 level、NULL 均返回 0 且 `0xa5` sentinel 不变。

核心断言形状：

```c
TEST(world_session_control_encoding_matches_existing_wire) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    BreakWorldSessionControl control = {
        BREAK_WORLD_SESSION_CONTROL_ACK, 7u, 11u, 20u, TEST_LEVEL
    };
    u8 expected[40] = {0};
    u8 actual[40];
    memcpy(expected, "BRWC", 4u);
    reference16(expected + 4u, 1u);
    reference16(expected + 6u, 2u);
    reference64(expected + 8u, 7u);
    reference64(expected + 16u, 11u);
    reference64(expected + 24u, 20u);
    memset(actual, 0xa5, sizeof(actual));
    ASSERT_EQ(break_world_session_encode_control(
                  fixture.session, &control, actual, sizeof(actual)), 32u);
    ASSERT_TRUE(memcmp(actual, expected, 32u) == 0);
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    control.level_generation = 8u;
    reference16(expected + 4u, 2u);
    reference64(expected + 32u, 8u);
    ASSERT_EQ(break_world_session_encode_control(
                  fixture.session, &control, actual, sizeof(actual)), 40u);
    ASSERT_TRUE(memcmp(actual, expected, 40u) == 0);
    fixture_dispose(&fixture);
}
```

同一用例逐项恢复 expected 中 v1 未写字段为零；注册到 `TEST_MAIN_BEGIN()`，不替换既有控制用例。

- [x] **Step 2: 构建并取得缺接口 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_world_session
```

Expected: 新函数未声明/未定义的真实编译或链接失败；不把行为 RED 写成已运行。

- [x] **Step 3: 提取最小共享实现**

把 `world_session_control_valid()` 与 `break_world_session_send_control_correlated()` 中的版本、level、payload 写入顺序原样放入新 helper。首代允许 level 为 0 或 initial，v1 为 32；换代要求 control.level 等于当前 level，v2 为 40。先完成全部校验，再向调用方缓冲写入。

`send_control_correlated()` 保留 NULL session/reactor、未知 connection 的 CLOSED 优先级，再调用 helper；helper 返回 0 映射 INVALID，否则把原字节交给 `break_net_reactor_send_correlated()`。不改变 correlation、消息 id 或发送结果。

- [x] **Step 4: GREEN、既有收发和变异回归**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_world_session test_world_session_loopback test_world_session_recovery
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_world_session|test_world_session_loopback|test_world_session_recovery)$'
```

Expected: 3/3 PASS。分别把首代改成 v2、省略 v2 level、失败时先清输出，新增 golden/原子性必须 RED；恢复后重跑。

- [x] **Step 5: 提交**

```bash
git add engine/src/ecs/world_session.h engine/src/ecs/world_session.c \
  engine/tests/test_world_session.c
git commit -m "network: share World control encoding"
```

---

### Task 2: 生产客户端配置、有限 Snowflake 连接、TLS 与 AUTH-v2

**Files:**
- Create: `engine/apps/core_app/core_app_remote.h`
- Create: `engine/apps/core_app/core_app_remote.c`
- Create: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote.cmake`
- Modify: `engine/CMakeLists.txt:1965-2045,6510-6530`

**Interfaces:**
- Consumes: Task 1 不需要网络；本任务使用 Snowflake pin、既有 envelope、`core_app_network` 的 CSNP/SESW/clock helper 和 `break_crypto`。
- Produces: Task 3 扩展的正式对象和 driver；本任务不要求 World 应用。

```c
#pragma once
#include <core/types.h>
#include <ecs/ecs.h>
#include <runtime/runtime_types.h>
#include <stdio.h>

typedef struct CoreAppRemoteClient CoreAppRemoteClient;
typedef struct CoreAppRemoteConfig {
    const char *host;
    u16 port;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    u8 key_id[8];
    u8 psk[32];
    u32 io_timeout_ms;
} CoreAppRemoteConfig;

typedef struct CoreAppRemoteStats {
    u64 session_id, level_generation, snapshot_id, snapshot_tick;
    u64 welcomes, core_snapshots, applied_packets, level_rebaselines;
    u64 acks_sent, need_full_sent, protocol_errors;
    usize entity_count;
} CoreAppRemoteStats;

bool core_app_remote_parse_endpoint(const char *text, char *host,
                                    usize host_capacity, u16 *out_port);
CoreAppRemoteClient *core_app_remote_create(const CoreAppRemoteConfig *config);
BreakRuntimeError core_app_remote_connect(CoreAppRemoteClient *client);
BreakRuntimeError core_app_remote_step(CoreAppRemoteClient *client);
const World *core_app_remote_world(const CoreAppRemoteClient *client);
void core_app_remote_stats(const CoreAppRemoteClient *client, CoreAppRemoteStats *out);
void core_app_remote_destroy(CoreAppRemoteClient *client);
```

- [x] **Step 1: 写配置自测和真实认证 RED**

`test_core_app_remote_driver --self-test REPORT` 不需要服务端，覆盖：NULL 配置、空 host、port=0、无 CA、io_timeout=0、cert/key 半对、全零 PSK 均创建失败；合法配置成功但 create 无连接；NULL connect/step 为 INVALID，NULL client 的 stats 清零；destroy(NULL) 安全；create 后 stats 全零且 `core_app_remote_world()==NULL`。

同一自测直接调用 `core_app_remote_parse_endpoint()`：`localhost:1`、`127.0.0.1:65535`、`[::1]:443` 分别解析 host/port；空 host、port 0/65536、非数字、缺端口、未闭合 bracket、不带 bracket 的裸 IPv6、输出短缓冲均 false 且不提交输出。DNS 名称只解析文本，self-test 不访问网络。

正常模式参数固定为：

```text
test_core_app_remote_driver PORT_FILE REPORT_FILE auth|world --ca PATH [--target N]
```

driver 从 `CORE_APP_TEST_PSK` 用 `core_app_net_take_secret_env()` 取 32 字节，默认 key id 为 `coreapp1`，host=`127.0.0.1`，`io_timeout_ms=3000`。port 文件读取有 30 秒 deadline。auth 模式必须实际 `connect()==OK`、`welcomes==1`、session 非零、protocol_errors=0；把实际 stats 写入 report，不能只打印固定 PASS。

`test_core_app_remote.cmake` 使用真实 `core_app --network`、现有 Snowflake test cert/key、`--psk-env CORE_APP_TEST_PSK` 和 `core_app_network_loopback.scenario`。同一个 `execute_process()` 的 server COMMAND 与 driver COMMAND 并发运行。新增 `test_core_app_network_remote_auth`，先跑 self-test，再跑正例。

另跑两个全新服务端进程：错误 CA 使用测试期间由 `${OPENSSL_EXECUTABLE} req -x509 -newkey rsa:2048 -nodes -subj /CN=BreakRemoteWrongCA` 生成的独立 CA；错误 PSK 改为另一组合法 64 位十六进制。两者 driver 必须非零、welcomes/applied=0、report 不含成功结果，服务端自身正常结束。错误 CA 文件仅作测试信任根，不读取任何私有凭证。

- [x] **Step 2: 构建并取得缺目标/接口 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_auth$'
```

Expected: 首次缺生产头/目标；失败桩下合法认证或错误 CA 拒绝至少一项行为失败。失败桩不得硬编码 stats。

- [x] **Step 3: 实现最小可维护的连接与认证组件**

正式 `core_app_remote` 目标放在 `ENGINE_BUILD_TESTS` 外且只在网络配置生成，链接 `break_net break_ecs_replication core_app_network`。对象拥有配置副本、SnowSocket、SnowSocketAddr、SnowPoller、SnowSslCtx、SnowSsl、SnowNetworkBuffer、envelope sequence/context 和组件自有帧数组；不得使用 Snowflake 之外的 POSIX socket API。

按以下具体顺序实现：

1. `create` 用 `strlen/memcpy` 复制字符串，逐字段校验；secret 在 destroy 时清零。`stats` 对 NULL client 输出全零。`core_app_remote_parse_endpoint()` 先用临时缓冲完成全部检查：`[IPv6]:port` 去掉 bracket，DNS/IPv4 取最后一个冒号分隔端口，裸 IPv6 因多个冒号且无 bracket 拒绝；端口只接受 1..65535 的十进制，成功才复制 host 并写 out_port。
2. `connect` 用两次 `SnowSocketResolve`（INET 与 INET6）遍历地址。每个候选执行 `SnowSocketAlloc/Create/SetBlocking(false)/Connect`，以 poller write readiness 和 `SnowSocketConnectCheck()` 完成；所有候选共享 `io_timeout_ms` deadline。失败候选立即释放，成功才保存 socket。
3. `SnowSslCtxNew` 的 opts 必须 `ca_file=config.ca_file, verify_peer=true`；可选 cert/key 成对传递。TLS handshake 的每次 read/write 都有共同 deadline，EAGAIN 等待相应 readiness，完成以 `SnowSslIsHandshaked()` 为准。
4. 通用发送 helper 使用 `break_net_envelope_encode()`，明确设置 `env.sequence=client->next_sequence++`，默认 registry 与 flags/correlation=0 不变。入站 `BreakNetEnvelopeContext` 只负责 decoder，不与发送序号混用。TLS 输出 flatten 后循环 `SnowSocketSend`，部分写保留 offset，错误/超时返回非 OK。
5. 通用接收 helper 从 SnowSsl plaintext buffer 按 `BREAK_NET_ENVELOPE_HEADER_SIZE` 和声明长度取完整帧，调用 `break_net_envelope_decode_with_context()`；第一帧之前 context 为零，后续严格递增。每次返回的 payload 只在同步分发期间借用。
6. `connect` 等待 v1 CHALLENGE 16 字节；`break_crypto_random()` 生成 16 字节客户端 nonce，AUTH payload 为 key_id[8]、nonce[16]、HMAC[32]，HMAC context 精确为 `BRKAUTH2 || server_nonce || client_nonce`。发送后等待唯一合法 SESW，welcome 前收到 CSNP/BRWD 即失败。
7. `step` 在已连接状态做最长 `min(io_timeout_ms,10)` 的 read 等待，无数据返回 OK；处理 clock request 时用真实接收 t1/t2。重复 welcome、畸形 CSNP、重复 sequence 和未知消息均计 protocol_errors 并失败。
8. `destroy` 按 World（后续任务）→Session→Snow SSL/buffer→socket/poller/address 的唯一所有权释放，所有指针可零初始化重复安全处理。

- [x] **Step 4: GREEN、无网络构建与负向复核**

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_auth|test_core_app_network_loopback|test_core_app_target_contract)$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

Expected: 3/3 CTest PASS，no-tests 构建不含新 Snowflake 依赖。把 `verify_peer` 改 false、welcome 前接受 CSNP，各自必须被真实错误 CA 或准入用例捕获。随机 nonce 的生成点和 `BRKAUTH2 || server_nonce || client_nonce` 的 40 字节上下文另由独立代码评审逐字段核对，不用概率性“两次随机不同”作为测试。

- [x] **Step 5: 提交**

```bash
git add engine/apps/core_app/core_app_remote.h engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_driver.c engine/tests/test_core_app_remote.cmake \
  engine/CMakeLists.txt
git commit -m "core_app: authenticate remote client sessions"
```

---
### Task 3: 真实 BRFG/BRWD 接收、staging 验证与 ACK/NEED_FULL

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Modify: `engine/tests/test_core_app_remote.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml:1476-1517`
- Modify: `engine/tests/test_ci_execution_semantics.cmake:364-378`

**Interfaces:**
- Consumes: Task 2 已认证连接和 Task 1 `break_world_session_encode_control()`。
- Produces: 后续换代与 CLI 共用的运行入口、只读 World 视图和真实应用统计。

```c
BreakRuntimeError core_app_remote_run(CoreAppRemoteClient *client,
                                      u64 target_packets, FILE *trace);
```

`run` 在 CREATED 状态先调用 Task 2 的 connect，已连接时直接继续；target>0 达到真实成功应用数才返回 OK，提前关闭返回 CLOSED；target=0 在至少一个应用包后接受正常 CLOSED 为 OK，否则返回 CLOSED。step 的最长等待与空读语义按规格保持不变。

- [x] **Step 1: 写真实 full→delta、drain 顺序和 ACK RED**

把 driver 的 world 模式接到正式 `core_app_remote_run(client, target, trace)`，默认 target=2。只有 run 返回 OK 且 stats 同时满足 `welcomes=1`、`core_snapshots>=1`、`applied_packets=2`、`acks_sent=2`、`protocol_errors=0`、level/snapshot/tick 非零、entity_count 与服务端 CSNP 非零才成功。把实际 stats 和每次 trace 行写入 report。

`test_core_app_remote.cmake` 新增 world 分支，以 `--world-replication` 启动生产服务端；新增 `test_core_app_network_remote_world`，但保留 Task 2 auth CTest 与全部负例。CTest 读完 driver report 后，还检查服务端 `event=network_world_stats` 至少有 full 和 delta，且客户端 trace 的两条 `event=network_client_world` 顺序为 snapshot id/tick 严格前进；不能用 `applied_packets` 自报代替 target 核对。

库级负例沿用并扩展 `test_world_session`：一个合法 full 后，base-mismatch delta 必须使 `need_full_packets` 增加、目标 World 不变且 poll 出 NEED_FULL；新 full 恢复后才出现 ACK。该断言直接使用现有 `encode_delta_at_level()` 和 `push_bytes_with_epoch()`，不新增服务器改写选项。

- [x] **Step 2: 运行真实 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_world$'
```

Expected: 缺 `run` 接口或失败桩报告 applied=0；不得注册 SKIP 或删掉 target=2。

- [x] **Step 3: 实现 World schema、Session 与 presentation 提交**

在 `core_app_remote.c` 内注册组件 1..6：1/2/6 为 u32，3/4/5 为 f32，均 version=1、count=1、alignment=`_Alignof` 对应类型、flags=`DETERMINISTIC_POD|RAW_BYTES`。World 与 registry 都注册相同组件尺寸。

首个合法 CSNP 确定 level 后创建 presentation World、schema registry 和 World Session。配置使用 `protocol_version=1`、初始 `level_generation=0`、`max_connections=1`、`stream_capacity=16`、每连接与总 pending/metadata 均为 16384、`max_fragment_bytes=64`、`max_fragment_count=64`、`completion_capacity=64`、`max_completion_packet_bytes=16384`、总 completion 字节为 `64*16384`、`packet_byte_limit=16384`、`need_full_tick_interval=1`，clock 使用组件已有单调时钟。只 open 内部 key=1 一次，然后对该首个 level 调用 `break_world_session_rebaseline()`；这样与生产服务端的 initial=0→current=N 一致，共享控制编码自然产生带 level 的 BRWC v2，且初始化不计入后续换代统计。

BRWD 消息必须 `protocol_version==BREAK_REPLICATION_WIRE_VERSION`，然后构造以收到的 envelope sequence 为序的 `BreakNetOwnedMessage`，调用真实 `break_replication_session_handle_message(1, &message, break_world_session_bridge(session))`。该借用不拥有 payload；禁止 free 借用帧或把它改成 owned 指针。

每次 completion 按以下顺序：

```c
World *staging = world_clone_deep(client->presentation_world);
BreakWorldSessionStats session_stats;
break_world_session_stats(client->session, &session_stats);
usize applied_before = session_stats.applied_packets;
usize drained = break_world_session_drain(client->session, 1u, staging, 1u);
break_world_session_stats(client->session, &session_stats);
```

- `drained==0` 时不提交 staging。
- `drained==1 && applied_packets==applied_before` 是被拒 completion；销毁 staging，发送 poll 出的 NEED_FULL，不改 presentation 或应用计数。
- `applied_packets==applied_before+1` 时读 baseline id/tick，在 staging 构建 snapshot，要求 id/tick 与 baseline 相同、schema hash 与本地 registry 相同，再 `world_replace_contents(client->presentation_world, staging)`。成功才更新 stats、entity_count、trace 和 ACK。
- `world_clone_deep` 返回 NULL 时立即返回 OOM，不调用 drain、不发送控制。`world_replace_contents` 成功后 staging ownership 已消费，不再 destroy；其余路径唯一 destroy。失败不 poll/发送 ACK，返回 FAILED；不能重试一个已被 Session 消费的 completion。
- `break_world_session_poll_control()` 在成功提交或被拒 completion 后调用；Task 1 helper 编码，control.level 由 poll 设置为当前 Session level，发送成功才增加 ack/need-full 计数。

`core_app_remote_world()` 始终只返回 presentation；create/connect 阶段尚无合法 CSNP 时返回 NULL。trace 使用 `break_trace_core_app_fprintf()` 以保留既有时间戳开关，TRACE 写失败返回 FAILED。

- [x] **Step 4: GREEN、CI 选择与旧 World 回归**

新增 world CTest labels=`network;snowflake;core_app;world`。macOS Snowflake 同一选择式加入 `test_core_app_network_remote_auth` 和 `test_core_app_network_remote_world`，执行语义合同逐项要求两个名字并把注册总数改为 **29**。先在合同保留 27/缺名字取得 RED，再修改 workflow；本地使用完全相同选择式 `ctest -N` 验证 29，不把注册写成远端执行。

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_world|test_world_session|test_world_session_loopback|test_world_session_recovery|test_ci_execution_semantics)$'
```

Expected: 7/7 PASS。收包即改 presentation、不核对 target、drain 后不发送 ACK 的变异均须 RED 后恢复。

- [x] **Step 5: 提交**

```bash
git add engine/apps/core_app/core_app_remote.h engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_driver.c engine/tests/test_core_app_remote.cmake \
  engine/CMakeLists.txt .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake
git commit -m "core_app: rebuild authoritative World snapshots remotely"
```

---

### Task 4: 同连接生产换代，presentation 在新 full 前不变

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Modify: `engine/tests/test_core_app_remote.cmake`
- Create: `engine/tests/data/core_app_remote_reload.scenario`

**Interfaces:**
- Consumes: Task 3 的 Session、CSNP、presentation/staging 与控制路径。
- Produces: `accepted_level`/`presented_level` 分离的换代状态机，不增加 wire 消息。

- [x] **Step 1: 写 level 1 full/delta→level 2 full 的真实 RED**

driver 增加 `reload` 模式：先 `run(2)` 验证 level 1 full/delta，再 `run(0)` 持续接收到服务端正常结束，避免固定包数在 reload 前提前结束。报告必须实际包含 `level_rebaselines=1`、最终 `level_generation=2`、至少三次应用、ACK 等于实际应用数和 errors=0，并输出每次应用的 level/id/tick。测试使用新 `core_app_remote_reload.scenario`（level 1→500 tick 时 level→620 quit），不带 combat；level 1 的应用轨迹必须在新 level full 前至少有一次成功 full 和一次同级 delta。若输入时序只产生两个包，调整新 scenario 的 reload tick，而不是删除 delta 断言。

在 driver 中为已接收的 World 计算独立快照：每次成功后用 `break_world_snapshot_build((World *)core_app_remote_world(client), ...)` 比较 stats id/tick 与实体数。为观察换代中间态，在 `run` 期间由组件 trace 写出 `event=network_client_rebaseline accepted=... presented=...`；该事件只能在 CSNP 已接受更高代时产生。CMake 必须看到 accepted=2/presented=1 的行出现在第一条 level=2 应用之前，且旧 level 的后续 CSNP/BRWD 被现有 Session 拒绝。

- [x] **Step 2: 运行换代 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_world$'
```

Expected: 仍报 level 1/rebaselines=0，或把新代际 pending 错当成已应用；不能通过重连规避。

- [x] **Step 3: 实现 accepted/presented 分离与最小换代**

CSNP 严格 decode 后：

```c
if (snapshot.level_generation < client->accepted_level) {
    client->stats.protocol_errors++;
    return BREAK_RUNTIME_STALE;
}
if (snapshot.level_generation > client->accepted_level) {
    if (client->session &&
        !break_world_session_rebaseline(client->session,
                                        snapshot.level_generation)) {
        return BREAK_RUNTIME_FAILED;
    }
    client->accepted_level = snapshot.level_generation;
    client->stats.level_rebaselines++;
    /* Do not open the retained key again and do not clear presentation. */
}
```

若这是首个 CSNP，则走 Task 3 的 create/open 并让 accepted=initial。同级不重置 Session。rebaseline 成功后更新 Session 的 stream epoch 由其自身完成；现有本地 key 保持 open，旧 pending control/completion 已被库清除。presentation 与 stats 的 level/id/tick 不变，直到 Task 3 的新 full 完整验证并原子提交。

同级 delta 仍依 Task 3 baseline；换代后 delta 没有新 baseline，必须由库发 NEED_FULL 并等待 full。低代际输入不修改 accepted、presentation 或 stats snapshot 字段。

- [x] **Step 4: GREEN 与换代变异**

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_auth|test_core_app_network_remote_world|test_world_session|test_world_session_recovery)$'
```

Expected: 4/4 PASS，真实同一 session id 贯穿 level 1/2。rebaseline 后再 open、rebaseline 时清空 presentation、接受低代际 CSNP 三个变异均必须 RED 后恢复。

- [x] **Step 5: 提交**

```bash
git add engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_driver.c engine/tests/test_core_app_remote.cmake \
  engine/tests/data/core_app_remote_reload.scenario
git commit -m "core_app: rebase remote World on level changes"
```

---

### Task 5: `core_app --connect` 发布入口、CLI 合同与文档

**Files:**
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/apps/core_app/core_app_remote.h`（仅当实际头自包含测试发现缺口）
- Modify: `engine/tests/test_core_app_remote.cmake`
- Create: `engine/tests/test_core_app_remote_launch.cmake`
- Modify: `engine/tests/test_core_app_target_contract.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/design/client_prediction.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 2–4 的完整正式组件；不新增网络协议。
- Produces: 用户实际可执行的只读客户端命令。

```text
core_app --network --connect HOST:PORT --world-replication \
  --client-ca PATH --psk-env NAME [--client-cert PATH --client-key PATH] \
  [--client-key-id-hex 16_HEX_DIGITS] [--frames N] --trace PATH
```

- [x] **Step 1: 写 CLI fail-closed 与发布可执行文件 RED**

在 `test_core_app_target_contract.cmake` 增加实际 `core_app` 调用：缺 `--network`、缺 world、缺 connect CA、缺 PSK、cert/key 半对、key id 非 16 位 hex、connect+bind、connect+port-file、connect+prediction/level-users/combat 均退出 2，且 stderr 指明对应原因。无传输构建中的 `--connect` 报 unavailable；不得先创建 trace/port/spool。

`test_core_app_remote.cmake` 在已有库级 world+reload 验收之后，增加第二个全新服务端，客户端改为真正的 `${CORE_APP} --network --connect 127.0.0.1:${port} ...`。新增测试专用 `test_core_app_remote_launch.cmake`，它只在测试侧等待 port 文件，再执行以下真实命令；生产二进制不增加任何等待文件参数：

```cmake
foreach(var CORE_APP PORT_FILE CA_FILE TRACE_FILE)
    if(NOT DEFINED ${var}) message(FATAL_ERROR "${var} is required") endif()
endforeach()
if(NOT DEFINED ENV{CORE_APP_TEST_PSK}) message(FATAL_ERROR "PSK is required") endif()
set(deadline 300)
while(NOT EXISTS "${PORT_FILE}" AND deadline GREATER 0)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 0.05)
    math(EXPR deadline "${deadline}-1")
endwhile()
if(NOT EXISTS "${PORT_FILE}") message(FATAL_ERROR "server port timeout") endif()
file(READ "${PORT_FILE}" port)
string(STRIP "${port}" port)
execute_process(
    COMMAND "${CORE_APP}" --network --connect "127.0.0.1:${port}"
        --world-replication --client-ca "${CA_FILE}" --psk-env CORE_APP_TEST_PSK
        --trace "${TRACE_FILE}"
    RESULT_VARIABLE client_rc TIMEOUT 60)
if(NOT client_rc EQUAL 0) message(FATAL_ERROR "remote core_app failed: ${client_rc}") endif()
```

外层 `test_core_app_remote.cmake` 沿用项目已验证的同一个 `execute_process()` 多 COMMAND 并发语义：第一条启动真实服务端，第二条执行 `${CMAKE_COMMAND} -DCORE_APP=... -DPORT_FILE=... -P test_core_app_remote_launch.cmake`。服务端由 reload scenario 自然退出，RESULTS_VARIABLE 两项都必须为 0。等待逻辑只存在测试脚本，不属于生产 CLI。

生产客户端实际省略 `--frames`，以 `run(0)` 持续接收到 reload 服务端正常关闭，避免合法 delta 提前达到固定包数。必须至少有 level 1 full/delta 和 level 2 full 共三次真实应用，最终 level=2、rebaseline=1、ACK 等于应用数、errors=0，退出 0。帮助列出所有新选项，现有服务端参数错误与离线 trace 不变。

- [x] **Step 2: 运行 CLI/生产回路 RED**

```bash
cmake --build build-baseline --parallel 3 --target core_app
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_target_contract|test_core_app_network_remote_world)$'
```

Expected: 缺选项的 usage 2 或真实连接未进入 remote 路径；不能把旧服务端的 bind 缺参错误记为远程模式 GREEN。

- [x] **Step 3: 实现最小 CLI 和唯一生命周期**

`main.c` 用 `CoreAppRemoteConfig remote_config={0}` 加 `bool connect_seen`；`--connect` 存入独立地址字符串，其他 client 选项写入 remote_config。用 Task 2 的 `core_app_remote_parse_endpoint()` 和 256 字节临时 host 缓冲解析地址，不调用只支持点分 IPv4 的 `core_app_net_parse_bind()`。新增严格的 8 字节 hex decoder，只接受 16 个 hex 字符。`takes_next_argument()` 和帮助同步。

解析后先完成 client/server 互斥，再分流：client 必须有 network/world/CA/PSK/trace，不得要求 bind/tls-cert/tls-key/port-file/keyring；服务端保持原错误文本。`--frames` 映射 run target，0 保持持续接收。`--client-key-id-hex` 缺省写入字节 `coreapp1`。

远程分支调用 `core_app_net_take_secret_env(net_config.psk_env, remote_config.psk, 32)`，再 create/run/destroy；不创建 `CoreAppNetTransport`，不调用 `core_app_run()`。trace 用 `fopen(config.trace_path,"wb")`，所有失败关闭文件并 destroy；run 的 `BreakRuntimeError` 映射非零退出，OK 才允许既有 `--trace-json` 转换。`SIGPIPE` 不依赖全局屏蔽，因为 SnowSocketSend 已使用 MSG_NOSIGNAL/SO_NOSIGPIPE。

构建合同检查正式 `core_app` 在网络配置链接 `core_app_remote`，无网络配置的链接和符号不变；`core_app_runtime` 的固定八源与依赖列表不得改变。

- [x] **Step 4: GREEN、no-tests、回归与文档**

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_world|test_core_app_network_prediction_context|test_core_app_network_character_prediction|test_core_app_network_combat|test_core_app_target_contract|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_public_api_cpp20)$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

Expected: 11/11 PASS。文档明确：这是生产二进制中的只读 World 接收器，不是完整游戏客户端；修正当前汇总里已经过时的“生产自动 rebaseline 未完成”，历史段落不改。记录实测 stats、run0/frames 语义、CA 无 hostname 钩子的限制，以及 CI/实体平台/跨机真实状态。

- [x] **Step 5: 提交**

```bash
git add engine/apps/core_app/main.c engine/apps/core_app/core_app_remote.h \
  engine/tests/test_core_app_remote.cmake engine/tests/test_core_app_remote_launch.cmake \
  engine/tests/test_core_app_target_contract.cmake \
  engine/CMakeLists.txt docs/design/client_prediction.md \
  docs/design/core_app_integration.md docs/design/online_session_network.md \
  docs/design/runtime_network.md docs/cross_engine/missing_capabilities.md \
  docs/Implementation_Status.md
git commit -m "core_app: add production remote World client"
```

---

### Task 6: 独立评审、sanitizer、完整回归与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-core-app-remote-world-client-design.md`
- Modify: `docs/Implementation_Status.md`
- Modify: 本计划的实际完成项

**Interfaces:**
- Consumes: 前五任务全部提交。
- Produces: 可复核的本地验收和真实远端状态；不产生全模块 parity 声明。

- [ ] **Step 1: 独立规格与代码评审**

调用 `superpowers:requesting-code-review`，将规格、计划和 `origin/master..HEAD` 差异交给 reviewer。至少检查：Snowflake 未改、CA/证书/PSK 生命周期、connect/write deadline、非阻塞部分写、envelope sequence、welcome 准入、固定内存上限、借用的 payload、BRWC v1/v2 字节、drain/ACK 顺序、presentation 原子提交、accepted/presented 分离、重复 open、CLI 互斥、无网络链接和旧场景回归。

Critical/Important 必须先增加能捕获原缺陷的 RED，再修并重跑相关测试。不得以删除断言、提高超时掩盖死锁或扩大排除列表取得通过。

- [ ] **Step 2: focused、fuzz 与适用 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_world_session|test_world_session_loopback|test_world_session_recovery|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_net_transport|test_core_app_network_world|test_core_app_network_prediction_context|test_core_app_network_character_prediction)$'
ctest --test-dir build-combat-tsan --output-on-failure --no-tests=error -j3 \
  -R '^(test_world_session|test_world_session_loopback|test_world_session_recovery|test_core_app_net_transport)$'
```

先构建各选中的目标，尤其是新 driver 和正式 core_app；任何 Not Run 都是失败，不缩小选择式。真实 Lua/core_app 进程若没有纳入 TSan，必须写 NOT RUN，不能由库级 TSan 推断服务端/客户端进程无 race。

- [ ] **Step 3: 完整普通回归与最终 HEAD archive**

```bash
cmake --build build-baseline --parallel 3
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
git diff --check
git status --short --branch
```

以实际 `ctest -N` 为准；若只增加本计划两个 CTest，645 应为 **647**，四个既有条件 skip 仍逐项列出。提交所有剩余改动后，对最终文档 HEAD 重跑：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

Expected: 3/3 PASS 和 no-tests 构建成功。文档再次改变 HEAD 时必须重跑，不能用父提交的 archive 结果冒充最终 HEAD。

- [ ] **Step 4: 推送并核对真实远端状态**

```bash
git log --oneline origin/master..HEAD
git diff --stat origin/master..HEAD
git push origin cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

记录实际 SHA、run/job 状态和 PR；若仍为空，明确远端 CI、Windows D3D12、Proton、实体 macOS/Windows、跨机和参考引擎动态差分 NOT RUN。不绕过 PAT 权限，不直接推 master，不自动合并，保留 worktree。长期 CryENGINE parity 目标继续 active。

## 计划自审记录

- 规格 §1–3 的范围、方案与 Snowflake 限制由全局约束和 Task 2 覆盖；没有重复实现现有 `net_world_advance_level()`。
- 规格 §4–5 的配置、I/O、AUTH、CSNP、World Session、BRWC 与 staging 由 Task 1–3 逐项实现；Task 3 的 target/schema/原子提交后才 ACK 是核心验收点。
- 规格 §6 的 accepted/presented、保留连接和新 full 前旧 presentation 由 Task 4 的真实换代与中间 trace 覆盖。
- 规格 §7 的 CLI、secret、互斥、独立生命周期和无网络构建由 Task 5 覆盖；不允许通过新增测试专用服务器/客户端参数绕过进程验收。
- 规格 §8–9 的两个真实 CTest、CI 29、旧回归、sanitizer、全量、最终 archive、文档和远端边界由 Task 3/5/6 覆盖。最终数字只接受实际输出。
- 类型一致性：`World` 来自 `ecs/ecs.h`；控制 helper 返回 `usize`；客户端运行使用 `BreakRuntimeError`；本计划不依赖不存在的出站 envelope context API，也不把匿名结构写成 `struct World`。
