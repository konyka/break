# Runtime Asset Streaming 设计

## 1. 文档定位与状态词汇

本文是 Stage 2 的设计文档，不是实现报告，也不改变源码或 CMake。目标是定义资源流式运行时如何接入现有 ECS snapshot/schema/delta/AoI/replication/fragment 与 `break_net/session` 边界，并在这些边界正式化之后接入 PAL/Thread/Task/Message/IO/VFS/Profiler Runtime Core。

文中状态严格区分：

所有接口方向都保持“设计目标/未实现”；本文不要求 Stage 2 已有 Lua VM 或 Lua facade。Asset/HotReload 的跨文档状态/结果集合统一为 `LOADING`、`VALIDATING`、`COMMITTED`、`FAILED_KEEP_OLD`、`CANCELLED`、`TIMEOUT`、`OOM`。

- **当前已有**：源代码和测试已经存在，并可由真实文件/target 证实。
- **focused/test-only**：存在实现或测试，但尚未进入正式 `engine` runtime target，不能作为生产集成。
- **设计目标**：本文定义的接口、队列、生命周期和验收要求，尚未实现。
- **未实现/不承诺**：明确不属于本设计当前交付范围的能力。

Stage 2 的顺序是硬约束：先把网络复制和资源请求的 target、线程、所有权边界正式化，再实现 Runtime Core。资源系统不能通过网络 callback 直接改 World、Lua、UI、RHI，也不能因加入资源请求而把 focused network 源码隐式变成生产库。

## 2. 真实现状与证据

### 2.1 资源基础设施

当前 `engine` static library 在 `engine/CMakeLists.txt:387-471` 已包含：

- `src/asset/asset.c`
- `src/asset/async_loader.c`
- `src/asset/decode_pipeline.c`
- `src/asset/hotreload.c`
- `src/asset/vfs.c`
- `src/asset/mipmap_stream.c`
- `src/platform/filewatch.c` / `filewatch_backend.c`
- `src/task/task.c`
- `src/core/profiler.c`

这些是当前已有的正式 `engine` 源文件，但“已有异步 loader”不等于“完整 Runtime Asset Streaming contract 已实现”。

现有接口和限制：

- `engine/src/asset/vfs.h:5-12` 定义 16 个 mount、260 字节路径和 128 MiB `VFS_MAX_FILE_BYTES`；支持 DIR/PAK mount，PAK 共享文件游标由 `VFS::pak_lock` 串行化（`vfs.h:42-60`）。
  - 2026-10-30 补充：`vfs_enumerate_pak(vfs, fn, user)` 会逐个访问每个 PAK 挂载里 `vfs_open` 能读到的条目，顺序是挂载顺序加归档内顺序。挂载时被拒的条目（名字越界、没有终止符、数据超出文件末尾）会在 entry 表中标记 `name_offset = UINT32_MAX` 并跳过。回调返回 false 时停止。测试：`test_vfs` 的 `vfs_enumerate_pak_lists_valid_entries_only`。
  - 2026-10-30 补充：`vfs_pak_write(path, sources, count)` 用来写出 `vfs_mount_pak` 可读的归档。写入流程是先写 `<path>.tmp`，flush 后再 rename，失败不会在 `path` 留下半成品。重名、空名、NULL 数据配非零 size、超过 4096 条、32 位偏移溢出都会被拒绝。零条目是合法的空归档。测试：`vfs_pak_write_round_trips_through_mount`、`vfs_pak_write_rejects_bad_input_without_leaving_a_file`。
  - 2026-10-30 补充：离线工具链是 `tools/packer`（目录→pak）加 `tools/verify_pak`。verify_pak 原来只做单向检查（源文件都在包里且字节一致），现在加了反向检查：用 `vfs_enumerate_pak` 遍历包内条目，源目录里没有对应文件就判失败，并输出 `N pak entries`。CTest `test_packer_roundtrip` 会真正跑这两个工具，覆盖新包通过、源文件删除后被抓到、内容修改后被抓到三种情况。
  - 2026-10-30 补充：packer 加固了三处。(1) 两个输入映射成同一个 pak 名时直接报错退出；之前会写出重复条目，而 `vfs_open` 只会返回其中一个。(2) 超过 4096 个文件时报错退出；之前多余的文件会被静默丢弃。(3) 先写 `<out>.tmp`，flush 和 close 都成功后再 rename 覆盖（Windows 用 `MoveFileExA(REPLACE_EXISTING)`）；失败时删除临时文件，原有的 pak 保持不变。以上三点都写进了 `test_packer_roundtrip`。
- `engine/src/asset/async_loader.h:38-87` 定义异步全文件、range、priority、texture decode 请求；完成 callback 由 `async_loader_tick()` 在主线程派发。
- `engine/src/asset/async_loader.c:16-25` 当前 pending heap 为 256，request slot 为 1024，completion queue 为 1024；legacy compatibility loader 在队列满时会等待消费者，这是当前实现事实，不是 Runtime Core formal facade 合同。
- `engine/src/asset/decode_pipeline.c:12-14,227-249` 当前有 2 个 decode worker 和 256 项输入队列；输入队列满时提交失败，调用方释放 raw bytes。
- `engine/src/asset/mipmap_stream.h:19-27,69-87` 当前最多 1024 个 texture、每个最多 16 个 mip、64 个 request context slot；`mipmap_stream.c:321-411` 按可见覆盖率、预算和 eviction 发起 range load，完成回调在主线程执行 GPU upload hook。
- `engine/src/asset/hotreload.h:5-36` 当前以同步 `poll` 的 watcher + RHI target callback 形式存在；它没有版本化 commit、失败保留旧资源或统一 request graph 语义。
- `engine/src/platform/filewatch.h:5-60` 当前 watcher 有 64 个直接 watch entry，并另有递归 `FileWatch` structured event API；事件没有进入统一 Runtime Message queue。
- `engine/src/core/profiler.h:4-19,55-101` 当前 profiler 支持每线程 tid、最多 32 线程、120 帧 ring 和 Chrome trace 导出；它可作为设计目标的 telemetry sink，但还不是 asset-streaming 专属指标合同。

### 2.2 ECS/网络复制边界

ECS 和网络切片的事实来源是 `docs/design/ecs_snapshot_replication_aoi.md`、`docs/design/session_protocol.md`、`docs/design/snowflake_c11_adapter.md`，并由 `docs/Architecture_Overview.md:482-506` 与 `docs/Implementation_Status.md` 的最新条目交叉记录。

- **正式可选库当前已有（2026-10-22 Tasks 1-2 交付 target，未链入 engine/demo）**：`replication_schema.*` 的 deterministic POD schema/hash；`world_snapshot.*` 的 LogicThread 构建、generation-aware entity identity、owned immutable bytes；`world_delta.*` 的 immutable diff、base/schema/tick validation、staging + atomic replace；`break_aoi.*` 的 deterministic enter/stay/leave；`break_replication.*` 的 Real/Ghost/baseline/dirty/destroy/dormant 与预算；`break_replication_fragment.*` 的有界分片、乱序重组、duplicate/conflict、FNV-1a 完整性检查。
- **target 证据**：`engine/CMakeLists.txt:313-324` 的正式可选 `break_ecs_replication` 承载 snapshot/schema/delta 源（test-only fault-injection 变体 `break_ecs_replication_test` `:3235-3249` 供 `test_ecs_replication`）；`engine/CMakeLists.txt:326-333` 的正式可选 `break_replication_core` 承载 AoI/replication/fragment 源；`engine/CMakeLists.txt:362-377` 在 `BREAK_ENABLE_SNOWFLAKE=ON` 时生成正式可选 `break_net`（独立于 `ENGINE_BUILD_TESTS`），并且 `engine_demo`/`dxx_break` 不链接它。
- **线程事实**：LogicThread 独占可变 World/ECS/schema/Real/Ghost/apply；snapshot/delta/AoI 消费者只读 owned immutable values；网络 callback 只验证、复制、入 bounded queue，不访问 World/ECS/Lua/UI/RHI。`BreakSessionManager` 是同一 LogicThread 串行拥有的非线程安全对象。
- **仍未实现**：正式 `engine` runtime/session integration、snapshot publication service、wire-level schema/tick negotiation、fragment timeout/eviction scheduler、加密认证、authority handoff、client prediction/rollback、Lua/editor/network logic integration。

