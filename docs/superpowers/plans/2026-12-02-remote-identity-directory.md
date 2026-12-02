# Remote Identity Directory Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让不同机器上的 core_app 实例通过单写者 mTLS 服务协调不可变的设备身份偏好槽，并在目录故障时安全降级。

**Architecture:** 以独立目录进程持有 POSIX 原子持久化存储，以显式 registry 和连接代次保护四消息协议。core_app 冷启动先取得完整快照，运行期由非阻塞主动 TLS 客户端、完整快照加 overlay 缓存和有界请求队列驱动既有槽迁移。

**Tech Stack:** C11、CMake/CTest、Snowflake pinned reactor、OpenSSL 3、现有 `break_crypto`/`PlatformAtomicWriter`/SessionManager、Python 3 进程场景、Google Test 风格的本仓 `TEST`/`ASSERT_*` 宏。

**Approved design:** `docs/superpowers/specs/2026-12-02-remote-identity-directory-design.md`，提交 `abd0b48b`。

## Global Constraints

- 遵循已批准规格；不得把偏好记录解释为连接租约、全局占用或 fencing。
- 完全受信 core_app 写者模型、5000 ms 有界冷启动、POSIX 强持久化服务端是用户明确确认的边界。
- 运行期目录网络操作全部非阻塞；数字 IP 不经过 DNS；客户端显式 TLS 1.2 下限并验证 CA 与 DNS/IP。
- 单写者服务端 cipher 为 `ECDHE+AESGCM`，TLS 1.3 使用 OpenSSL 默认套件；不修改 Snowflake 外部检出。
- 默认 registry、旧 envelope 字节、旧发送 API、设备 TLS + AUTH v2 和两个本地目录模式保持兼容。
- 远程模式必须显式配置，与两个本地目录互斥，并要求 `--network` 和逐设备 `--keyring-file`。
- 最多 1024 条记录、8 个本地 RESOLVE watch、1 个 SNAPSHOT、每连接 1 个 outstanding；revision 等于记录数。
- 持久性未知不得返回成功；仅重读不得解除恢复；Windows 不声称强持久化服务端或 rename-after-unknown 证据。
- 新代码遵循 C11、现有命名和 Google 风格，不引入依赖、UI 框架或新的通用网络服务框架。
- 所有任务先 RED 后 GREEN；关键变异必须使指定测试失败。测试 seam 不进入正式导出符号。
- 文档使用中文并按日期追加，不覆盖历史。每任务独立评审、提交；不创建 PR，最终验证后推送 `origin/master`。
- 常规构建树为 `build-aoi-net`，并行度为 `-j2`。已有 Lua/TSan 进程限制、条件 skip 和平台未执行项必须分别记录。
- 每任务结束运行 `git diff --check`，提交后做变异并用 `git restore --source=HEAD --` 仅恢复刚提交中故意变异的源文件，再确认工作区干净。

---

### Task 1: Registry-Aware Envelope 与 Reactor

**Files:**
- Modify: `engine/src/network/break_net_envelope.h:61-68`
- Modify: `engine/src/network/break_net_envelope.c:27-116`
- Modify: `engine/src/network/break_net_adapter.h:41-60`
- Modify: `engine/src/network/break_net_adapter.c`
- Create: `engine/tests/test_break_net_registry.c`
- Modify: `engine/CMakeLists.txt:7652`

**Interfaces:**
- Consumes: 现有 `BreakNetMessageRegistry`、`BreakNetEnvelope` 和 CREATED-only reactor setter 模式。
- Produces:

```c
BreakNetEnvelopeResult break_net_envelope_encode_with_registry(
    const BreakNetMessageRegistry *registry, const BreakNetEnvelope *envelope,
    uint8_t *buffer, size_t buffer_size, size_t *encoded_size);
BreakNetEnvelopeResult break_net_envelope_decode_with_registry(
    const BreakNetMessageRegistry *registry, const uint8_t *buffer,
    size_t buffer_size, BreakNetEnvelope *envelope);
BreakNetEnvelopeResult break_net_envelope_decode_with_context_and_registry(
    const BreakNetMessageRegistry *registry, BreakNetEnvelopeContext *context,
    const uint8_t *buffer, size_t buffer_size, BreakNetEnvelope *envelope);
bool break_net_reactor_set_registry(
    BreakNetReactor *reactor, const BreakNetMessageRegistry *registry);
```

- [ ] **Step 1: 写失败测试并接入 CTest**

创建 `test_break_net_registry.c`，使用如下核心断言；CMake 将测试链接到 `break_net_test`，标签为 `network;snowflake;registry`。

```c
#include "test_framework.h"
#include <network/break_net_envelope.h>
#include <network/break_net_adapter.h>

TEST(custom_registry_does_not_change_default_codec) {
    BreakNetMessageRegistry registry;
    break_net_message_registry_init(&registry);
    const BreakNetMessageDefinition definition = {
        0x4010u, 1u, 1u, 12u,
        BREAK_NET_MESSAGE_PHASE_AUTHENTICATED,
        BREAK_NET_DUPLICATE_IDEMPOTENT
    };
    ASSERT_TRUE(break_net_message_registry_register(&registry, &definition));
    const u8 payload[12] = {0};
    BreakNetEnvelope input = {1u, 0x4010u, 0u, 1u, 7u, payload, sizeof(payload)};
    u8 encoded[64];
    usize encoded_size = 99u;
    BreakNetEnvelope decoded;
    ASSERT_EQ(break_net_envelope_encode(&input, encoded, sizeof(encoded), &encoded_size),
              BREAK_NET_ENVELOPE_UNKNOWN_MESSAGE);
    ASSERT_EQ(break_net_envelope_encode_with_registry(
                  &registry, &input, encoded, sizeof(encoded), &encoded_size),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(break_net_envelope_decode_with_registry(
                  &registry, encoded, encoded_size, &decoded),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(decoded.correlation_id, 7u);
    ASSERT_EQ(break_net_envelope_encode_with_registry(
                  NULL, &input, encoded, sizeof(encoded), &encoded_size),
              BREAK_NET_ENVELOPE_INVALID_ARGUMENT);
}

TEST(reactor_registry_is_created_only_and_borrowed) {
    BreakNetReactorConfig config = {0};
    config.drive_mode = BREAK_NET_DRIVE_STEP;
    config.max_connections = 2u;
    BreakNetReactor *reactor = break_net_reactor_create(&config);
    BreakNetMessageRegistry registry;
    break_net_message_registry_init(&registry);
    ASSERT_NOT_NULL(reactor);
    ASSERT_FALSE(break_net_reactor_set_registry(NULL, &registry));
    ASSERT_FALSE(break_net_reactor_set_registry(reactor, NULL));
    ASSERT_TRUE(break_net_reactor_set_registry(reactor, &registry));
    break_net_reactor_destroy(reactor);
}
```

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_break_net_registry && ./build-aoi-net/test_break_net_registry`

Expected: 编译失败，三个 `_with_registry` 符号和 `break_net_reactor_set_registry` 尚未声明；不得用旧二进制冒充 RED。

- [ ] **Step 3: 实现最小 registry 传递**

把 `validate_fields` 改为接收 registry；旧入口只委托默认 registry：

```c
BreakNetEnvelopeResult break_net_envelope_encode(
    const BreakNetEnvelope *envelope, uint8_t *buffer,
    size_t buffer_size, size_t *encoded_size) {
    return break_net_envelope_encode_with_registry(
        break_net_message_registry_default(), envelope,
        buffer, buffer_size, encoded_size);
}
```

在 reactor 中保存借用指针，构造时置 NULL，setter 仅在 `BREAK_NET_STATE_CREATED` 且参数非 NULL 时成功。adapter 内所有 envelope 编解码都调用：

```c
const BreakNetMessageRegistry *registry = reactor->registry != NULL
    ? reactor->registry : break_net_message_registry_default();
```

保持旧 `break_net_envelope_decode` 与 `_with_context` 为默认 registry 包装；NULL registry 返回 `BREAK_NET_ENVELOPE_INVALID_ARGUMENT`，`encoded_size` 先清零，decoded 先清零。

- [ ] **Step 4: 运行 GREEN 与兼容性回归**

Run: `./build-aoi-net/test_break_net_registry && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_break_net_registry|test_break_net_adapter|test_break_session|test_break_net_tls|test_core_app_net_transport)$' -j2`

Expected: 全部通过；旧默认 codec、CHALLENGE/AUTH、core_app/editor 消息路径无回归。

- [ ] **Step 5: 提交**

```bash
git add engine/src/network/break_net_envelope.{h,c} \
  engine/src/network/break_net_adapter.{h,c} \
  engine/tests/test_break_net_registry.c engine/CMakeLists.txt
git commit -m "network: support explicit message registries"
```

- [ ] **Step 6: 变异与恢复**

把 `validate_fields` 中的 registry 参数强制替换成 `break_net_message_registry_default()`，重跑 `test_break_net_registry`，必须在 custom ID 接受断言失败；恢复文件后重跑 GREEN 和 `git diff --check`。

---

### Task 2: 连接代次、External Auth 与原子发送

**Files:**
- Modify: `engine/src/network/break_net_events.h:22-27`
- Modify: `engine/src/network/break_net_adapter.h:81-145`
- Modify: `engine/src/network/break_net_adapter.c:520-594`
- Modify: `engine/src/network/break_session.h:116-165`
- Modify: `engine/src/network/break_session.c:39-85,637-700`
- Modify: `engine/tests/test_break_net_adapter.c`
- Modify: `engine/tests/test_break_session.c`
- Modify: `engine/CMakeLists.txt:1013-1031`

**Interfaces:**
- Consumes: Task 1 的显式 registry；现有 identity 锁和测试事件注入。
- Produces:

```c
typedef enum BreakSessionAuthMethod {
    BREAK_SESSION_AUTH_NONE = 0,
    BREAK_SESSION_AUTH_V2,
    BREAK_SESSION_AUTH_EXTERNAL_MTLS
} BreakSessionAuthMethod;

bool break_net_reactor_connection_matches_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch);
BreakNetSendResult break_net_reactor_send_if_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    uint16_t message_id, uint16_t protocol_version,
    uint64_t correlation_id, const void *data, size_t size);
BreakNetSendResult break_net_reactor_send_and_close_if_epoch(
    BreakNetReactor *reactor, uint64_t key, uint64_t epoch,
    uint16_t message_id, uint16_t protocol_version,
    uint64_t correlation_id, const void *data, size_t size);
bool break_session_manager_bind_with_epoch(
    BreakSessionManager *manager, BreakConnectionKey connection, uint64_t epoch);
bool break_session_manager_auth_succeeded_external(
    BreakSessionManager *manager, BreakConnectionKey connection,
    uint64_t epoch, BreakSessionAuthMethod method);
BreakSessionAuthMethod break_session_manager_auth_method(
    const BreakSessionManager *manager, BreakConnectionKey connection);
```

`BreakNetEvent` 与 `BreakNetEventInfo` 末尾增加 `uint64_t connection_epoch`。`BREAK_NET_SEND_STALE` 追加到现有枚举末尾。

- [ ] **Step 1: 写 A→B key 复用失败测试**

在 adapter/session 测试中加入以下场景和实际 helper。测试 seam 使用 `break_net_reactor_add_identity_with_epoch_for_test(reactor, key, epoch, nonce)` 和 `break_net_reactor_enqueue_correlated_message_with_epoch_for_test(reactor, key, message_id, protocol_version, connection_epoch, correlation_id, data, size)`；旧 seam 保持包装。

```c
static const BreakNetMessageRegistry *test_directory_registry(void) {
    static BreakNetMessageRegistry registry;
    static bool initialized;
    if (!initialized) {
        break_net_message_registry_init(&registry);
        const u16 ids[4] = {0x4010u, 0x4011u, 0x4012u, 0x4013u};
        const usize sizes[4] = {12u, 40u, 64u, 12352u};
        for (u32 i = 0; i < 4u; ++i) {
            const BreakNetMessageDefinition definition = {
                ids[i], 1u, 1u, sizes[i], BREAK_NET_MESSAGE_PHASE_AUTHENTICATED,
                BREAK_NET_DUPLICATE_IDEMPOTENT
            };
            if (!break_net_message_registry_register(&registry, &definition)) abort();
        }
        initialized = true;
    }
    return &registry;
}

static BreakNetReactor *make_step_reactor_with_registry(void) {
    BreakNetReactorConfig config = {0};
    config.drive_mode = BREAK_NET_DRIVE_STEP;
    config.max_connections = 4u;
    BreakNetReactor *reactor = break_net_reactor_create(&config);
    if (reactor == NULL || !break_net_reactor_set_registry(
                              reactor, test_directory_registry())) {
        break_net_reactor_destroy(reactor);
        return NULL;
    }
    return reactor;
}

static BreakSessionManager *make_manager(BreakNetReactor *reactor, u64 first_id) {
    BreakSessionConfig config = {0};
    config.max_sessions = 4u;
    config.first_session_id = first_id;
    config.registry = test_directory_registry();
    BreakSessionManager *manager = break_session_manager_create(&config);
    if (manager == NULL || !break_session_manager_attach_reactor(manager, reactor)) {
        break_session_manager_destroy(manager);
        return NULL;
    }
    return manager;
}

TEST(stale_message_cannot_auth_write_reply_or_close_successor) {
    BreakNetReactor *reactor = make_step_reactor_with_registry();
    BreakSessionManager *manager = make_manager(reactor, 1u);
    ASSERT_NOT_NULL(reactor);
    ASSERT_NOT_NULL(manager);
    const uint64_t key = 41u;
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(
        reactor, key, 2u, NULL)); /* B 已复用 A 的 key。 */
    ASSERT_TRUE(break_session_manager_bind_with_epoch(manager, key, 1u));
    ASSERT_FALSE(break_session_manager_auth_succeeded_external(
        manager, key, 1u, BREAK_SESSION_AUTH_EXTERNAL_MTLS));
    ASSERT_EQ(break_session_manager_auth_method(manager, key),
              BREAK_SESSION_AUTH_NONE);
    const u8 request[40] = {0};
    ASSERT_EQ(break_net_reactor_send_if_epoch(
                  reactor, key, 1u, 0x4011u, 1u, 9u, request, sizeof(request)),
              BREAK_NET_SEND_STALE);
    ASSERT_EQ(break_net_reactor_send_and_close_if_epoch(
                  reactor, key, 1u, 0x4011u, 1u, 9u, request, sizeof(request)),
              BREAK_NET_SEND_STALE);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
    ASSERT_FALSE(break_net_reactor_close_requested_for_test(reactor, key));
    ASSERT_TRUE(break_net_reactor_connection_matches_epoch(reactor, key, 2u));
    break_session_manager_destroy(manager);
    break_net_reactor_destroy(reactor);
}
```

另写 `old_close_cannot_clear_successor_session`：OPENED epoch 1 后回收为 epoch 2，再投递 CLOSED epoch 1，epoch 2 Session 必须仍为 NEW。写 `epoch_overflow_refuses_accept`：测试 seam 把下一 epoch 置 0，accept 必须失败且不产生 OPENED。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_break_net_adapter test_break_session && ctest --test-dir build-aoi-net --output-on-failure -R '^test_break_(net_adapter|session)$'`

Expected: 编译缺少 epoch API；若先只补声明，A→B 测试在认证、发送或关闭断言失败。

- [ ] **Step 3: 实现 transport epoch**

在 identity 保存 epoch，reactor 保存 `next_connection_epoch=1`。每次 accept 在 `break_net_event_push(OPENED)` 前执行：

```c
if (reactor->next_connection_epoch == 0u) {
    break_net_reactor_fail(reactor);
    return;
}
identity->connection_epoch = reactor->next_connection_epoch++;
event.connection_epoch = identity->connection_epoch;
```

所有 MESSAGE/CLOSED/ERROR/DRAINED 从产生它们的 identity 复制 epoch。原子发送在一个 identity 锁内检查非零 epoch 与 live identity；不匹配返回 `BREAK_NET_SEND_STALE`，不得 enqueue 或 close。代次不匹配检查先于 started 状态返回，以便确定性测试能区分 STALE 与普通 CLOSED。`connection_matches_epoch(NULL/key0/epoch0)` 为 false。

- [ ] **Step 4: 实现 Session 代次和外部认证**

Session entry 增加 `uint64_t connection_epoch; BreakSessionAuthMethod auth_method;`。旧 `bind` 使用 epoch 0 的兼容模式；目录专用 `bind_with_epoch` 要求非零。新 external-auth 只接受 `BREAK_SESSION_AUTH_EXTERNAL_MTLS`、非零 epoch、当前 NEW 条目和 live identity 匹配，成功时不设置 `key_id_valid`。

后继 OPENED 以不同非零 epoch 证明 successor；CLOSED 只清理相同 epoch。旧手工测试的零 epoch 走原逻辑，目录服务不得使用该回退。补充 `auth_method` 查询和 AUTH v2 来源设置。

- [ ] **Step 5: 运行 GREEN 与完整网络回归**

Run: `cmake --build build-aoi-net -j2 --target test_break_net_adapter test_break_session test_break_net_tls test_core_app_net_transport && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_break_net_adapter|test_break_session|test_break_net_tls|test_core_app_net_transport|test_core_app_network_enroll.*)$' -j2`

Expected: 全部通过；旧 nonce ENROLL 路径与新 epoch 路径同时保留。

- [ ] **Step 6: 提交**

```bash
git add engine/src/network/break_net_{events,adapter,session}.{h,c} \
  engine/tests/test_break_net_adapter.c engine/tests/test_break_session.c \
  engine/CMakeLists.txt
git commit -m "network: protect sessions with connection epochs"
```

- [ ] **Step 7: 变异与恢复**

分别去掉 external-auth 和 `send_and_close_if_epoch` 的 epoch 比较，每次重跑 Task 2 新测试都必须失败；恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 3: 四消息线协议、SHA-256 与 Fuzz

**Files:**
- Create: `engine/src/network/break_identity_directory_wire.h`
- Create: `engine/src/network/break_identity_directory_wire.c`
- Create: `engine/tests/test_break_identity_directory_wire.c`
- Create: `engine/tests/fuzz_break_identity_directory_wire.c`
- Modify: `engine/CMakeLists.txt:980-1032,8780`

**Interfaces:**
- Consumes: Task 1 registry；`break_crypto_sha256`。
- Produces:

```c
#define BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES 1024u
#define BREAK_IDENTITY_DIRECTORY_EPOCH_SIZE 16u
#define BREAK_IDENTITY_DIRECTORY_HASH_SIZE 32u
#define BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE 12u
#define BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE 40u
#define BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE 64u
#define BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE 64u
#define BREAK_IDENTITY_DIRECTORY_RECORD_SIZE 12u
#define BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE 12352u

typedef struct { u8 bytes[16]; } BreakIdentityDirectoryEpoch;
typedef struct { u8 bytes[32]; } BreakIdentityDirectoryHash;
typedef struct { u8 key_id[8]; u32 preferred_slot; } BreakIdentityDirectoryRecord;
typedef struct {
    BreakIdentityDirectoryEpoch epoch;
    u64 revision;
    BreakIdentityDirectoryHash hash;
    BreakIdentityDirectoryRecord records[BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES];
    u32 count;
} BreakIdentityDirectorySnapshot;
typedef enum BreakIdentityDirectoryStatus {
    BREAK_IDENTITY_DIRECTORY_OK = 0,
    BREAK_IDENTITY_DIRECTORY_UNCHANGED,
    BREAK_IDENTITY_DIRECTORY_INVALID,
    BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL,
    BREAK_IDENTITY_DIRECTORY_RETRY_LATER
} BreakIdentityDirectoryStatus;
typedef struct { u8 key_id[8]; u32 candidate_slot; } BreakIdentityDirectoryResolveRequest;
typedef struct {
    BreakIdentityDirectoryStatus status;
    u32 preferred_slot;
    u64 revision;
    u8 key_id[8];
    BreakIdentityDirectoryEpoch epoch;
} BreakIdentityDirectoryResolveResult;
typedef struct {
    BreakIdentityDirectoryEpoch epoch;
    u64 known_revision;
    BreakIdentityDirectoryHash known_hash;
    bool force_full;
} BreakIdentityDirectorySnapshotRequest;
typedef struct {
    BreakIdentityDirectoryStatus status;
    BreakIdentityDirectorySnapshot snapshot;
} BreakIdentityDirectorySnapshotResult;

bool break_identity_directory_encode_resolve_request(
    const BreakIdentityDirectoryResolveRequest *request, u8 *out, usize capacity);
bool break_identity_directory_decode_resolve_request(
    const void *data, usize size, BreakIdentityDirectoryResolveRequest *out);
bool break_identity_directory_encode_resolve_result(
    const BreakIdentityDirectoryResolveResult *result, u8 *out, usize capacity);
bool break_identity_directory_decode_resolve_result(
    const void *data, usize size, BreakIdentityDirectoryResolveResult *out);
bool break_identity_directory_encode_snapshot_request(
    const BreakIdentityDirectorySnapshotRequest *request, u8 *out, usize capacity);
bool break_identity_directory_decode_snapshot_request(
    const void *data, usize size, BreakIdentityDirectorySnapshotRequest *out);
bool break_identity_directory_encode_snapshot_result(
    const BreakIdentityDirectorySnapshotResult *result, u8 *out,
    usize capacity, usize *out_size);
bool break_identity_directory_decode_snapshot_result(
    const void *data, usize size, BreakIdentityDirectorySnapshotResult *out);
void break_identity_directory_message_registry(BreakNetMessageRegistry *registry);
bool break_identity_directory_compute_hash(
    const BreakIdentityDirectoryEpoch *epoch, u64 revision,
    const BreakIdentityDirectoryRecord *records, u32 count,
    BreakIdentityDirectoryHash *out_hash);
```