资源请求只能引用这些边界提供的 stable asset identity 和 snapshot data，不能绕过边界在网络线程或 worker 中消费 World 指针。

## 3. 设计原则与分层

### 3.1 目标分层

```mermaid
flowchart TB
    APP[Application / C++11 Framework]
    GT[LogicThread / C11 Runtime Coordinator]
    ECS[ECS snapshot/schema/delta/AoI/replication boundary]
    NET[break_net/session boundary]
    AS[Asset Stream Service]
    CORE[Runtime Core: PAL Thread Task Message IO VFS Profiler]
    RHI[RHI owner thread / render upload command]
    FS[DIR/PAK/remote content source]
    APP --> GT
    GT --> ECS
    GT --> AS
    AS --> CORE
    CORE --> FS
    AS --> RHI
    NET -->|owned request/event| GT
    ECS -->|asset refs in owned snapshot/delta| AS
```

Runtime Core 提供机制，不拥有 logic World。Asset Stream Service 编排 manifest/identity、优先级、range/decode/residency 和 RHI upload；ECS/replication 只提供资源引用与版本事件；Session/network 只提供有界 owned command/event。

### 3.2 语言与 ABI 边界

- **C11**：`engine/` runtime core、asset service、PAL、Thread、Task、Message、IO、VFS、Profiler、ECS/network public contracts。示例类型统一使用项目 `u8/u16/u32/u64/usize`（定义见 `engine/src/core/types.h`）；公共对象使用 opaque pointer、显式 `bool`/error enum、caller-visible ownership；不依赖异常、RTTI、模板、隐式析构或 C++ ABI。
- **C++11**：`framework/`、`BaseApplication`、editor/application orchestration。C++ 只能通过 C11 opaque API 和显式 command/message 接入，不能把 C++ 对象指针放入跨线程消息、snapshot、delta、网络 payload 或 VFS cache。
- **Lua**：唯一计划中的 runtime scripting language。Lua 只在明确的 LogicThread Lua facade 上运行，后续由 Stage 3 定义；Lua 不直接获得 `World *`、RHI handle、socket、worker queue、VFS internal pointer 或 allocator ownership。Asset API 对 Lua 暴露 request/status/metadata/owned result 的受限 C facade，不暴露内部线程同步原语。
- **跨语言 ownership**：C11 API 返回的 buffer 必须配对 release API；C++/Lua wrapper 不可自行 `free` C11-owned memory。callback 只在文档声明的线程调用，payload 只在 callback 期间有效，除非 API 明确交付 owned handle。

## 4. 目标接口方向

以下是设计方向，不代表当前头文件已经存在。Asset/HotReload formal facade 的状态/结果至少覆盖 `LOADING`、`VALIDATING`、`COMMITTED`、`FAILED_KEEP_OLD`、`CANCELLED`、`TIMEOUT`、`OOM`；这些是局部状态，必须映射到 Runtime coordinator 的全局生命周期。

### 4.1 Asset identity 与 manifest

```c
typedef struct BreakAssetStream BreakAssetStream;
typedef struct BreakAssetRequest BreakAssetRequest;
typedef struct BreakAssetBlob BreakAssetBlob;
typedef struct BreakAssetCompletion BreakAssetCompletion;
typedef u64 BreakAssetRequestHandle;
typedef u64 BreakAssetGeneration;

typedef struct {
    u64 content_id;            /* content-addressed identity, not RHI handle */
    u32 type;
    u32 version;
    u64 byte_size;
    u32 flags;
    const char *vfs_path;       /* borrowed during submit only */
} BreakAssetKey;

typedef enum BreakAssetResult {
    BREAK_ASSET_OK = 0,
    BREAK_ASSET_QUEUED,
    BREAK_ASSET_OVERLOAD,
    BREAK_ASSET_INVALID,
    BREAK_ASSET_CLOSED,
    BREAK_ASSET_NOT_FOUND,
    BREAK_ASSET_STALE,
    BREAK_ASSET_CANCELLED,
    BREAK_ASSET_TIMEOUT,
    BREAK_ASSET_OOM,
    BREAK_ASSET_IO_FAILED,
    BREAK_ASSET_DECODE_FAILED,
    BREAK_ASSET_COMMIT_DEFERRED,
    BREAK_ASSET_FAILED_KEEP_OLD
} BreakAssetResult;

typedef enum BreakAssetCompletionState {
    BREAK_ASSET_COMPLETION_QUEUED = 0,
    BREAK_ASSET_COMPLETION_LOADING,
    BREAK_ASSET_COMPLETION_VALIDATING,
    BREAK_ASSET_COMPLETION_COMMITTED,
    BREAK_ASSET_COMPLETION_FAILED_KEEP_OLD,
    BREAK_ASSET_COMPLETION_CANCELLED,
    BREAK_ASSET_COMPLETION_TIMEOUT,
    BREAK_ASSET_COMPLETION_OOM
} BreakAssetCompletionState;

struct BreakAssetCompletion {
    BreakAssetRequestHandle request;
    BreakAssetGeneration generation;
    BreakAssetCompletionState state;
    BreakAssetResult result;
    BreakAssetBlob *blob; /* owned by completion until release */
    u64 content_id;
    u32 asset_type;
    u32 asset_version;
};

BreakAssetResult break_asset_request(BreakAssetStream *,
                                     const BreakAssetKey *,
                                     u32 priority,
                                     u64 deadline_frame,
                                     BreakAssetRequestHandle *out_request);
BreakAssetResult break_asset_cancel(BreakAssetStream *, BreakAssetRequestHandle request);
BreakAssetResult break_asset_poll(BreakAssetStream *, BreakAssetCompletion *out);
void break_asset_completion_release(BreakAssetCompletion *completion);
void break_asset_request_release(BreakAssetStream *, BreakAssetRequestHandle request);
```

实现时应优先采用 stable content identity + manifest metadata，而不是把当前 `RHITexture.index` 当跨线程/跨进程 identity。`asset.h:102-149` 的 `SceneResource` 已有 `guid/type/ref_index/path` 形状，可作为离线 scene manifest 的证据；但 `guid` 当前是场景序列化身份，不自动等价于已签名 manifest 或网络认证。

Manifest 必须在提交时验证 type、size、range、alignment、依赖和版本；路径必须经过 VFS canonicalization，禁止 `..` 越界、NUL 截断和未授权 mount。request handle 由 stream 分配，使用 opaque `u64` token（实现必须含 generation，防止 slot reuse）；submit 成功后 stream 持有 request ownership，poll 将一次 completion ownership 转移给调用方，调用方必须调用 `break_asset_completion_release`。cancel/release 只释放调用方持有的 request reference，不能使已发布 completion 的 blob 失效；stream destroy 前必须拒绝新 request、完成/取消所有 handle，并保留可重试的 live ownership。content hash/签名、远程下载和在线更新属于 Stage 5，当前设计只保留验证插槽，不声称已有安全更新。

### 4.2 Queue 与 completion API

设计目标使用显式 bounded queues。Runtime Core facade 满载统一非阻塞返回 `BREAK_RUNTIME_OVERLOAD`；现有 async loader/compatibility API 的等待或其他行为保持独立，不因文档契约改写。Network/IO/Audio/RHI 热路径禁止 inline，completion wait 必须可被 deadline/shutdown 打断。Asset request/result 状态方向为 `LOADING -> VALIDATING -> COMMITTED`，失败为 `FAILED_KEEP_OLD`，取消为 `CANCELLED`，deadline 为 `TIMEOUT`，分配失败为 `OOM`；这些仍是设计目标/未实现。Asset manifest 与 blob 使用独立预算，16 MiB 只表示单 assembly 上限，不是 blob 上限。