在 C 文件以 `_Static_assert(BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE <= BREAK_NET_MAX_PAYLOAD_SIZE, "directory snapshot exceeds envelope");` 固定上限。公共头定义 `BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE=0x4010`、`BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT=0x4011`、`BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT=0x4012`、`BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT=0x4013`，供服务与客户端共同使用。

- [ ] **Step 1: 写 Golden、边界和 fuzz 失败测试**

```c
static bool hex_equals(const u8 *bytes, usize size, const char *hex) {
    for (usize i = 0; i < size; ++i) {
        char text[3];
        (void)snprintf(text, sizeof(text), "%02x", bytes[i]);
        if (text[0] != hex[i * 2u] || text[1] != hex[i * 2u + 1u]) return false;
    }
    return hex[size * 2u] == '\0';
}

TEST(resolve_request_golden) {
    BreakIdentityDirectoryResolveRequest request = {{0}};
    memcpy(request.key_id, "device0a", 8u);
    request.candidate_slot = 3u;
    u8 out[12];
    ASSERT_TRUE(break_identity_directory_encode_resolve_request(&request, out, sizeof(out)));
    const u8 expected[12] = {0x64,0x65,0x76,0x69,0x63,0x65,0x30,0x61,3,0,0,0};
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
}

TEST(snapshot_hash_golden_and_empty_hash) {
    BreakIdentityDirectoryEpoch epoch;
    for (u32 i = 0; i < 16u; ++i) epoch.bytes[i] = (u8)i;
    BreakIdentityDirectoryRecord record = {{0}};
    memcpy(record.key_id, "device0a", 8u);
    record.preferred_slot = 3u;
    BreakIdentityDirectoryHash hash;
    ASSERT_TRUE(break_identity_directory_compute_hash(&epoch, 1u, &record, 1u, &hash));
    const char *expected = "b77d7c0af82bc0498b7c5510a1fa7e062d29cc59aa9e592553cdebcec29f7848";
    ASSERT_TRUE(hex_equals(hash.bytes, 32u, expected));
    ASSERT_TRUE(break_identity_directory_compute_hash(&epoch, 0u, NULL, 0u, &hash));
    ASSERT_TRUE(hex_equals(hash.bytes, 32u,
        "7b8061dcefd07ce502814cc2d4f7e5d3d1db71be45a9685a7b4f276c04b5bc8c"));
}
```

测试清单必须逐项包含：四种消息往返；12/40/64/12352 精确长度；非法 status、未知 flags、非零 reserved、零请求 key、槽 8、重复/乱序记录、错误 hash、revision 不等于 FULL count、错误响应携带记录、尾部字节和缓冲区不足。fuzz 在拒绝时检查输出哨兵，在接受时检查规范重编码与参考模型；注册固定 seed 97、20000 次的显式运行入口和 `ENGINE_BUILD_FUZZ_SMOKE` smoke。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_break_identity_directory_wire fuzz_break_identity_directory_wire`

Expected: 新头文件/实现尚不存在，目标编译失败。

- [ ] **Step 3: 实现协议与规范校验**

使用局部 `put32/get32/put64/get64`，禁止结构体直接 fwrite/memcpy 上线。hash 输入精确实现为：

```c
u8 input[7u + 16u + 8u + 4u +
          BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES * 12u];
usize size = 0u;
memcpy(input, "BRIDIR1", 7u); size += 7u;
memcpy(input + size, epoch->bytes, 16u); size += 16u;
put64(input + size, revision); size += 8u;
put32(input + size, count); size += 4u;
for (u32 i = 0; i < count; ++i) {
    memcpy(input + size, records[i].key_id, 8u); size += 8u;
    put32(input + size, records[i].preferred_slot); size += 4u;
}
return break_crypto_sha256(input, size, out_hash->bytes);
```

registry 只注册 `0x4010..0x4013`，全部为 v1、AUTHENTICATED、IDEMPOTENT，payload limit 分别取精确请求/响应上限。SNAPSHOT_RESULT limit 为 12352，其余响应不可超过固定长度。

- [ ] **Step 4: 运行 GREEN、回归和显式 fuzz**

Run: `./build-aoi-net/test_break_identity_directory_wire && ./build-aoi-net/fuzz_break_identity_directory_wire --seed 97 --iterations 20000 && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_break_net_registry|test_break_net_adapter|test_break_session)$' -j2`

Expected: 单元与回归通过；fuzz 退出 0、无 sanitizer 诊断，并打印实际 accepted/rejected 计数。

- [ ] **Step 5: 提交**

```bash
git add engine/src/network/break_identity_directory_wire.{h,c} \
  engine/tests/test_break_identity_directory_wire.c \
  engine/tests/fuzz_break_identity_directory_wire.c engine/CMakeLists.txt
git commit -m "network: add identity directory wire protocol"
```

- [ ] **Step 6: 变异与恢复**

分别把 FULL 校验改为 `revision <= count`、接受未知 flags、跳过 hash 复核；每项必须被指定测试或 fuzz 判红。恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 4: POSIX 单写者持久化存储

**Files:**
- Create: `engine/apps/core_app/core_app_identity_directory_store.h`
- Create: `engine/apps/core_app/core_app_identity_directory_store.c`
- Create: `engine/tests/test_core_app_identity_directory_store.c`
- Create: `engine/tests/test_core_app_identity_directory_store_process.c`
- Modify: `engine/CMakeLists.txt:5628-5665`

**Interfaces:**
- Consumes: Task 3 的 Snapshot/Record/hash；`PlatformAtomicWriter`、`BreakKeyringLock`。
- Produces:

```c
typedef struct CoreAppIdentityDirectoryStore CoreAppIdentityDirectoryStore;
typedef enum CoreAppIdentityDirectoryStoreResult {
    CORE_APP_IDENTITY_DIRECTORY_STORE_OK = 0,
    CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY,
    CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
    CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
    CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL,
    CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER
} CoreAppIdentityDirectoryStoreResult;

typedef enum CoreAppIdentityDirectoryStoreStage {
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE = 0,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_UNLOCK,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_CLOSE
} CoreAppIdentityDirectoryStoreStage;

typedef struct CoreAppIdentityDirectoryStoreOutcome {
    CoreAppIdentityDirectoryStoreResult result;
    CoreAppIdentityDirectoryStoreStage stage;
    bool changed;
} CoreAppIdentityDirectoryStoreOutcome;

typedef bool (*CoreAppIdentityDirectoryRandomFn)(void *user, u8 *out, usize size);
typedef struct CoreAppIdentityDirectoryStoreConfig {
    const char *path;
    bool initialize;
    CoreAppIdentityDirectoryRandomFn random;
    void *random_user;
} CoreAppIdentityDirectoryStoreConfig;

CoreAppIdentityDirectoryStore *core_app_identity_directory_store_create(
    const CoreAppIdentityDirectoryStoreConfig *config,
    CoreAppIdentityDirectoryStoreOutcome *outcome);
CoreAppIdentityDirectoryStoreOutcome core_app_identity_directory_store_resolve(
    CoreAppIdentityDirectoryStore *store, const u8 key_id[8],
    u32 candidate_slot, BreakIdentityDirectoryRecord *out_record);
const BreakIdentityDirectorySnapshot *core_app_identity_directory_store_snapshot(
    const CoreAppIdentityDirectoryStore *store);
CoreAppIdentityDirectoryStoreOutcome core_app_identity_directory_store_recover(
    CoreAppIdentityDirectoryStore *store);
bool core_app_identity_directory_store_needs_recovery(
    const CoreAppIdentityDirectoryStore *store);
bool core_app_identity_directory_store_destroy(CoreAppIdentityDirectoryStore *store);
#ifdef CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING
void core_app_identity_directory_store_inject_commit_for_test(
    CoreAppIdentityDirectoryStore *store, PlatformAtomicCommitResult result);
#endif
```

- [ ] **Step 1: 写初始化、幂等、锁与恢复失败测试**

在测试文件加入以下 fixture 和两个核心用例：

```c
typedef struct StoreFixture {
    char path[256];
    char lock_path[300];
} StoreFixture;

static void store_fixture_init(StoreFixture *fixture, const char *name) {
    (void)test_tmp(fixture->path, sizeof(fixture->path), name);
    int written = snprintf(fixture->lock_path, sizeof(fixture->lock_path),
                           "%s.lock", fixture->path);
    if (written <= 0 || (usize)written >= sizeof(fixture->lock_path)) abort();
    (void)remove(fixture->path);
    (void)remove(fixture->lock_path);
}

static void store_fixture_cleanup(StoreFixture *fixture) {
    (void)remove(fixture->path);
    (void)remove(fixture->lock_path);
}

static bool store_test_random(void *user, u8 *out, usize size) {
    (void)user;
    for (usize i = 0; i < size; ++i) out[i] = (u8)(i + 1u);
    return true;
}

static CoreAppIdentityDirectoryStore *create_store(
    StoreFixture *fixture, bool initialize,
    CoreAppIdentityDirectoryStoreOutcome *outcome) {
    CoreAppIdentityDirectoryStoreConfig config = {0};
    config.path = fixture->path;
    config.initialize = initialize;
    config.random = store_test_random;
    return core_app_identity_directory_store_create(&config, outcome);
}

static CoreAppIdentityDirectoryStore *create_initialized_store(
    StoreFixture *fixture, CoreAppIdentityDirectoryStoreOutcome *outcome) {
    return create_store(fixture, true, outcome);
}

static CoreAppIdentityDirectoryStore *create_existing_store(
    StoreFixture *fixture, CoreAppIdentityDirectoryStoreOutcome *outcome) {
    return create_store(fixture, false, outcome);
}

TEST(resolve_is_first_commit_wins_and_persistent) {
    StoreFixture fixture;
    store_fixture_init(&fixture, "directory_first_commit");
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    BreakIdentityDirectoryRecord record;
    const u8 *key = (const u8 *)"device0a";
    outcome = core_app_identity_directory_store_resolve(store, key, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 3u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    outcome = core_app_identity_directory_store_resolve(store, key, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 3u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(rename_unknown_requires_identical_recommit) {
    StoreFixture fixture;
    store_fixture_init(&fixture, "directory_unknown");
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    BreakIdentityDirectoryRecord record;
    outcome = core_app_identity_directory_store_resolve(
        store, (const u8 *)"device0a", 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}
```

另写 `second_writer_is_busy`、缺 sidecar/数据文件拒绝、部分初始化不自动修复、1024/1025 容量、已有身份满容量仍 OK、删除/替换 sidecar 拒绝、损坏/删除数据不自动创建。构造 1024 条文件时用 Task 3 hash 函数生成规范文本，避免 1024 次真实 fsync。

Linux 测试目标复用 `test_platform_fs_write.c` 的 `--wrap=fsync --wrap=rename` 方法注入真实 PAL 故障；其他 POSIX 使用上述 `CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING` commit-result seam，只声称状态机覆盖。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_core_app_identity_directory_store test_core_app_identity_directory_store_process`

Expected: store 头和实现不存在，编译失败。

- [ ] **Step 3: 实现严格存储与生存期锁**

数据文件最大 32768 字节，格式精确为规格头部、epoch、revision、sha256 和排序记录。初始化只在两路径均不存在且 `initialize=true` 时允许；随机源 NULL 使用 `break_crypto_random`。sidecar 使用 POSIX `O_NOFOLLOW|O_CLOEXEC`、0600、`fstat` 普通文件检查，写 epoch 后 fsync 文件和父目录。

`last_confirmed` 与可选 `pending_commit` 分离。正常启动在锁内验证后以相同内容重新原子提交；只有 `PLATFORM_ATOMIC_SUCCESS_DURABLE` 才开放。每次写前核对 sidecar fd/path 身份和当前数据文本。`snapshot()` 永远只返回 `last_confirmed`。

`destroy` 在调用方已停止所有请求后释放锁并关闭 fd；unlock/close 任一失败返回 false。停止超时路径不得调用 destroy。

- [ ] **Step 4: 实现提交与恢复状态机**

```c
if (visible_is_pending) {
    PlatformAtomicCommitResult commit = atomic_replace_identical(pending);
    if (commit == PLATFORM_ATOMIC_SUCCESS_DURABLE) {
        last_confirmed = pending;
        clear_pending();
        return outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                       CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
    }
    return retry_later(CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER);
}
return conflict(CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER);
```

已存在查询先于容量判断。rename 前失败保持 confirmed；rename 后 unknown 返回 RETRY_LATER 且不得修改 confirmed。进程测试支持独立 `init/resolve/reopen/verify` 子命令，验证锁与真实磁盘往返，不用同进程两个对象替代第二写者。

- [ ] **Step 5: 运行 GREEN 和进程测试**

Run: `./build-aoi-net/test_core_app_identity_directory_store && ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_identity_directory_store(_process)?$' -j2`

Expected: 单元与独立进程测试全部通过；故障注入确实命中，无遗留 `.tmp*`。

- [ ] **Step 6: 提交**

```bash
git add engine/apps/core_app/core_app_identity_directory_store.{h,c} \
  engine/tests/test_core_app_identity_directory_store{,_process}.c \
  engine/CMakeLists.txt
git commit -m "core_app: add durable identity directory store"
```

- [ ] **Step 7: 变异与恢复**

将 recovery 改成“visible_is_pending 即提升 confirmed”，重跑 `rename_unknown_requires_identical_recommit` 必须因未执行第二次 commit 而失败；再验证 confirmed 被提前发布时 snapshot 测试失败。恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 5: mTLS 目录服务与独立可执行程序

**Files:**
- Create: `engine/apps/core_app/core_app_identity_directory_server.h`
- Create: `engine/apps/core_app/core_app_identity_directory_server.c`
- Create: `engine/apps/core_app/core_app_identity_directory_main.c`
- Create: `engine/tests/test_core_app_identity_directory_server.c`
- Create: `engine/tests/make_identity_directory_certs.cmake`
- Modify: `engine/src/network/break_net_adapter.h:47-60`
- Modify: `engine/src/network/break_net_adapter.c:1182-1235`
- Modify: `engine/CMakeLists.txt:1838-1874`

**Interfaces:**
- Consumes: Task 1–4 全部接口。
- Produces:

```c
typedef struct CoreAppIdentityDirectoryServer CoreAppIdentityDirectoryServer;
typedef struct CoreAppIdentityDirectoryServerConfig {
    const char *bind;
    const char *tls_cert;
    const char *tls_key;
    const char *tls_client_ca;
    const char *storage;
    const char *port_file;
    bool initialize;
} CoreAppIdentityDirectoryServerConfig;

typedef struct CoreAppIdentityDirectoryServerStats {
    u64 authenticated;
    u64 resolve_ok;
    u64 snapshots;
    u64 stale_dropped;
    u64 overloaded;
    u64 protocol_errors;
    u64 storage_retries;
} CoreAppIdentityDirectoryServerStats;

CoreAppIdentityDirectoryServer *core_app_identity_directory_server_create(
    const CoreAppIdentityDirectoryServerConfig *config);
bool core_app_identity_directory_server_start(CoreAppIdentityDirectoryServer *server);
bool core_app_identity_directory_server_step(CoreAppIdentityDirectoryServer *server,
                                             int timeout_ms);
void core_app_identity_directory_server_request_stop(CoreAppIdentityDirectoryServer *server);
CoreAppIdentityDirectoryServerStats core_app_identity_directory_server_stats(
    const CoreAppIdentityDirectoryServer *server);
bool core_app_identity_directory_server_destroy(CoreAppIdentityDirectoryServer *server);
```

`BreakNetTlsConfig` 末尾追加 `const char *ciphers;`，NULL 保留旧默认；setter 将其传给 `SnowSslCtxOpts.ciphers`。

- [ ] **Step 1: 写失败服务测试与临时证书生成器**

`make_identity_directory_certs.cmake` 接受 `OPENSSL_EXECUTABLE` 和 `OUTPUT_DIR`，只用 openssl CLI 在临时目录生成：测试 CA、带 `IP:127.0.0.1,DNS:localhost` 和 serverAuth 的服务证书、带 clientAuth 的客户端证书，以及错误 CA/客户端证书。核心命令形式：

```cmake
execute_process(COMMAND "${OPENSSL_EXECUTABLE}" req -x509 -newkey ec
  -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1
  -subj "/CN=Break Directory Test CA" -keyout "${OUTPUT_DIR}/ca.key"
  -out "${OUTPUT_DIR}/ca.pem" RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "test CA generation failed")
endif()
file(WRITE "${OUTPUT_DIR}/server.ext"
  "subjectAltName=IP:127.0.0.1,DNS:localhost\nextendedKeyUsage=serverAuth\n")
file(WRITE "${OUTPUT_DIR}/client.ext" "extendedKeyUsage=clientAuth\n")
```

在同一脚本加入并调用以下函数；每一步检查 RESULT_VARIABLE，不打印或提交私钥：

```cmake
function(sign_directory_leaf name serial extension_file)
  execute_process(COMMAND "${OPENSSL_EXECUTABLE}" req -newkey ec
    -pkeyopt ec_paramgen_curve:P-256 -nodes
    -subj "/CN=Break Directory ${name}" -keyout "${OUTPUT_DIR}/${name}.key"
    -out "${OUTPUT_DIR}/${name}.csr" RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "leaf key generation failed: ${name}")
  endif()
  execute_process(COMMAND "${OPENSSL_EXECUTABLE}" x509 -req
    -in "${OUTPUT_DIR}/${name}.csr" -CA "${OUTPUT_DIR}/ca.pem"
    -CAkey "${OUTPUT_DIR}/ca.key" -set_serial "${serial}" -days 1
    -extfile "${OUTPUT_DIR}/${extension_file}" -out "${OUTPUT_DIR}/${name}.pem"
    RESULT_VARIABLE rc)
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "leaf signing failed: ${name}")
  endif()
endfunction()
sign_directory_leaf(server 2 server.ext)
sign_directory_leaf(client 3 client.ext)
```

错误 CA 用相同 CA 命令以 `wrong-ca` 文件名单独生成，再以序列 4 和 `client.ext` 签发 `wrong-client`；不得把错误 CA 加入受信文件。

服务测试覆盖：有效 mTLS RESOLVE/SNAPSHOT；无证书、错误 CA、只有 OPENED 后握手失败时 `authenticated==0` 且存储不变；A 延迟 epoch 不能写/回复/关闭 B；INVALID 回复后只关闭原 epoch；重复 RESOLVE revision 不变；第二个 outstanding 关闭；FORCE_FULL 一秒内重试；outbound/event 故障明确。低版本客户端使用：

```c
SSL_CTX_set_max_proto_version(ctx, TLS1_1_VERSION);
```