| 队列 | 所有者/生产者 | 消费者 | 初始容量目标 | 满时行为 |
|---|---|---|---:|---|
| request ingress | LogicThread/C++/Lua facade | Asset coordinator | 256 | 返回 `OVERLOAD`，不阻塞调用者 |
| IO work | coordinator | IO workers | 256 | 保留 request 为 `QUEUED`，按 priority/backpressure 拒绝新请求 |
| decode work | IO workers | decode workers | 256（与当前 `DECODE_INPUT_CAP` 对齐） | 释放 raw ownership，request `FAILED_OVERLOAD` |
| completion | IO/decode workers | LogicThread tick | 1024（与当前 `ASYNC_QUEUE_SIZE` 对齐） | 生产者等待不可接受；设计目标是预留 credit 或 fail request，禁止覆盖未消费槽 |
| GPU upload command | LogicThread/asset completion | RHI/render owner | 256 | 低优先级请求降级/延迟；不可在 worker 直接调用 RHI |
| network asset command | LogicThread replication/session | network adapter | 256（与 `BreakNet` outbound queue 对齐） | 返回 overload；不阻塞 LogicThread |

容量是可观测 contract，不是“建议值”。每项应能查询 current/depth/high-water/rejected。禁止无界 malloc 链表作为 backpressure 替代。优先级只决定有界队列内服务顺序，不允许低优先级请求无限饿死高优先级之外的公平性；设计目标是按 frame budget 和 aging 做有限 aging。

当前 legacy async loader 的 completion queue 在满时会通过 CAS/yield 等待消费者（`async_loader.c:168-197`）；这是 compatibility 行为，不是 formal facade 语义。Runtime Message/IO facade 必须非阻塞返回 `BREAK_RUNTIME_OVERLOAD`，Network/IO/Audio/RHI 热路径禁止 inline 或等待；迁移前需定义 shutdown 可打断的取消、请求 deadline 和 credit/reject 结果。

### 4.3 IO/VFS 方向

IO worker 只拥有 request 的 immutable path/range copy 和临时 bytes。VFS 由 Asset Stream 创建/注入，mount table 生命周期长于所有 IO workers。DIR/PAK read 必须统一经过 `vfs_open/read/close`；PAK 的共享 FILE cursor 只能由 VFS 内部 lock 保护，不能把 `FILE *` 泄漏给 worker。

建议按三层数据流实现：

1. **Read**：从 VFS 按 bounded range 读入 IO-owned buffer；检查 offset+length、最大文件和 request generation。
2. **Decode/parse**：对需要解码的类型转移 buffer ownership 到 decode queue；decoder 产生 typed CPU blob 或 failed result，不持有 VFS file。
3. **Publish/upload**：completion 由 LogicThread 消费；创建/替换 RHI resource 的命令只能进入 RHI owner queue。旧版本在新版本完全验证并完成 GPU fence 前保持可用。

当前 `mipmap_stream` 的 range contract（`mipmap_stream.h:93-115`）可作为纹理 streaming 的 focused 先验：resident bytes 先 reserve、失败释放 reservation、stale completion 用 request ID 丢弃、budget 超限先 eviction。但它假设 raw mip chain、RGBA8 和宿主 upload callback；通用 Runtime Asset Stream 不能把这个假设扩展成所有 asset type。同步的 `mipmap_stream_force_level` 最多等待 `MIPMAP_STREAM_FORCE_TIMEOUT_US`（5 秒墙钟时间），超时或加载失败都返回 false；当前只有测试调用它，帧循环不能使用。

**已交付事实（2026-10-23，Task 5）**：正式可选 `runtime_core`（仍不链入 `engine`/`engine_demo`/`dxx_break`）交付了本节 IO/VFS 方向的第一切片：`engine/src/runtime/runtime_io.h/.c` 是 module-level 单例 formal IO facade（brief 的 request API 不携带 context 指针），VFS 以借用指针注入（mount table 生命周期长于全部 IO worker），IO worker 是正式 `BreakRuntimeThread`（`runtime_thread.h/.c`，包装 `platform_thread.h` 且公共头不暴露任何 OS handle）。每个 request 获得恰好一个 owned completion（`BreakRuntimeOwnedMessage`，kind=`BREAK_RUNTIME_IO_COMPLETION_KIND`，payload = wire header + 文件字节，byte budget `BREAK_RUNTIME_IO_MAX_FILE_BYTES` 默认 16 MiB 且仍需装入 message budget，超限 → FAILED/OVERLOAD completion）；`poll_completion` 非阻塞、`wait_completion` 可被 deadline（`BREAK_RUNTIME_TIMEOUT`，不消费 completion，可重试）与 shutdown（`BREAK_RUNTIME_CLOSED`）打断；submit 满载非阻塞返回 `BREAK_RUNTIME_OVERLOAD`（双闸门：live request 计数 + pending ring 物理占用；released-but-queued 的 request 在 claim/drain 前仍占 ring 槽位，绝不等待容量、绝不覆盖活槽位）；cancel 推进 request generation 并自行发布 CANCELLED completion（completion 先于任何状态变更构建，OOM 时 request 完全不变、不产生 stranded half-cancel），worker 迟到结果按 stale generation 丢弃并释放自有 bytes（stats 计数）；`shutdown(timeout_ms)` 按「关闭 admission → drain 队列（queued request 发布 CANCELLED completion）→ 有界 stop/join worker」执行，worker 超时返回 `BREAK_RUNTIME_TIMEOUT` 并保留 live ownership，可重试。facade 没有任何 callback，因此「IO worker 不调用 LogicThread callback」在结构上成立。兼容 loader（`async_loader.c` 含其 completion 队列等待行为）保持独立，formal facade 不调用它。range request、decode 队列、typed blob、manifest、RHI upload command 仍为设计-only。

**读取上限、deadline 时钟与等待预算复核（2026-12-13）**：completion message 的 payload 是 32 字节 wire header（`BREAK_RUNTIME_IO_COMPLETION_HEADER_BYTES`）加文件字节，必须装入 `BREAK_RUNTIME_MAX_MESSAGE_PAYLOAD`。worker 现在按 `BREAK_RUNTIME_IO_MAX_READ_BYTES`（取 `BREAK_RUNTIME_IO_MAX_FILE_BYTES` 与「message 预算 − header」二者较小值；默认 16 MiB − 32 字节）检查文件大小，超限直接得到 FAILED/OVERLOAD completion；此前大小在 16 MiB 以内、但距上限不足 32 字节的文件会在构建 completion 时失败，误报为 FAILED/OOM。`deadline_ns` 在所有平台（含 MSVC UCRT 与 MinGW-w64）都按 `timespec_get(TIME_UTC)` 比较；此前 Windows 用开机以来的 QueryPerformanceCounter 计时，UTC deadline 永远不会到期。`wait_completion` 在进入循环前只计算一次绝对等待截止时间（POSIX 用 TIME_UTC，与 condvar 默认时钟一致；Windows 用单调的 GetTickCount64），其他 request 的完成广播或虚假唤醒不再延长等待。测试：`test_runtime_io` 的 `io_read_limit_accounts_for_completion_header`、`io_utc_deadline_expires_on_gated_request`、`io_wait_deadline_not_extended_by_other_completions`。