断言握手失败。`BreakNetTlsConfig` 的 `ciphers` 另做 passthrough 单元测试，避免仅凭配置文本判断。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_core_app_identity_directory_server core_app_identity_directory`

Expected: server/main 尚不存在，构建失败。

- [ ] **Step 3: 实现服务启动、认证与请求处理**

服务固定 `BREAK_NET_DRIVE_STEP`、`max_connections=64`、fair outbound，使用目录 registry。OPENED 仅 `bind_with_epoch(NEW)`；首条 MESSAGE 在 apply 前执行：

```c
BreakSessionState state = break_session_manager_state(
    server->manager, event->connection_key);
bool authenticated = state == BREAK_SESSION_AUTHENTICATED;
if (state == BREAK_SESSION_NEW) {
    authenticated = event->connection_epoch != 0u &&
        break_net_reactor_connection_matches_epoch(
            server->reactor, event->connection_key, event->connection_epoch) &&
        break_session_manager_auth_succeeded_external(
            server->manager, event->connection_key, event->connection_epoch,
            BREAK_SESSION_AUTH_EXTERNAL_MTLS);
    if (!authenticated) {
        ++server->stats.stale_dropped;
        continue;
    }
}
if (!authenticated) continue;
```

handler 再次校验 epoch 后才调用 store。响应使用 `send_if_epoch`；INVALID 使用 `send_and_close_if_epoch`。SNAPSHOT 只有 known 三元组完全相等且未 FORCE 时 UNCHANGED，否则复制 confirmed FULL。每连接保存 outstanding 和上次 FULL 时间；第二个请求关闭，FULL 间隔不足返回 RETRY_LATER。

- [ ] **Step 4: 实现 CLI、背压与停止**

解析规格中的五个必需参数 `--bind`、`--tls-cert`、`--tls-key`、`--tls-client-ca`、`--storage`，以及可选 `--port-file`、`--initialize`。只有 store 已确认、reactor 已监听后才写 port file。消息基线 32/s burst64，字节 4096/s burst8192，每次 step 最多 64 事件。发送失败按 epoch 关闭；任何 `queued=false` 进入 fatal，停止新写入并非零退出。

`request_stop` 只设置标志；reactor 未完全停止前不销毁 Session/Store。stop timeout 保留整个 server 和锁，调用方之后可继续停止；只有完全停止才 destroy 并删除 port file。main 使用 POSIX `sig_atomic_t` 处理 SIGINT/SIGTERM，以 10 ms step 驱动。

另建 `core_app_identity_directory_test` 测试服务目标，以 `CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING=1` 编译相同源。只有该目标接受 `--test-crash-after-commit`，在 durable commit 后、响应 enqueue 前调用 `_exit(70)`；正式 target 不定义该宏、拒绝此参数，也不导出故障符号。

- [ ] **Step 5: 运行 GREEN 与回归**

Run: `./build-aoi-net/test_core_app_identity_directory_server && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_break_net_adapter|test_break_session|test_break_net_tls|test_core_app_identity_directory_store.*)$' -j2`

Expected: 全部通过，实际 mTLS 与低版本负例执行，旧 TLS 默认配置不变。

- [ ] **Step 6: 提交**

```bash
git add engine/apps/core_app/core_app_identity_directory_server.{h,c} \
  engine/apps/core_app/core_app_identity_directory_main.c \
  engine/src/network/break_net_adapter.{h,c} \
  engine/tests/test_core_app_identity_directory_server.c \
  engine/tests/make_identity_directory_certs.cmake engine/CMakeLists.txt
git commit -m "core_app: add authenticated identity directory service"
```

- [ ] **Step 7: 变异与恢复**

分别把 `verify_peer` 强制为 0、external-auth 前检查改为 `event->type == OPENED`、send_if_epoch 改普通 send；对应负例必须失败。恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 6: 非阻塞主动 TLS 客户端与 Checked Clock

**Files:**
- Create: `engine/src/network/break_identity_directory_client.h`
- Create: `engine/src/network/break_identity_directory_client.c`
- Create: `engine/src/network/break_identity_directory_socket.h`
- Create: `engine/src/network/break_identity_directory_socket_posix.c`
- Create: `engine/src/network/break_identity_directory_socket_win32.c`
- Modify: `engine/src/platform/time.h`
- Modify: `engine/src/platform/time.c`
- Create: `engine/tests/test_break_identity_directory_client.c`
- Modify: `engine/CMakeLists.txt:980-1032`

**Interfaces:**
- Consumes: Task 1、3、5；`OpenSSL::SSL`、`break_crypto_random`。
- Produces:

```c
typedef struct BreakIdentityDirectoryClient BreakIdentityDirectoryClient;
typedef bool (*BreakIdentityDirectoryClockMsFn)(void *user, u64 *out_ms);
typedef bool (*BreakIdentityDirectoryRandomFn)(void *user, u8 *out, usize size);
typedef struct BreakIdentityDirectoryClientConfig {
    const char *address;
    u16 port;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    const char *server_name;
    BreakIdentityDirectoryClockMsFn clock_ms;
    void *clock_user;
    BreakIdentityDirectoryRandomFn random;
    void *random_user;
} BreakIdentityDirectoryClientConfig;

typedef enum BreakIdentityDirectoryClientResult {
    BREAK_IDENTITY_DIRECTORY_CLIENT_OK = 0,
    BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID,
    BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT,
    BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD
} BreakIdentityDirectoryClientResult;

typedef enum BreakIdentityDirectoryClientEventType {
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_NONE = 0,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_SNAPSHOT,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT
} BreakIdentityDirectoryClientEventType;

BreakIdentityDirectoryClient *break_identity_directory_client_create(
    const BreakIdentityDirectoryClientConfig *config);
void break_identity_directory_client_destroy(BreakIdentityDirectoryClient *client);
BreakIdentityDirectoryClientResult break_identity_directory_client_bootstrap(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectorySnapshot *out_snapshot);
BreakIdentityDirectoryClientResult break_identity_directory_client_step(
    BreakIdentityDirectoryClient *client);
bool break_identity_directory_client_send_resolve(
    BreakIdentityDirectoryClient *client, const u8 key_id[8],
    u32 candidate_slot, u64 *out_correlation);
bool break_identity_directory_client_send_snapshot(
    BreakIdentityDirectoryClient *client,
    const BreakIdentityDirectorySnapshotRequest *request, u64 *out_correlation);
bool break_identity_directory_client_poll_event(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectoryClientEvent *event);

typedef struct BreakIdentityDirectoryClientStats {
    u64 connections;
    u64 reconnects;
    u64 timeouts;
    u64 stale_dropped;
    u64 generation_dropped;
    u64 clock_failures;
    u64 protocol_failures;
    u64 overloads;
} BreakIdentityDirectoryClientStats;
BreakIdentityDirectoryClientStats break_identity_directory_client_stats(
    const BreakIdentityDirectoryClient *client);
```

另提供 `bool time_microseconds_checked(u64 *out_us)`，旧 `time_microseconds()` 签名不变。

- [ ] **Step 1: 在公共头中定义事件并写失败测试**

```c
typedef struct BreakIdentityDirectoryClientEvent {
    BreakIdentityDirectoryClientEventType type;
    u64 generation;
    u64 correlation;
    BreakIdentityDirectoryClientResult result;
    union {
        BreakIdentityDirectoryResolveResult resolve;
        BreakIdentityDirectorySnapshotResult snapshot;
    } value;
} BreakIdentityDirectoryClientEvent;
```

覆盖有效 IP SAN、显式 `server_name=localhost`、错误 CA、错误 DNS、缺 IP SAN、无客户端证书、证书/key 不匹配、服务器初始 FULL 超时、TCP/TLS 各阶段 destroy。运行期连接和请求在 fake clock 前进 2001 ms 后超时；clock 返回 false 时产生 CLOCK_FAILED，不得成功。WANT_READ/WANT_WRITE 使用同一发送缓冲，重连 generation 增加，旧 correlation 事件被丢弃。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_break_identity_directory_client`

Expected: client/socket 头和 `time_microseconds_checked` 尚不存在，编译失败。

- [ ] **Step 3: 实现 checked clock 与 socket PAL**

POSIX 分支直接检查 `clock_gettime` 返回值；Windows 分支检查 `QueryPerformanceFrequency`/`QueryPerformanceCounter`，频率为 0 也失败。socket 内部接口只提供创建、非阻塞 connect、poll 0、读、写、关闭和错误查询；POSIX 使用 `getaddrinfo(AF_UNSPEC, AI_NUMERICHOST)`，Win32 使用 `WSAStartup` 引用计数和等价非阻塞语义，不执行 DNS。

- [ ] **Step 4: 实现 TLS 与请求状态机**

SSL_CTX 只加载显式 CA，设置 TLS1_2_VERSION 下限、客户端 cert/key 并检查匹配，禁止交互口令。IP 使用 `X509_VERIFY_PARAM_set1_ip_asc`；DNS 使用 SNI、`SSL_set1_host` 和 `X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS`；握手后检查 `SSL_get_verify_result == X509_V_OK`。

`bootstrap` 在 5000 ms 总预算内允许连接重试，成功后发送全零身份加 FORCE_FULL 的 SNAPSHOT，只接受当前 generation/correlation 的合法 FULL。运行期 `step` 使用 poll 0，连接/请求 deadline 为 2000 ms；SSL_WRITE WANT 保留原缓冲，接收缓冲不超过 `BREAK_NET_ENVELOPE_MAX_SIZE`。事件队列固定 4 项，溢出转 FAULT 并断开。correlation 由 CSPRNG 生成且非零，测试 random 注入固定值。

- [ ] **Step 5: 运行 GREEN、真实 mTLS 与回归**

Run: `./build-aoi-net/test_break_identity_directory_client && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_core_app_identity_directory_server|test_break_identity_directory_wire|test_break_net_tls)$' -j2`

Expected: 全部通过；实际协商版本不低于 TLS 1.2，负例没有目录写入。

- [ ] **Step 6: 提交**

```bash
git add engine/src/network/break_identity_directory_{client,socket}* \
  engine/src/platform/time.{h,c} \
  engine/tests/test_break_identity_directory_client.c engine/CMakeLists.txt
git commit -m "network: add nonblocking identity directory client"
```

- [ ] **Step 7: 变异与恢复**

分别去掉 hostname/IP 检查、握手后 verify-result 检查、WANT 时更换发送缓冲；对应测试必须失败。恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 7: Base+Overlay 缓存与有界 Remote 调度

**Files:**
- Create: `engine/src/network/break_identity_directory_cache.h`
- Create: `engine/src/network/break_identity_directory_cache.c`
- Create: `engine/apps/core_app/core_app_identity_remote.h`
- Create: `engine/apps/core_app/core_app_identity_remote.c`
- Create: `engine/tests/test_break_identity_directory_cache.c`
- Create: `engine/tests/test_core_app_identity_remote.c`
- Modify: `engine/CMakeLists.txt:980-1032,6038`

**Interfaces:**
- Consumes: Task 3、6；core_app 的 session id 和最多 8 个连接槽。
- Produces:

```c
typedef enum BreakIdentityDirectoryCacheResult {
    BREAK_IDENTITY_DIRECTORY_CACHE_OK = 0,
    BREAK_IDENTITY_DIRECTORY_CACHE_STALE,
    BREAK_IDENTITY_DIRECTORY_CACHE_INVALID,
    BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT
} BreakIdentityDirectoryCacheResult;

#define BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS 8u
typedef struct {
    bool used;
    BreakIdentityDirectoryEpoch epoch;
    u64 revision;
    u8 key_id[8];
    u32 preferred_slot;
} BreakIdentityDirectoryOverlay;
typedef struct BreakIdentityDirectoryCache {
    bool base_valid;
    BreakIdentityDirectorySnapshot base;
    BreakIdentityDirectoryOverlay overlays[BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS];
} BreakIdentityDirectoryCache;

void break_identity_directory_cache_init(BreakIdentityDirectoryCache *cache);
BreakIdentityDirectoryCacheResult break_identity_directory_cache_bootstrap(
    BreakIdentityDirectoryCache *cache,
    const BreakIdentityDirectorySnapshot *snapshot);
BreakIdentityDirectoryCacheResult break_identity_directory_cache_apply_resolve(
    BreakIdentityDirectoryCache *cache,
    const BreakIdentityDirectoryResolveResult *result);
BreakIdentityDirectoryCacheResult break_identity_directory_cache_apply_snapshot(
    BreakIdentityDirectoryCache *cache, BreakIdentityDirectoryStatus status,
    const BreakIdentityDirectorySnapshot *snapshot, bool requested_force_full);
void break_identity_directory_cache_make_snapshot_request(
    const BreakIdentityDirectoryCache *cache,
    BreakIdentityDirectorySnapshotRequest *out_request);
bool break_identity_directory_cache_lookup(
    const BreakIdentityDirectoryCache *cache, const u8 key_id[8],
    u32 *out_preferred_slot);
u32 break_identity_directory_cache_overlay_count(
    const BreakIdentityDirectoryCache *cache);

typedef struct CoreAppIdentityRemote CoreAppIdentityRemote;
typedef enum CoreAppIdentityRemoteResolution {
    CORE_APP_IDENTITY_REMOTE_OK = 0,
    CORE_APP_IDENTITY_REMOTE_PENDING,
    CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL,
    CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT,
    CORE_APP_IDENTITY_REMOTE_OVERLOAD
} CoreAppIdentityRemoteResolution;

CoreAppIdentityRemote *core_app_identity_remote_create(
    const BreakIdentityDirectoryClientConfig *config);
void core_app_identity_remote_destroy(CoreAppIdentityRemote *remote);
BreakIdentityDirectoryClientResult core_app_identity_remote_bootstrap(
    CoreAppIdentityRemote *remote);
void core_app_identity_remote_step(CoreAppIdentityRemote *remote);
CoreAppIdentityRemoteResolution core_app_identity_remote_resolve(
    CoreAppIdentityRemote *remote, const u8 key_id[8], u32 candidate_slot,
    u64 session_id, u32 *out_preferred_slot);
void core_app_identity_remote_cancel(
    CoreAppIdentityRemote *remote, const u8 key_id[8], u64 session_id);
bool core_app_identity_remote_lookup(
    const CoreAppIdentityRemote *remote, const u8 key_id[8], u32 *out_preferred_slot);

typedef struct CoreAppIdentityRemoteStats {
    u64 resolve_ok;
    u64 snapshots;
    u64 unchanged;
    u64 pending;
    u64 capacity_terminal;
    u64 content_conflicts;
    u64 cache_stale_dropped;
    BreakIdentityDirectoryClientStats client;
} CoreAppIdentityRemoteStats;
CoreAppIdentityRemoteStats core_app_identity_remote_stats(
    const CoreAppIdentityRemote *remote);
```

- [ ] **Step 1: 写缓存交错与调度失败测试**

```c
static void fill_test_epoch(BreakIdentityDirectoryEpoch *epoch) {
    for (u32 i = 0; i < 16u; ++i) epoch->bytes[i] = (u8)i;
}

static BreakIdentityDirectorySnapshot make_full(u64 revision, u32 count) {
    BreakIdentityDirectorySnapshot full;
    memset(&full, 0, sizeof(full));
    if (revision != count || count > 1024u) abort();
    fill_test_epoch(&full.epoch);
    full.revision = revision;
    full.count = count;
    for (u32 i = 0; i < count; ++i) {
        memcpy(full.records[i].key_id, "device0a", 8u);
        full.records[i].key_id[7] = (u8)('a' + i);
        full.records[i].preferred_slot = i % 8u;
    }
    if (!break_identity_directory_compute_hash(
            &full.epoch, full.revision, full.records, full.count, &full.hash)) abort();
    return full;
}

static BreakIdentityDirectoryResolveResult make_resolve(
    u64 revision, const u8 key_id[8], u32 preferred_slot) {
    BreakIdentityDirectoryResolveResult result;
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = preferred_slot;
    result.revision = revision;
    memcpy(result.key_id, key_id, 8u);
    fill_test_epoch(&result.epoch);
    return result;
}

TEST(delayed_full_preserves_newer_overlay) {
    BreakIdentityDirectoryCache cache;
    break_identity_directory_cache_init(&cache);
    BreakIdentityDirectorySnapshot full5 = make_full(5u, 5u);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full5),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    BreakIdentityDirectoryResolveResult resolve_f =
        make_resolve(6u, (const u8 *)"device0f", 5u);
    BreakIdentityDirectoryResolveResult resolve_g =
        make_resolve(7u, (const u8 *)"device0g", 6u);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &resolve_f),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &resolve_g),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    BreakIdentityDirectorySnapshot full6 = make_full(6u, 6u);
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &full6, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 1u);
    u32 preferred = 99u;
    ASSERT_TRUE(break_identity_directory_cache_lookup(
        &cache, (const u8 *)"device0g", &preferred));
    ASSERT_EQ(preferred, 6u);
    BreakIdentityDirectorySnapshot full7 = make_full(7u, 7u);
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &full7, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 0u);
}
```

覆盖同 revision 不同 hash、revision 回退、epoch 改变、FULL 缺 base、FULL 缺已覆盖 overlay、旧 generation/correlation、错误响应不改缓存、UNCHANGED 仅在无 overlay 且三元组一致时接受。Remote 测试还覆盖 8 watch+1 snapshot、同 key 多 session watch、首次 candidate 固定、overlay 满暂停新网络登记、连续 8 个 RESOLVE 后到期 SNAPSHOT 优先、1024 个 capacity terminal 有界保存。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_break_identity_directory_cache test_core_app_identity_remote`

Expected: cache/remote 实现不存在，构建失败。

- [ ] **Step 3: 实现纯缓存不变量**

Cache 含 `base_valid`、base 和 8 个 overlay。FULL 先完整解码、重算 hash、验证 `revision==count`，再做 base/overlay 覆盖检查；任何失败原内存不变。接受时先保存候选 base，再仅清除 `overlay.revision <= full.revision` 且已匹配项，较新 overlay 必须保留。RESOLVE 只合并对应 key；base 已含相同值时不新增 overlay。

`make_snapshot_request` 在 overlay_count>0 时设置 FORCE_FULL；初次请求输出全零身份加 FORCE_FULL。UNCHANGED 必须同时满足未 force、overlay 为 0、status UNCHANGED、count 0、三元组完全相同。

- [ ] **Step 4: 实现 Remote watch、终态和公平调度**

Remote 拥有 client、cache、8 个 `{key,session,candidate}` watch、8 个网络操作、1 个 snapshot 操作和 1024 个 `{epoch,key}` capacity terminal。网络操作按 key 合并并保留首次 candidate；watch 按 `(key,session)` 独立，响应只更新全局 cache，不直接清除 watch。下一次 `resolve(key,session)` 从 cache 读取成功才返回 OK，因此迟到响应不能清理不同 session。

overlay 达 8 时暂停新网络 RESOLVE，watch 保持 PENDING。每次 `core_app_identity_remote_step` 将调度 tick 加 1，达到 60 时标记 SNAPSHOT 到期；实际发送仍受连接、超时和退避约束。RESOLVE 优先，但连续发送 8 个后必须先发到期 SNAPSHOT。FULL 响应把 key 加入 terminal，普通重启/刷新不清除；cache lookup 已存在时 `resolve` 仍返回 OK。内容冲突停止全部新请求，cancel 只移除匹配 watch，不清 cache 或 terminal。`core_app_identity_remote_stats` 合并 cache 计数和 client 原始计数，不得因 trace 限流丢计数。

- [ ] **Step 5: 运行 GREEN 与服务集成**

Run: `./build-aoi-net/test_break_identity_directory_cache && ./build-aoi-net/test_core_app_identity_remote && ctest --test-dir build-aoi-net --output-on-failure -R '^test_break_identity_directory_client$'`

Expected: 全部通过；旧 session 响应不会迁移或完成新 session watch，队列不增长。

- [ ] **Step 6: 提交**

```bash
git add engine/src/network/break_identity_directory_cache.{h,c} \
  engine/apps/core_app/core_app_identity_remote.{h,c} \
  engine/tests/test_break_identity_directory_cache.c \
  engine/tests/test_core_app_identity_remote.c engine/CMakeLists.txt