**空文件边界复核（2026-11-23）**：整文件字节加载不再把合法空资源当成失败。`vfs_read_all` 对目录和 PAK 中的零字节文件返回可由 `free()` 释放的非空 owned buffer，同时令 `out_size` 为零；缺失文件或分配失败仍返回 NULL 并清零长度。兼容 loader 的 raw full-file 请求据此交付一次 `(non-NULL, 0)` 成功回调，分发后槽位按原契约回收；formal Runtime IO 发布 `COMPLETED/OK`、`byte_size=0`、`bytes=NULL` 的 completion。`malloc(0)` 的平台相关空指针不再决定读取是否成功。纹理解码、reload 的“空内容无效并保留旧版本”以及 range 校验均不因此放宽。回归 `test_vfs` 37/37、`test_async_loader` 18/18、`test_runtime_io` 21/21，红测、双后端完整矩阵及尚未执行的平台边界见 `docs/Implementation_Status.md` 的本日复核。

验证（2026-10-23，Task 5）：`test_runtime_io` 16/16（thread start/stop timeout/owner completion、owned completion bytes、cancel-before-start、stale generation drop、queue overload、release-queued-at-full-ring 与 cancel-completion OOM 回归、deadline/shutdown 打断 completion wait、fork 子进程 double-release abort、alloc 故障注入），normal/ASan+UBSan/TSan 三树各 4/4，TSan 连跑 10 次零报告。

### 4.4 RHI 与 resource lifetime

- RHI handle 只能由 RHI owner thread 创建、更新、销毁；asset worker 不得调用 `rhi_*`。
- LogicThread 收到 decoded blob 后提交 `AssetGpuUploadCommand`，其中只包含 copied/owned bytes、asset generation、目标 descriptor 和 fence policy。
- upload 成功后，LogicThread 在下一安全 publication point 切换 `AssetView`；旧 GPU resource 由 fence/retire queue 延迟释放。
- upload 失败保持旧资源，记录可诊断错误；第一次加载失败返回 placeholder/failed，不伪造 ready。
- `hotreload_pipeline_*`/`hotreload_texture_*` 当前 callback 形式只能作为 adapter；设计目标增加 staged candidate、validation、atomic swap、old-version retention 和 bounded retry。

## 5. 与 ECS、AoI、replication、fragment、session 的数据流

### 5.1 正常本地/场景流

```mermaid
sequenceDiagram
    participant G as LogicThread
    participant E as ECS snapshot/AoI/replication boundary
    participant A as Asset coordinator
    participant I as IO/decode workers
    participant R as RHI owner
    G->>E: complete structural barrier
    G->>E: build immutable snapshot / read asset refs
    G->>A: submit content_id + manifest metadata
    A->>I: bounded read/decode work
    I-->>G: owned completion via message queue
    G->>R: upload command with generation/fence
    R-->>G: upload complete / failure
    G->>E: publish AssetView reference at frame boundary
```

Snapshot build 仍必须由 LogicThread 在结构屏障后执行；资源 service 只读 snapshot 中已经 deep-copied 的 deterministic data。资源引用若放进 replicated component，schema 必须把它作为稳定 POD/content ID 处理；pointer-containing、derived cache、RHI handle 不得进入 `BREAK_SCHEMA_FLAG_RAW_BYTES` snapshot policy（现有约束见 `ecs_snapshot_replication_aoi.md:74-78`）。

### 5.2 AoI 进入/离开与资源优先级

AoI `enter` 可提升相关 asset request 优先级，`stay` 维持或按可见性/距离更新，`leave` 取消尚未开始的低优先级请求或允许已进入 decode 的 request 完成后丢弃。AoI worker 只产生 deterministic scope result；它不直接触碰 Asset Stream mutable cache。LogicThread 负责把 scope result 转成 request commands，因此取消和 generation 都在单一 owner 上串行化。

资源系统不把 AoI 当作权威安全策略：远端客户端传来的 asset request 仍需 session/auth/manifest policy 验证。当前 Session 只做 envelope/registry/state/handler 边界，没有 player authentication backend（`session_protocol.md:15-19`），故不能声称网络资源授权已实现。

### 5.3 Delta/fragment/session 网络流

设计目标的数据流是：

```text
BreakNet callback
  -> validate envelope + copy bounded owned payload
  -> 256-item event queue
  -> LogicThread poll_adapter/apply
  -> validate session and asset command schema
  -> Asset request queue
  -> IO/decode/upload
```

反向发布若需要远端资源 manifest/delta：

```text
LogicThread-owned asset manifest event
  -> replication/message encoder
  -> optional fragmenter (<=64 KiB transport payload, <=16 MiB reassembly budget)
  -> BreakNet outbound queue (256)
  -> Snowflake reactor
```

`break_replication_fragment` 当前只做 transport-independent payload fragmentation/reassembly，checksum 是 FNV-1a integrity 而非 authentication；其没有 timeout/eviction。设计目标的 asset manifest/download protocol 必须在 fragment reassembly 外层增加 request ID、content ID、schema/version、deadline、bounded timeout/eviction 和认证策略；这些尚未实现，不能直接复用 fragment API 就宣称安全下载。

网络线程不能直接启动 IO request，因为 request coordinator 的 owner、quota、Lua/editor policy 和 cancel generation 都属于 LogicThread/runtime coordinator。网络线程只产生事件；LogicThread 批量 poll 后再提交。

## 6. 线程所有权、shutdown 与 failure

### 6.1 所有权表

| 对象 | 唯一 owner | 允许读取者 | 禁止行为 |
|---|---|---|---|
| mutable Asset registry/request map | Asset coordinator（LogicThread） | immutable query snapshot | worker 直接写 map |
| VFS mount table | Runtime coordinator | IO workers via VFS API | worker destroy/mount concurrently |
| request bytes | queue stage owner | next stage after ownership transfer | 双方同时 free |
| decode result | completion queue until poll | LogicThread after poll | callback 外借用 result |
| CPU asset view | LogicThread/asset cache | read-only consumers via retained view | worker 原地替换 published view |
| RHI resource | RHI/render owner | opaque read-only handles | IO/decode/LogicThread 直接 destroy |
| World/ECS/schema/Real/Ghost | LogicThread | owned immutable snapshot readers | network/asset worker mutation |
| Session manager | one LogicThread owner | none without command API | callback/worker 调用 |
| Lua VM | Lua/LogicThread owner | none | asset/network/RHI worker调用 |

### 6.2 Stop 顺序

Asset shutdown 由 `runtime_overview.md` 的唯一 Runtime coordinator 编排；全局状态和顺序不在本节重复。Asset 的 `LOADING/VALIDATING/COMMITTED/FAILED_KEEP_OLD/CANCELLED/TIMEOUT/OOM` 只是局部状态。局部动作是：admission quiesce 后拒绝新 request；停止 watcher/IO/decode producer；关闭 asset queues 并发布 watermark；在 coordinator 的 drain deadline 内 poll completion；取消可取消 request，保留不可取消 decode/upload 的 ownership；在 `STOPPING` join 已停止 admission 的 IO/decode workers；将 RHI upload/fence retire 与 live ownership 交回 coordinator。Asset 不自行 destroy Network/RHI/PAL/VFS，也不发布全局 `STOPPED`。

Timeout 保留资源并由同一 coordinator retry；失败只保留诊断、cleanup 和安全 retry，不重新开放普通 admission。

现有 `async_loader.c:454-514` 与 `decode_pipeline.c:387-435` 已体现“在锁下发布 running=false + broadcast、join 后清理”的重要原则；新 Runtime Core 应沿此原则，并禁止像当前 process-stable primitive workaround 那样由各子系统各自隐藏生命周期。任何 worker join、GPU fence wait 或 Snowflake stop 都不得在持有会被 callback 反向获取的 lifecycle lock 时执行。

Stop deadline 到期时必须返回明确的 `TIMEOUT`，保留 live ownership，禁止 free 后让迟到 worker 访问已销毁对象。与 `break_net_reactor_stop` 当前“超时保留 STOPPING/live resources、后续 stop 重试”语义一致；不得用 detached thread 或强杀线程规避所有权。

### 6.3 Failure 分类

Asset/HotReload formal facade 统一映射到 `BreakRuntimeError`：`OK`、`INVALID`、`CLOSED`、`OVERLOAD`、`OOM`、`TIMEOUT`、`STALE`、`REJECTED`、`FAILED`；兼容 API 的 `NOT_FOUND`、`IO_ERROR`、`DECODE_ERROR` 等名称只在 legacy 边界保留。资源状态/结果固定为 `LOADING`、`VALIDATING`、`COMMITTED`、`FAILED_KEEP_OLD`、`CANCELLED`、`TIMEOUT`、`OOM`；request submit/poll/commit/cancel 的返回结果必须区分 `OK/QUEUED`、`OVERLOAD`、`CLOSED`、`INVALID`、`STALE`、`TIMEOUT`、`OOM` 和阶段失败，不得用空 completion 或 bool 混淆状态。

规则：

- 参数、manifest、size/range overflow 在分配前 fail-closed。
- 失败不得替换仍可用的旧版本；第一次失败只发布 failed/placeholder，不发布伪 ready。
- stale completion 必须释放自己拥有的 bytes，但不能改写新 generation 的 state。
- queue overload 不重试忙等；上层按 priority/deadline/backoff 重试，且 retry 受总次数和总字节预算限制。
- decode/parse 失败不自动把原始网络 bytes交给 logic/Lua。
- 未知 schema/version、bad base、fragment conflict、checksum mismatch 进入丢弃/计数路径；不调用 World apply。
- 日志和 profiler 记录 request/content ID、stage、error、bytes、generation，不记录未脱敏 payload。

## 7. 当前已有、focused、设计目标、未实现矩阵

| 领域 | 当前已有 | focused/test-only | 本文设计目标 | 未实现/不承诺 |
|---|---|---|---|---|
| VFS/PAK/DIR | `engine/src/asset/vfs.*` 正式编入 `engine`，mount/path/file cap | VFS 单元测试按现有 CTest 配置 | manifest-aware canonical asset source、mount policy、IO facade | signed package、online update/A-B rollback |
| Async IO | `async_loader.*` 正式编入 `engine`，range/priority/cancel/callback；`runtime_io.*` formal IO facade 编入可选 `runtime_core`（2026-10-23 Task 5，未集成进 engine/demo） | `test_async_loader` 验证当前行为；`test_runtime_io` 验证 formal facade | 全链路 credit/backpressure、range/decode 队列接线 | 任意 worker 直接 RHI |
| Decode | `decode_pipeline.*` 2 worker/256 input、RGBA8 mip decode | 现有 async/decode tests | typed decoder registry、每类型预算、取消与失败语义 | 所有格式/压缩格式均已支持 |
| Mipmap | `mipmap_stream.*` 最多1024 texture/16 mip/预算/eviction | 现有 mipmap tests | 通用 residency/cache 与 GPU command queue | distributed asset cache |
| Hot reload | file watcher + pipeline/texture poll/callback | watcher/hotreload tests | staged candidate + atomic swap + old version retention | production online patch |
| ECS snapshot/schema/delta/AoI | C11 APIs 已实现，正式可选 `break_ecs_replication` 承载（2026-10-22 Task 1，未链入 engine/demo） | `test_ecs_replication` 经 fault-injection 变体 `break_ecs_replication_test` 验证 | 迁入 engine/runtime 前先冻结边界、publication service | 自动 barrier、distributed Cell、prediction/rollback |
| Replication/fragment | Real/Ghost、fragment integrity/reassembly，正式可选 `break_replication_core` 承载（Task 1） | `test_break_replication_fragment` 链接正式库、Snowflake focused tests | asset manifest message integration、timeout/eviction scheduler | cryptographic auth currently absent |
| break_net/session | 正式可选 Snowflake adapter、256 event/outbound queue、LogicThread Session（`BREAK_ENABLE_SNOWFLAKE=ON` 即生成，Task 2） | `test_break_net_adapter`/`test_break_session`/`test_break_replication` 链接正式 `break_net` | engine/demo integration after contract review | player auth backend、Lua/editor RPC |
| Profiling | global 120-frame/32-thread Chrome trace | existing profiler tests | asset stage/queue/failure counters and trace metadata | remote telemetry/upload |

## 8. 验证与验收

### 8.1 RED/GREEN focused tests（设计目标）

在任何源码/CMake 实现前，先建立 focused test contract；测试 target 必须明确标注 focused/test-only，不能借此声称正式 runtime 集成。至少覆盖：

1. manifest/path/range/size/alignment/identity validation；
2. FIFO/priority、每个队列容量、满队列 `OVERLOAD`、无覆盖/无丢 slot；
3. request cancel race、stale completion、duplicate completion、generation replacement；
4. VFS DIR/PAK 并发读、PAK cursor serialization、file cap、missing/truncated file；
5. decode failure、allocation failure、short read、bad header、unsupported type；
6. budget reserve/evict、mip visibility、leave/cancel、upload command ownership；
7. hot reload candidate failure保留旧资源、成功时单次 atomic swap；
8. shutdown 在 queued/running/decode-ready/upload-pending 各阶段都能完成或返回 bounded timeout，且不 UAF/double-free；
9. ECS snapshot asset reference 只读、schema mismatch/base mismatch 不触碰原 World；
10. Session/network callback 只 enqueue owned event，队列满不调用 Asset/Application/Lua/RHI；
11. fragment reorder/duplicate/conflict/checksum/over-budget，以及上层 timeout/eviction reset；
12. profiler trace 至少包含 request ID、stage、bytes、queue depth、latency、failure code。

### 8.2 Normal / ASan / TSan 验收

每个 focused lane 必须分别在 normal、ASan/UBSan、TSan 构建运行；不能以旧 build tree 或仅 compile 作为新实现证据。最低验收：

- normal：全部 asset focused tests 绿，重复运行验证 deterministic ordering、bounded queue 和 shutdown；
- ASan/UBSan：覆盖取消、短读、OOM/fault injection、重复 shutdown、stale callback、fragment malformed input；无 leak/UAF/OOB/UB；
- TSan：至少覆盖多 IO worker、decode worker、completion consumer、PAK lock、shutdown/re-init、queue full/empty race；零 data race、无死锁、无自等待；
- network-enabled lane：Snowflake adapter/session/replication focused 测试与 asset command bridge 分开报告；没有 Snowflake 时不伪造 network E2E；
- full CTest：明确记录未构建的 fuzz smoke、已知环境失败和 skipped backend，不把 focused 绿扩大成全树绿。

建议 fault injection 只在测试 target 开启（类似 `BREAK_WORLD_DELTA_TESTING`），不得把测试钩子放入生产默认路径。所有测试通过后才可讨论把 snapshot/schema/delta/AoI/replication/fragment 从 focused source 编译迁移到正式 runtime library；迁移本身需独立 target-contract 测试。

### 8.3 性能与容量验收

性能验收不以单一硬件数字为合同，而记录日期、平台、backend、worker 数、队列容量、cache budget 和 asset corpus。至少报告：IO/decode/upload p50/p95、每帧 completion 数、queue high-water/reject、resident bytes、evictions、stale completion、shutdown latency。Profiler sidecar 继续使用 `profiler_export_provenance_sidecar()` 的平台/backend/build provenance 语义；没有同等环境证据时不得比较数字。

## 9. 实施顺序与后续依赖