git commit -m "core_app: add remote identity cache and scheduler"
```

- [ ] **Step 7: 变异与恢复**

把接受 FULL 改成清空全部 overlay，重跑 `delayed_full_preserves_newer_overlay` 必须失败；再把 watch 完成判断改成只比较 key，旧 session 测试必须失败。恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 8: core_app 配置、冷启动与槽迁移接线

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.h:37-134`
- Modify: `engine/apps/core_app/core_app_net_transport.c:2540-2738,3463-3610,3934-4018`
- Modify: `engine/apps/core_app/main.c:49-75,380-475`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_target_contract.cmake`
- Modify: `engine/CMakeLists.txt:1838-1874,6038-6060`

**Interfaces:**
- Consumes: Task 7 的 Remote API；现有 `net_slot_reusable`、`net_slot_move` 和 session id。
- Produces: `CoreAppNetTransportConfig` 末尾追加：

```c
const char *identity_directory_address;
const char *identity_directory_ca;
const char *identity_directory_cert;
const char *identity_directory_key;
const char *identity_directory_server_name;
u32 identity_directory_port;
```

- [ ] **Step 1: 写配置、冷启动和迁移失败测试**

```c
TEST(remote_directory_requires_complete_explicit_configuration) {
    CoreAppNetTransportConfig config = {0};
    config.bind = "127.0.0.1:0";
    config.tls_cert = "listener.pem";
    config.tls_key = "listener.key";
    config.keyring_file = "devices.keyring";
    config.identity_directory_address = "127.0.0.1";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.identity_directory_port = 7443u;
    config.identity_directory_ca = "ca.pem";
    config.identity_directory_cert = "client.pem";
    config.identity_directory_key = "client.key";
    config.identity_directory_file = "local.identity";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.identity_directory_file = NULL;
    config.psk_env = "CORE_APP_TEST_PSK";
    config.keyring_file = NULL;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
}
```

另写 `unauthenticated_device_never_queues_remote_resolve`、初始 FULL 前 core 端口连接失败且无 port file、初始 FULL 后 listener 失败完整清理、目录断开后设备模拟继续、同身份偏好槽释放后迁移、旧响应不能完成不同 session。默认关闭时断言 `identity_remote==NULL` 且原 trace/schema 不变。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-aoi-net -j2 --target test_core_app_net_transport core_app && ctest --test-dir build-aoi-net --output-on-failure -R '^(test_core_app_net_transport|test_core_app_target_contract)$'`

Expected: 配置字段和 Remote 接线不存在，编译失败或远程用例失败。

- [ ] **Step 3: 实现 CLI 与配置校验**

`main.c` 增加规格中的六个选项，复用 `take_value` 和现有有界路径复制；port 使用严格十进制 1..65535。任一远程字段出现时，除可选 server-name 外其余必须完整，要求 network/keyring，排斥两个本地目录。缺省时所有字段保持零值。

`CoreAppNetTransport` 增加 `CoreAppIdentityRemote *identity_remote`。create 只复制校验配置，不读证书或创建 socket；start 才创建 Remote。

- [ ] **Step 4: 实现冷启动与运行期接线**

在当前 `net_prediction_create` 之后、`SnowEndpointCreate` 之前插入 Remote bootstrap；此时 keyring、manager、World 和 prediction 已创建，但 core acceptor 尚未绑定：

```c
if (t->identity_directory_address[0] != '\0') {
    stage = "identity_directory_remote";
    BreakIdentityDirectoryClientConfig remote_config = {0};
    remote_config.address = t->identity_directory_address;
    remote_config.port = (u16)t->identity_directory_port;
    remote_config.ca_file = t->identity_directory_ca;
    remote_config.cert_file = t->identity_directory_cert;
    remote_config.key_file = t->identity_directory_key;
    remote_config.server_name = t->identity_directory_server_name[0] != '\0'
        ? t->identity_directory_server_name : NULL;
    t->identity_remote = core_app_identity_remote_create(&remote_config);
    if (t->identity_remote == NULL ||
        core_app_identity_remote_bootstrap(t->identity_remote) !=
            BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
        goto fail;
    }
}
```

每次 net pump 先 `core_app_identity_remote_step`，再按既有预算驱动 reactor/session。在 `net_reclaim_identity_slots` 的现有共享目录分支前加入远程分支，让后续公共代码继续检查 target 和异步关闭：

```c
if (t->identity_remote) {
    CoreAppIdentityRemoteResolution resolution = core_app_identity_remote_resolve(
        t->identity_remote, t->slot_key_ids[i], i, t->session_ids[i], &target);
    if (resolution == CORE_APP_IDENTITY_REMOTE_OK) {
        preference = target < CORE_APP_NET_MAX_CONNECTIONS;
    } else if (resolution == CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL ||
               resolution == CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT) {
        t->reclaim_pending[i] = false;
    }
} else if (t->identity_directory_shared) {
    preference = core_app_identity_shared_lookup(
        t->identity_directory_shared, t->slot_key_ids[i], &target) &&
        target < CORE_APP_NET_MAX_CONNECTIONS;
} else {
    if (memcmp(t->identity_directory[i], t->slot_key_ids[i],
               sizeof(t->identity_directory[i])) == 0) {
        t->reclaim_pending[i] = false;
        continue;
    }
    for (u32 j = 0u; j < CORE_APP_NET_MAX_CONNECTIONS; ++j) {
        if (j == i || memcmp(t->identity_directory[j], t->slot_key_ids[i],
                             sizeof(t->identity_directory[j])) != 0) {
            continue;
        }
        preference = true;
        if (net_slot_reusable(t, j)) {
            target = j;
            break;
        }
    }
}
```

公共迁移代码保持 `net_slot_move(t, i, target)` 的 from/to 顺序；target==i 只清 pending，target 不可复用则等待。`CORE_APP_IDENTITY_REMOTE_PENDING` 和暂时 OVERLOAD 保持 pending，CAPACITY_FULL/CONTENT_CONFLICT 记录诊断后停止该身份的无效重试。

实际实现需保留当前 slot 查找和 World 异步关闭检查，不能在 move 后继续使用旧 slot 指针。close/release 在清 key/session 前调用 `core_app_identity_remote_cancel(key,session)`。本地目录记录和 reclaim 分支只在非远程模式运行。destroy 在 core reactor/manager 停止后销毁 Remote，并支持仅 Remote 已创建的部分状态。bootstrap/sync/destroy 通过 `core_app_identity_remote_stats` 输出规格第 12 节事件和计数，不记录 key_id、证书内容或凭据。

- [ ] **Step 5: 运行 GREEN 与既有目录回归**

Run: `ctest --test-dir build-aoi-net --output-on-failure -R '^(test_core_app_net_transport|test_core_app_target_contract|test_core_app_network_start_failure|test_core_app_network_shared_identity.*|test_core_app_network_world_slot.*)$' -j2`

Expected: 全部通过；两个本地目录和默认关闭行为不变。

- [ ] **Step 6: 提交**

```bash
git add engine/apps/core_app/core_app_net_transport.{h,c} \
  engine/apps/core_app/main.c engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_target_contract.cmake engine/CMakeLists.txt
git commit -m "core_app: integrate remote identity directory"
```

- [ ] **Step 7: 变异与恢复**

把 Remote bootstrap 移到 `break_net_reactor_start` 之后，冷启动测试必须观察到端口提前开放；再把 session 匹配从 close/cancel 中删除，迟到响应测试必须失败。恢复后重跑 GREEN 和 `git diff --check`。

---

### Task 9: 真实多进程恢复、缓存 Fuzz 与跨机器证据

**Files:**
- Create: `engine/tests/test_core_app_identity_directory_remote.py`
- Create: `engine/tests/fuzz_break_identity_directory_cache.c`
- Modify: `engine/tests/test_core_app_net_client.c`（仅在需要新增诊断时）
- Modify: `engine/CMakeLists.txt:5721-5820,8780`
- Modify: `docs/testing/cross_platform_matrix.md`
- Modify: `docs/design/core_app_integration.md`

**Interfaces:**
- Consumes: Task 5 服务、Task 8 core_app、现有 `test_core_app_net_client PORT REPORT world-slot EXPECTED_SLOT HOLD_FILE`。
- Produces: CTest `test_core_app_network_identity_directory_remote`、`test_core_app_network_identity_directory_recovery` 和缓存 fuzz 入口。

- [ ] **Step 1: 写必失败的进程场景**

Python 脚本使用 `subprocess.Popen`，日志写 WORK_DIR，不打印 keyring、私钥或环境变量值。核心进程管理与清理：

```python
import argparse
import os
from pathlib import Path
import subprocess
import time

parser = argparse.ArgumentParser()
parser.add_argument("--mode", choices=("remote", "recovery"), required=True)
parser.add_argument("--work-dir", type=Path, required=True)
parser.add_argument("--directory", type=Path, required=True)
parser.add_argument("--core-app", type=Path, required=True)
parser.add_argument("--net-client", type=Path, required=True)
args = parser.parse_args()
WORK_DIR = args.work_dir
WORK_DIR.mkdir(parents=True, exist_ok=True)
processes = []

def start(name, command, env=None):
    output = open(WORK_DIR / f"{name}.log", "wb")
    process = subprocess.Popen(command, cwd=WORK_DIR, env=env,
                               stdout=output, stderr=subprocess.STDOUT)
    processes.append((process, output))
    return process

def wait_file(path, timeout=15.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if path.exists():
            return
        time.sleep(0.05)
    raise TimeoutError(f"timed out waiting for {path.name}")

def start_client(name, port_file, identity, psk, expected_slot):
    env = os.environ.copy()
    env["CORE_APP_TEST_KEY_ID"] = identity
    env["CORE_APP_TEST_PSK"] = psk
    hold = WORK_DIR / f"{name}.hold"
    return start(name, [str(args.net_client), str(port_file),
                        str(WORK_DIR / f"{name}.report"), "world-slot",
                        str(expected_slot), str(hold)], env=env)

def run_identity_directory_scenario():
    if args.mode == "remote":
        execute_remote_steps()
    else:
        execute_recovery_steps()

try:
    run_identity_directory_scenario()
finally:
    for process, output in reversed(processes):
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
        output.close()
```

`execute_remote_steps` 严格按以下顺序实现，复用现有 `world-slot` 客户端写出的 `.initial`、`.ready` 和 `.progress` 报告：