1. **先冻结 Stage 2 边界**：为 snapshot/schema/delta/AoI/replication/fragment 与 break_net/session 写正式 target contract，明确哪些 focused 源迁移、哪些保持 test-only；补齐 snapshot publication、fragment timeout/eviction 和 wire schema/tick 的独立设计。
2. **Runtime Core contracts**：定义 C11 PAL/Thread/Task/Message/IO/VFS/Profiler opaque APIs、错误码、allocator、bounded queue 和 shutdown deadline；禁止直接把现有内部全局 async loader 当公共 ABI。
3. **Asset coordinator**：先做 manifest/identity/request state machine 和 CPU IO/decode completion，不接 Lua、网络下载或编辑器。
4. **GPU publication**：加入 RHI owner command/fence/retire contract；先覆盖静态 texture/mip，再扩展 mesh/material/scene typed assets。
5. **ECS/AoI bridge**：只消费 immutable snapshot/owned scope result；用 asset generation 处理 enter/stay/leave 与 stale completion。
6. **Network/session bridge**：仅在 Session contract、auth policy 和 fragment timeout/eviction 明确后加入 manifest/request messages；Snowflake callback 仍只 copy/enqueue。
7. **Lua/editor integration**：Stage 3/4 独立设计后，通过 C11 facade/commands 接入；不让脚本或 UI 获得内部 ownership。
8. **Stage 5 security/update**：signed manifest、content-addressed package、resume/rollback、authentication、rate limit 和 crash/update policy 另行设计验收。

## 10. 未决风险

- **正式 target 迁移风险**：当前 ECS/network focused 源直接编译进测试目标；若直接加入 `engine`，可能引入 Snowflake、线程、链接和生命周期循环，必须先做 target graph 与 ABI 评审。
- **旧异步 loader 生命周期风险**：`async_loader`/`decode_pipeline` 使用 process-stable synchronization workaround；新 Runtime Core 若复用其 global state，re-init、并行 manager、测试隔离和多 VFS 实例仍需专门验证。
- **completion backpressure 风险**：当前 completion producer 在满队列时等待；shutdown deadline、低帧率 LogicThread 和 callback re-entry 可能造成阻塞链。目标 contract 必须选择 credit/fail/可中断等待之一并写测试。
- **RHI thread语义风险**：现有部分 asset upload callback 在主线程触发，但不同 backend 的 device/frame ownership 不能从“callback 在主线程”推断安全；必须以实际 RHI owner/fence contract 为准。
- **资源 identity 风险**：Scene `guid`、RHI generation handle、网络 content ID 语义不同；若混用会造成 stale upload、错误 cache hit 或跨进程错误引用。
- **网络可信边界风险**：fragment checksum 非认证，Session 当前无 player authentication backend；任何远端资源下载/manifest 接受都不能默认可信。
- **AoI 抖动与取消风险**：快速 enter/leave 可能造成 priority thrash、重复 range request 和 completion 洪峰，需要 generation、debounce、aging 与预算策略的实测参数。
- **VFS 语义风险**：PAK 共享 `FILE*` lock 解决 cursor race，但 mount mutation、destroy 与 IO worker 的并发关系尚未形成统一 owner contract。
- **跨平台验证风险**：当前 adapter stop timeout 非 Linux lane 尚未完整验证；PAL/Thread queue 的 Windows/macOS/Wayland 差异必须分别跑 ASan/TSan 可用矩阵，不能由 Linux 结果推断。
- **Lua/editor 反向依赖风险**：若先暴露 raw asset pointers 或同步 `force_level`，会把 frame budget、shutdown 和 owner 纪律泄漏给上层；必须坚持异步 handle/status/command API。
- **安全与更新范围风险**：本文不实现签名、加密、在线更新、A/B rollback、反作弊或 crash upload；后续文档必须保持这些能力的独立验收，不得把 local VFS streaming 证据升级为生产更新安全证据。


## 补充（2026-11-20）：arm64 VFS 与异步加载验证

arm64 lane 新增 `test_vfs`（36 例）、`test_async_loader`（17 例）和 `test_filewatch_backend`（26 例），与 hotreload 七例共同使统一选择达到五十六项。原生与交叉 focused 均为 4/4，直接经 QEMU 执行，无新增 skip 或路径适配。

覆盖挂载/路径规范化/遍历拒绝、异步请求生命周期/取消/失败/关闭和文件事件路径安全。本项证据不包含 glTF、材质/场景纹理集成或完整 world streaming。

## 补充（2026-11-22）：兼容 loader 的完成发布所有权

兼容 `async_loader` 的 worker 必须在调用 `async_finalize` 前完成所有请求槽读取，包括失败日志中的路径、偏移与范围长度。`async_finalize` 一旦返回，主线程就可能已消费完成并把这个槽位分配给新请求；即使原子状态操作本身安全，也不能继续读取槽内的非原子字段。范围过大、范围截断、范围打开/偏移失败、完整文件过大和完整文件读取失败的五处日志均在完成发布前执行。完成回调仍只由主线程派发，队列背压与取消语义未改。

回归测试把真实 `async_loader_completion_burst` 扩为 8 轮。未修代码在两个 CPU 上第一轮就报告主线程 `async_submit_request` 写路径与 worker 日志读路径的数据竞争；修复后连续 100 次完整 `test_async_loader` 通过，即 800 轮、960000 个请求。TSan CI 非图形套件和证据收据均恢复 `test_async_loader`，不再以旧告警为由排除。

回归结果：Vulkan 452 项、OpenGL 450 项均零失败（各有 4 项平台条件跳过）；ASan+UBSan 非图形 437 项零失败，fuzz 14/14；资产相关 TSan 集成测试 4/4。独立静态审查覆盖全部 9 个 `async_finalize` 调用点，无剩余 Critical、Important 或 Minor 问题。

远端提交 `461200d5dda66e36acfa068ea68addbbb5d1175b` 的 CI run 45006483635、windows-d3d12 run 45006483424 与 proton-d3d12 run 45007616337 均成功。CI 的 27 个矩阵作业无失败项；TSan 作业 137159388456 在移除 `test_async_loader` 排除后成功。


## 补充（2026-11-23）：分片重组超时与驱逐

`break_replication_reassembler` 新增调用者时钟驱动的超时原语：`break_replication_reassembler_push_at(r, fragment, now, …)` 在接受分片（含完全相同的重复分片）时记录未完成 stream 的最近活动时间，结果与 `push` 一致；`break_replication_reassembler_expire(r, now, max_idle)` 在空闲达到 `max_idle` 时丢弃未完成 stream 并返回 true（`now` 早于记录时间视为 0 空闲，`max_idle=0` 立即驱逐）；`break_replication_reassembler_pending_bytes` 报告其占用的负载字节（不含每分片元数据，后者另有至多 16 MiB 的预算）。被拒绝的分片（CONFLICT、CHECKSUM_MISMATCH、BASE_MISMATCH、失败的 supersession 等）不刷新活动时间，因此无效分片无法让 stream 长期存活；完全相同的重复分片会刷新，这是有意的取舍：FNV-1a 不是认证，能重放已接受分片的一方本来也能伪造新分片，内存上限不变。由普通 `push` 开始的 stream 为“未计时”，`expire` 不驱逐它，之后同一 stream 的 `push_at` 也不会开始计时；要使用驱逐，应始终用 `push_at` 喂入分片。high-water 保留：更旧 delta 仍为 CONFLICT，被驱逐 delta 的迟到分片与完成后一样重新开始。模块不读墙钟、不新增结果枚举值。上文“fragment timeout/eviction 未实现”中的**驱逐原语**由此交付；周期性调用 `expire` 的调度器以及与 session/网络的接线仍未实现。


## 补充（2026-11-23）：多 delta 分片重组池

资产或 ECS delta 的分片现在可由 `BreakReplicationReassemblyPool` 按 `delta_id` 交织重组。固定槽位和共享 `max_pending_bytes` 限制驻留负载；满槽/超预算失败原子，不覆盖其他流。完成与过期共同推进已退出高水位，较旧新流被拒绝，等于高水位的迟到分片可重开，活跃较旧流不受较新流退出影响。

新增 `break_replication_reassembly_pool_expire(pool, now, max_idle)` 逐流过期并返回驱逐数，新增 `break_replication_reassembly_pool_reset(pool)` 恢复同配置新池状态。计时来自调用者，重复只刷新本槽，拒绝不刷新，时钟回退不产生巨额空闲，`max_idle=0` 清理全部计时流；reset 保留容量、预算和 expected base。API 仅限所有者线程，不自行读时钟或创建线程、锁、网络任务。

focused 测试 **22/22**，包含三流过期/复位、交织 pending 字节、destroy-with-pending 和完成高水位单调性；八项定向变异均被测试判红。Vulkan 完整套件 462 项中 458 通过、4 条件 skip、0 失败，OpenGL 453 项中 449 通过、4 条件 skip、0 失败；ASan+UBSan（含 leak 检测）和 TSan focused 均 22/22、无诊断。这些结果不包括真实网络、生产资产服务、session 接线或周期调度器，后者仍是后续工作。


## 补充（2026-11-24）：重组池周期过期调度

分片重组池新增可选的 set/disable/tick 周期过期 API。set 保存 `interval/max_idle` 并清纪元，第一次 tick 立即检查；之后只有 `now-last_tick>=interval` 才执行一次，回退不改纪元，长间隔不 catch-up。零 interval 表示每次到期，零 max_idle 表示到期时驱逐全部计时流；手动 expire 不推进纪元。默认禁用，旧池行为不变。

`push_at` 在任何分片校验与准入之前维护，可在容量/预算判断前释放到期槽。disable 保留流并清纪元，reset 保留策略但清纪元；接口不分配、不读墙钟、不加锁、不创建线程或网络任务，仍由所有者线程驱动。

验证按严格 TDD 完成：四组测试先因三个 API 未声明而编译 RED，随后 focused **28/28**（基线 **24/24**）。八项变异全部成功构建并判红：首次不立即 **27/1**、严格大于边界 **24/4**、准入后维护 **27/1**、无符号回退 **27/1**、disable 无效 **27/1**、reset 丢策略 **26/2**、reset 留旧纪元 **27/1**、循环 catch-up **27/1**（均为通过/失败）；恢复后 **28/28**。

完整 Vulkan **458/462**、OpenGL **449/453** 实际通过，各 **4 个既有条件 skip、0 失败**；skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。ASan+UBSan（显式 leak 检测）和 TSan focused 均 **28/28**、无诊断，不是完整 sanitizer suite。

周期调度器不再列为本项缺口；资产路径仍需应用在 owner tick/frame 显式 tick，或依靠 `push_at` 触发，不存在后台维护。session/网络、真实资产流与生产服务接线及验收不在本切片内。

## 补充（2026-11-27）：资产依赖图

「完整资产链」缺少的核心是依赖关系：材质需要纹理和着色器，场景需要网格和材质，跨 World 的资产来自别的 World 或包。新增 `engine/src/asset/asset_graph.{h,c}`，纯 C，只在 create 时分配内存，由单一所有者使用，回答资产链需要的三个问题。

- **加载顺序**：`break_asset_graph_load_order(root)` 列出 root 需要的全部资产。依赖在被依赖者之前，每个资产只出现一次，root 在最后。
- **完整性**：
  - 依赖了从未声明的 id，返回 MISSING。
  - 形成依赖环，返回 CYCLE。

  两种情况都通过 `out_problem` 给出出问题的 id，并且只影响受牵连的 root，其他 root 照常可用。root 本身未声明时返回 NOT_FOUND，`out_problem` 为该 root。
- **失效传播**：`break_asset_graph_dependents(changed)` 列出直接或间接依赖 changed 的所有资产，供热重载按依赖在前的顺序重建。实现分两步：先用反向边做一次广度搜索，标记受影响的集合；再在这个集合内沿正向边做后序遍历。第二步保证每个资产都排在它依赖的所有已列出资产之后。之所以没有直接把反向后序倒过来，是因为测试证明：当两条路径长度不同时，那样会把场景排到它依赖的材质前面。反向边每次调用时用计数排序重建，总代价是线性的。原先的逐节点扫描是 O(N²)，2 万节点的链需要 1 秒，改后约 5 毫秒。
- **外部 id（跨 World 资产依赖）**：`add_external(id, world_key)` 表示该资产由另一个 World 或包提供，通过配置中的 resolve 回调解析。解析不到，或者没有配置回调，都返回 MISSING。外部 id 会出现在加载顺序里（由调用方到它所在的 World 加载），但不会展开它的依赖；外部 id 不能 set_deps。
- **编辑**：`set_deps` 替换依赖列表，任何失败都保留旧列表。`remove` 在仍被其他资产依赖时返回 IN_USE。id 为 0、依赖自身、依赖重复都返回 INVALID。节点数或边数达到上限返回 OVERLOAD。
- **实现**：节点放在固定数组里，id 用开放寻址表索引，删除时留墓碑。遍历用显式栈而不是递归，深度受容量限制，不受 C 栈限制。

**测试**：`test_asset_graph` 12 例，先以链接失败为 RED。覆盖：
- 共享依赖只列一次。
- 缺失依赖按 id 报告，补上声明后恢复。
- 依赖环被报告且不影响其他 root，断开环后顺序正确。
- 受影响资产的重建顺序，包括两条长度不同的路径、无关分支、changed 自身处在环上的情况。
- 外部 id 的解析与解析失败。
- set_deps 和 remove 的一致性。
- 容量与参数校验。
- 2 万层的链（证明不依赖递归）。
- 50 轮填满、清空、再填满（墓碑与计数保持准确）。

**变异**：43 项全部判红或编译失败。初轮存活 9 项，补测试后判红：
- 哈希表大小。
- 删除时的计数。
- 空闲槽回收。
- 墓碑。
- 反向边的计数与前缀和。
- changed 自身不被列出。
- 外部计数。
- 成功时清空 problem。

**验证**：
- ASan+UBSan、TSan 下 12/12。
- `build-current-vk` 非 fuzz 468/468，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，本测试 12/12，相关测试 10/10。

仍未完成：
- 把依赖图接入 manifest 加载和热重载协调器（`runtime_reload`）。
- 依赖图目前只由测试编译，还没有编入正式目标。

本提交自身的远端工作流结果不在此预写。


## 补充（2026-11-27）：依赖图编入正式目标并接入热重载

`asset_graph.c` 已编入正式 `runtime_core` 与 `runtime_core_test`，`test_asset_graph` 改为链接 `runtime_core`。新增 `runtime_reload_deps`：协调器提交某资产后，按依赖图对所有依赖者发起重载，依赖在前、一次一个，失败的依赖者保留旧版本并跳过依赖它的项。设计与测试见 `docs/design/runtime_hot_reload.md` 2026-11-27「依赖驱动的热重载」。

仍未完成：依赖图接入 manifest 与场景加载。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：场景 manifest 依赖图

依赖图此前只能手工声明。新增 `engine/src/asset/scene_manifest_graph.{h,c}`，编入正式 `runtime_core` 与 `runtime_core_test`。`break_scene_manifest_graph_build` 把已加载场景的资源 manifest（BSCN RESOURCES chunk，即 `Scene.resources`）声明进 `BreakAssetGraph`，规则如下：