1. 调 Task 5 证书生成器，写 A/B/C/D 测试 keyring 和 `1 level/10000 quit` 场景。
2. 启动带 `--initialize` 的独立目录，等待 directory port file。
3. core A 启动；设备 B 占槽 0、C 占槽 1、A 占槽 2，分别等待 `.initial/.ready`，确认目录首次形成 A→2；释放三个 HOLD_FILE 并等待进程退出。
4. core B 启动；设备 D 占槽 0、B 占槽 1、C 占槽 2；A 以预期偏好 2 启动，但必须先观察到 `.initial slot=3` 和至少 72 个 `.progress` 包，随后才释放 C。
5. 等 C 完全退出后，A 的 `.ready` 必须为 slot 2，`.initial` 仍为 slot 3，且 key_id 始终相同。释放其余客户端和两个 core，确认 port file 清理。
6. 比较两个实例的非网络模拟 trace 与离线运行；不得只检查目录文件而忽略真实设备 TLS+AUTH v2 和 World 迁移。

`execute_recovery_steps` 使用同一批 helper：目录在 durable commit 后、响应前由**测试编译域**故障退出；客户端以同 candidate 重试，revision 只增一次。目录正常重启后记录仍在；运行中停止目录，已认证设备和本地模拟继续；恢复后 FULL 收敛。容量终态在普通目录重启后无新增请求。

缓存 fuzz 生成有效 FULL/RESOLVE 序列与截断/错 epoch/错 revision/错 hash/缺记录变异，使用独立参考 map 验证 cache 永不删除或修改已确认身份，overlay 仅在合法 FULL 覆盖后减少。

- [ ] **Step 2: 运行 RED**

Run: `ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_network_identity_directory_(remote|recovery)$' && ./build-aoi-net/fuzz_break_identity_directory_cache --seed 97 --iterations 20000`

Expected: Step 1 已在 CMake 注册两个场景，`ctest -N -R identity_directory` 必须明确列出它们；脚本因偏好/恢复断言尚未实现而失败，fuzz 因目标或参考模型缺失而失败。禁止把 CTest 无匹配返回 0 当 RED 或通过。

- [ ] **Step 3: 实现场景并验证 GREEN**

两个场景设置 `TIMEOUT 180` 和 `network;snowflake;core_app;identity_directory` 标签。每个等待同时有期限和进度条件，不用固定 sleep 猜状态。所有 HOLD_FILE 在 finally 中释放，所有进程按 terminate→5 秒→kill 清理。

Run: `ctest --test-dir build-aoi-net --output-on-failure -R '^test_core_app_network_identity_directory_(remote|recovery)$' && ./build-aoi-net/fuzz_break_identity_directory_cache --seed 97 --iterations 20000`

Expected: 两场景实际执行通过，报告偏好、revision、恢复和 trace 断言；fuzz 退出 0。

- [ ] **Step 4: 执行 Fedora↔macOS 跨机器测试**

在临时目录构建与测试，使用环境变量提供主机和账户，任何命令都不得 `echo`、写入日志或提交这些值。先确认工具：`which ssh sshpass rsync cmake ctest`。

1. 用 `SSHPASS="$MACOS_KEY" sshpass -e ssh "$MACOS_USERNAME@$MACOS_HOST"` 执行远端命令；`MACOS_HOST` 由本机环境提供，StrictHostKeyChecking 使用用户既有 known_hosts，不关闭主机密钥检查。
2. 用同一认证方式经 rsync 传输当前 Git archive，不传输整个构建目录或本地凭据。
3. 在 macOS 原生配置 Snowflake+headless 构建，执行 wire/cache/client/store/server 测试。
4. Fedora 启动目录和一个 core_app，macOS 启动第二个 core_app；目录地址使用 Fedora 实际测试网卡地址，证书 SAN 在临时生成时加入该地址。设备客户端分别连接两个实例，执行与场景 A 相同的偏好和占用断言。
5. 交换目录宿主到 macOS，再执行一次客户端与持久化测试。原始日志只保留脱敏路径、测试结果和计数。

Windows 先执行现有 CI/原生可用的 wire、cache 和客户端构建，再尝试到 POSIX 目录的 mTLS。账户同样只从 `WINDOWS_USERNAME`、`WINDOWS_KEY`、`WINDOWS_IP` 读取。无法连接时在 `docs/testing/cross_platform_matrix.md` 记录精确构建命令、待运行场景和阻塞原因，不标 PASS。

- [ ] **Step 5: 追加文档并提交**

`core_app_integration.md` 追加实际命令、进程拓扑、trace 断言、故障结果和平台边界；`cross_platform_matrix.md` 追加 Fedora/macOS/Windows 每一步和未执行项。提交场景及文档：

```bash
git add engine/tests/test_core_app_identity_directory_remote.py \
  engine/tests/fuzz_break_identity_directory_cache.c \
  engine/tests/test_core_app_net_client.c engine/CMakeLists.txt \
  docs/testing/cross_platform_matrix.md docs/design/core_app_integration.md
git commit -m "test: verify remote identity directory recovery"
```

- [ ] **Step 6: 端到端变异与恢复**

让服务端在已有 key 时错误采用后到的 candidate，远程场景必须出现两个实例偏好不一致；让恢复路径在响应前重复新增，revision 断言必须失败。恢复后重跑两个场景、缓存 fuzz 和 `git diff --check`。

---

### Task 10: 独立评审、Sanitizer、全量回归与交付

**Files:**
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/security_threat_model.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/testing/cross_platform_matrix.md`
- Modify: `docs/superpowers/specs/2026-12-02-remote-identity-directory-design.md`（只追加实现记录）
- Modify: `.github/workflows/`（仅当新目标未被既有构建清单覆盖时）

**Interfaces:**
- Consumes: Task 1–9 的全部实现和证据。
- Produces: 可推送的 master、完整实现记录、独立评审结论和新提交 CI 收据。

- [ ] **Step 1: 独立代码评审**

调度未参与实现的 coder 子代理，输入规格、计划和 `git diff origin/master...HEAD`，重点审查 epoch→业务→发送、storage unknown、base/overlay、冷启动、session 生命周期、背压和测试 seam 泄漏。Blocker/Major 必须先写回归测试再修复并重跑；不得用解释代替修复。

- [ ] **Step 2: 普通 focused 与全量验证**

```bash
cmake --build build-aoi-net -j2
ctest --test-dir build-aoi-net --output-on-failure \
  -R 'identity_directory|test_break_net_registry|test_break_net_adapter|test_break_session|test_break_net_tls|test_core_app_net_transport' -j2
ctest --test-dir build-aoi-net --output-on-failure -j2
```

Expected: focused 全部通过；全量 0 失败，条件 skip 单独记录。若测试数变化，使用 `ctest -N` 统计实际注册数，不沿用旧 529 数字。

- [ ] **Step 3: ASan+UBSan、TSan 与 fuzz**

```bash
cmake --build build-aoi-asan -j2
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan --output-on-failure \
  -R 'identity_directory|test_break_net_registry|test_break_net_adapter|test_break_session|test_core_app_net_transport' -j2
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/fuzz_break_identity_directory_wire --seed 97 --iterations 20000
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/fuzz_break_identity_directory_cache --seed 97 --iterations 20000
cmake --build build-aoi-tsan -j2
TSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-aoi-tsan --output-on-failure \
  -R '^(test_break_net_registry|test_break_net_adapter|test_break_session|test_break_identity_directory_wire|test_core_app_identity_directory_store|test_core_app_identity_directory_server|test_break_identity_directory_client|test_break_identity_directory_cache|test_core_app_identity_remote|test_core_app_net_transport)$' -j2
```

Expected: 指定目标全部通过、无诊断。真实 core_app/Lua 若仍触发已记录 TSan 限制，单独保留，不写成进程级 TSan 通过，也不从普通/ASan 结果推断。

- [ ] **Step 4: 追加实现与安全文档**

实现记录必须列出实际提交、公开接口、默认关闭、TLS 配置、缓存不变量、恢复语义、测试计数、真实跨机器结果和未覆盖边界。安全文档明确完全受信写者风险、专用 CA、直接签发叶子证书、重启轮换、无连接租约。缺口文档只关闭“跨机器单写者不可变偏好目录”，保留服务发现、多副本、租约、回收、状态交接和 Windows 强持久化服务端。

```bash
git add docs/Implementation_Status.md docs/design/core_app_integration.md \
  docs/design/security_threat_model.md docs/cross_engine/missing_capabilities.md \
  docs/testing/cross_platform_matrix.md \
  docs/superpowers/specs/2026-12-02-remote-identity-directory-design.md \
  .github/workflows
git commit -m "docs: record remote identity directory delivery"
```

- [ ] **Step 5: 同步、最终检查和推送**

```bash
git diff --check
git status --short --branch
git fetch origin
```

若 `origin/master` 前进，使用 `git merge origin/master` 保留双方有效改动并解决冲突，随后重新执行 Step 1–4 中受影响的验证。不得强推或丢弃他人提交。最终：

```bash
git push origin master
which gh
gh run list --commit "$(git rev-parse HEAD)" --limit 20
```

检查主 CI、windows-d3d12 和适用兼容工作流；使用新 run ID 记录结果。runner 在日志前取消与代码失败分开记录，旧提交 success 不得替代新提交。将实际 CI 收据追加到 `docs/design/core_app_integration.md` 和 `docs/testing/cross_platform_matrix.md`，以 `docs: record remote identity ci results` 单独提交并推送；若有代码失败，先回到对应任务做 RED 修复和完整受影响验证。

## Plan Self-Review Traceability

- 规格第 4 节 registry/epoch：Task 1–2。
- 规格第 5 节配置：Task 5、8。
- 规格第 6 节协议/hash：Task 3。
- 规格第 7 节缓存：Task 7、9。
- 规格第 8 节持久化：Task 4、9。
- 规格第 9 节服务与背压：Task 2、5。
- 规格第 10 节客户端/core_app：Task 6–8。
- 规格第 11–12 节安全与诊断：Task 5–8、10。
- 规格第 13 节 TDD/平台/交付：各任务 RED/GREEN/变异及 Task 9–10。
- 规格第 14 节非目标和后续边界：Task 10 文档保留，不实现额外系统。