- 纹理条目没有依赖。
- 材质条目依赖其 `tex_slots` 指向的纹理条目。同一纹理用于多个槽时只算一条依赖。
- 带内联描述（`flags & 1`）的静态网格或蒙皮网格条目，依赖 `u2` 指定的材质条目。静态网格和蒙皮网格的 `ref_index` 各自独立编号。
- 场景自身（`scene_id`）依赖全部网格、蒙皮网格和材质条目。
- 每个条目的 id 是它的 manifest guid。链接只在同类型条目中查找。指向不存在条目的链接计入 `dangling_links` 并略去，与尽力而为的 `asset_scene_rebind_textures` 一致。`BSCN_RES_SCENE` 等其他类型的条目被忽略，也不参与校验。
- **重载路径**：可选的 `path` 回调为每个已声明的 id 给出重载文件。有路径的纹理是 `texture_base_dir + '/' + 条目路径`（base dir 为空时用条目路径本身）；其余 id 都在场景文件 `scene_path` 中。把这些路径交给 `break_runtime_reload_deps_set_path`，场景内嵌的材质和网格就会搭乘同一次场景文件重载（见 `docs/design/runtime_hot_reload.md` 2026-11-27「共用一个文件的依赖者只重载一次」）。
- **全部成功或全部撤销**：按纹理、材质、网格、场景的顺序声明，任何一步失败都按相反顺序移除本次已声明的 id。图恢复原状，也不报告任何路径。
- **错误**：参数为 NULL，`scene_id` 为 0 或与某条目 guid 相同，条目 guid 为 0，两条已声明条目的 guid 或 type+ref_index 相同，`scene_path` 为空或过长，或 `texture_base_dir` 放不下一条完整条目路径，均返回 INVALID。id 已存在返回 EXISTS；图容量不足返回 OVERLOAD。

**TDD**：`test_scene_manifest_graph` 10 例，先以链接失败为 RED。覆盖：加载顺序中依赖在前、场景最后；纹理变化后列出的材质、网格和场景；每个 id 的重载路径（有无 base dir、纹理无路径时）；悬空链接被计数并略去；一个纹理用于多个槽只计一条依赖；节点不足、边不足、id 已存在时图恢复原状且不报告路径；各种非法输入；静态与蒙皮网格槽独立；被忽略的条目不参与校验，材质的路径字段不产生独立文件；链接只在同类型中查找。

**变异**：37 项全部判红。初轮有存活：与图自身校验重复的 guid 为 0、`scene_id` 为 0 的检查，以及不可能失败的 snprintf 截断检查，已删除并注明原因；其余存活项靠补测试判红。

**验证**：
- ASan+UBSan、TSan 下 10/10。
- `build-current-vk` 非 fuzz 470/470（新增 1 项），fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，本测试 10/10；同次唯一失败的 `test_platform_win32_runtime` 需要交互桌面，属已记录的环境限制。

仍未完成：场景加载流程（`scene_load_binary` 的调用方，如编辑器）还没有调用本函数，加载 manifest 后建立依赖图并登记重载路径仍需在消费者中接线。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：core_app 加载时建立依赖图

`scene_manifest_graph` 的第一个消费者是 core_app：关卡加载新增 `deps` 阶段，从候选关卡的资源 manifest 建立依赖图，建不起来时以 `stage=deps` 拒绝候选关卡，提交时写 `event=deps` trace 行。详见 `docs/design/core_app_integration.md` 2026-11-27「关卡加载的资产依赖图阶段 `deps`」。

仍未完成：编辑器尚未调用；core_app 中的图还没有接到热重载协调器。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：编辑器的场景依赖图

编辑器此前不建立场景依赖图。编辑器加载 BSCN 时传入 NULL Scene，资源 manifest 只以原样保留的 RESOURCES chunk 存在（`break_editor_doc_kept_chunk`）。本次接线分三层：

- **公开的 chunk 解析**：`scene_serial.h` 新增 `scene_resources_parse_chunk(bytes, size, version, &resources, &count)`。它复用加载器自己的 `load_resources_chunk`，要求整段 payload 被读完，`version` 必须是 v1..`BSCN_VERSION`。成功时调用方释放数组（空 manifest 为 NULL），失败时两个输出都清零。
- **`editor_scene_deps`**：`engine/src/editor/editor_scene_deps.{h,c}`，编入 `break_editor` 与 `break_editor_test`，二者改为 PUBLIC 链接 `runtime_core`（依赖图对象只需要 libc）。`break_editor_scene_deps_build(doc, scene_path, &deps)` 读取保留的 chunk，按 core_app 的规则选 `scene_id`（最大 guid 加一；最大 guid 为 `UINT64_MAX` 时取第一个未用 id），以场景文件所在目录为纹理 base（`/` 与 `\` 都算目录分隔符，与 `break_editor_scene_texture_resolve` 一致），调用 `break_scene_manifest_graph_build`，并记录每个 id 的重载路径。`break_editor_scene_deps_ids_for_path` 按路径查 id。没有 chunk 时视为空 manifest，只声明场景节点。`scene_path` 为空、过长（达到 `BREAK_SCENE_MANIFEST_MAX_PATH`）或参数为 NULL 返回 INVALID；manifest 被拒绝返回 FAILED。失败时结构体清零，`break_editor_scene_deps_free` 可重复调用。
- **编辑器外壳**：`editor_shell_sync_scene_textures`（打开、新建、恢复和热重载场景时都会调用）在更新场景纹理后重建依赖图；有绝对路径时用绝对路径，否则用配置的场景路径。建图失败时写一行已翻译的 console 日志（`BREAK_EDITOR_TR_LOG_SCENE_DEPS_FAILED`，en-US 与 zh-CN）。`break_editor_shell_scene_deps` 返回当前图，外壳销毁时释放。

**TDD**：`scene_resources_parse_chunk` 3 例，`test_editor_scene_deps` 5 例，`test_editor_shell` 新增 `open_scene_builds_the_scene_dependency_graph`；三者都先以编译失败为 RED。

**变异**：解析函数 6 项、`editor_scene_deps` 26 项（含 4 项目录分隔符变异）、外壳接线 3 项。只泄漏内存的存活项（释放图、释放路径记录、重建前释放旧图）在 ASan 构建中由 LeakSanitizer 判红。`guid > top` 改为 `>=` 是等价变异。

**验证**：`build-current-vk` 非 fuzz 全部通过，fuzz 24/24；ASan 下 `test_editor_scene_deps` 5/5、`test_editor_shell` 236/236、`test_scene_serial` 126/126；Windows 实机 MSVC 构建通过，相关 5 项测试 5/5（含 `\` 分隔符用例）。

仍未完成：编辑器的图还没有接到热重载协调器，文件事件目前不会经它触发依赖者重建。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-12-27）：255关节资产接受域

最终生产 `467bfb17be81e99a4769299a40ed370d1966a1aa` 将共享 `SKELETON_MAX_JOINTS` 扩为255，最高有效关节索引为 **254**；旧0–63逐层选择缺口此前已由0–127 API关闭，本次只扩展骨架、资产、LOD和GPU容量。资产字段宽度、magic、64字节 `SkinnedVertex`、Scene/Animation wire及Snowflake均未改变。

三个解析器保留各自合同：

- **BANM**：u16 `joint_count`/channel joint接受255/254，拒绝joint_count256及channel joint255，失败保持输出原子；旧损坏输入仍拒绝。
- **BSCN**：u32 `joint_count`/parent/channel joint接受255/254，严格拒绝256/255；原129/128损坏夹具迁至新上限之外的256/255，validate-only负例同样保留，writer对超容量rig仍按既有best-effort策略丢弃skeleton chunk。
- **glTF**：继续“截断并告警/clamp”，不改成BSCN式严格拒绝。255个关节及顶点索引254完整保留；更多源关节先完整留在 `Scene`，由现有 `skeleton_set_joints` 边界截断到255，255/256/300等越界顶点索引clamp到254。

测试修复 `370a8600` 对256-joint glTF在调用 `skeleton_set_joints` **之前**断言 `scene.joint_count == 256u` 与 `scene.joint_parents[255] == UINT32_MAX`，再检查Skeleton截断255；定向提前clamp变异已实际RED并恢复。这保留源Scene计数与运行时Skeleton容量之间的区别。旧Break读取器仍会拒绝或截断超过128的新资产，不宣称前向读取器兼容。完整资产链、任意大骨架、255以上有效关节及完整CryAnimation仍开放。
