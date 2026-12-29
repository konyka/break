# ECS Snapshot, Replication and AoI

**Status:** Task 8 documentation for the currently implemented ECS/AoI slice. This document separates shipped behavior from planned transport and authority features. The focused schema/snapshot/delta/AoI/replication APIs are implemented; formal runtime/session integration is a separate boundary.

## Scope and Current Boundary

The current implementation is a C11, LogicThread-facing foundation:

- `replication_schema.*` registers deterministic component schemas and computes a stable schema hash from canonical component IDs.
- `world_snapshot.*` builds an owned, immutable copy of live entity handles and registered component bytes. Snapshot build remains a LogicThread operation after the structural barrier; there is no automatic ECS barrier.
- `world_delta.*` diffs two immutable snapshots and applies a validated delta through ECS-owned deep-clone staging and an atomic replace commit.
- `break_aoi.*` maintains a simple spatial index and computes deterministic `enter`, `stay`, and `leave` sets for one or more witnesses.
- `break_replication.*` tracks per-connection Ghost state, sends baselines/dirty/destroy/dormant records through `BreakNetReactor`, and enforces a byte budget.
- `break_replication_fragment.*` splits non-empty payloads under `BREAK_NET_MAX_PAYLOAD_SIZE` and reassembles one delta at a time after metadata, checksum, duplicate/conflict, and completeness validation. P8 adds caller-storage fragment views with a shared planner/fill. A monotonically newer delta supersedes an incomplete old delta only after all new metadata/first-fragment/result allocations succeed, otherwise the old stream is preserved. A persistent high-water also rejects older deltas after completion; explicit reset starts a new epoch.
- P8 `break_online_aspect.*` adds fixed aspect schemas, generation-aware stores, sparse change-mask packets and transactional apply with per-object record epochs. Explicit-epoch encoding is read-only, and apply advances record ordering without overwriting the public local-value revision. The compatibility `break_aspect_encode` owns a separate per-object automatic encoder high-water, committed only after successful output; callers must not switch back to automatic encoding after issuing a larger explicit epoch on that object. `break_online_aspect_replication.*` maps them onto the existing AOI enter/stay/leave sets with per-connection dirty state and fixed fragment metadata. Each actual send attempt gets a fresh epoch after budget/fragmentation preflight and before the first datagram; callback failure preserves that high-water and dirty state, while only complete success clears dirty. Ordinary scope leaves deactivate without retiring the reusable handle, while explicit object destruction still retires generation. The send callback is the authenticated transport boundary, not a replacement for Session security.

The formal optional libraries are `break_ecs_replication` (ECS schema/snapshot/delta plus ECS-owned AoI-independent dependencies and core logging) and `break_replication_core` (AoI, replication scheduling, and fragmentation). They are non-Snowflake targets and are available even when `ENGINE_BUILD_TESTS=OFF`; the umbrella header is `ecs/replication_runtime.h`. They are deliberately not linked into `engine`, `engine_demo`, or `dxx_break` until a runtime/session owner defines publication, authority, and thread-lifecycle integration. `break_ecs_replication_test` is a test-only composition carrying `BREAK_WORLD_DELTA_TESTING=1`; production libraries never receive that fault-injection macro. `break_net` remains an optional Snowflake adapter: it is produced whenever `BREAK_ENABLE_SNOWFLAKE=ON`, independent of `ENGINE_BUILD_TESTS`, and links `break_replication_core` and `snow::net`. P8 `break_online` is likewise optional and links `break_replication_core`; its actual aspect behavior and limits are recorded in `docs/design/online_session_network.md`.

Task 7 is implemented as a transport-independent fragmentation/reassembly layer. Fragment metadata carries `delta_id`, `base_id`, `fragment_index`, `fragment_count`, and a deterministic FNV-1a checksum over each fragment payload. The reassembler accepts out-of-order fragments, returns `INCOMPLETE` while fragments are missing, returns `COMPLETE` with newly allocated owned bytes only after every fragment is present, reports exact duplicate fragments separately from conflicts, rejects checksum/base/index/count/delta mismatches, and exposes explicit reset/destroy lifecycle operations.

The current Snowflake adapter remains an adapter boundary: it owns transport integration and bounded outbound queues, while the replication layer submits complete messages to `break_net_reactor_send`. Replication and fragmentation do not call Snowflake directly.

## Architecture and Data Flow

```mermaid
flowchart LR
    GT[LogicThread: mutable World]
    B[Structural barrier and completed ECS tasks]
    S[WorldSnapshot: owned immutable bytes]
    D[Pure WorldDelta diff]
    A[Witnesses + spatial index + AoI policy]
    R[Real objects + per-connection Ghosts]
    Q[BreakNetReactor outbound queue]
    N[Snowflake reactor / transport]
    GT --> B --> S
    S --> D
    S --> A
    A --> R
    D --> R
    R --> Q --> N
    N -. immutable events .-> GT
```

The intended lifecycle is: systems finish, the LogicThread establishes the structural barrier, the LogicThread builds a snapshot, and readers retain that snapshot while diff/AoI work runs. Snapshot build still requires that LogicThread/structural-barrier discipline; the builder does not insert an automatic barrier. The current snapshot builder is stop-the-world and owns all copied bytes; it stores no `World *`, archetype, chunk, RHI, or Scene pointer. Entity identity includes both `index` and `generation`, so index reuse is not mistaken for the same entity.

### Snapshot publication and delta application

```mermaid
sequenceDiagram
    participant G as LogicThread
    participant W as World
    participant S as Snapshot
    participant X as Worker/read-only consumer
    participant V as Validated delta

    G->>W: finish systems and enter structural barrier
    G->>S: build(tick, schema registry; no automatic barrier)
    S-->>G: owned snapshot (refcount 1)
    G->>S: publish/retain for consumers
    X->>S: diff immutable base -> target
    X-->>G: complete delta message
    G->>V: validate base/schema/records and tick monotonicity
    G->>V: deep-clone World into ECS-owned staging
    alt staging apply and final validation succeed
        G->>W: atomically replace contents; consume staging
    else mismatch, malformed, allocation/fault failure
        G-->>X: reject; destroy staging; original World unchanged
    end
```

Implemented snapshot identity is the deterministic hash of tick, schema hash, sorted entity handles, component IDs, and bytes. The schema hash uses canonical component IDs, so registration order does not change the schema identity. The current API exposes snapshot tick, ID/hash, entity lookup, component bytes, and retain/release. Publication is not yet a separate mutex-protected current-snapshot service; callers must retain the object they receive.

A delta retains its base and target snapshots, records entity create/destroy and component add/remove/update operations, validates the complete base world before staging, predicts entity allocation/generation before applying creates, and verifies the final target state. Delta apply requires a target tick greater than the base tick. `break_world_delta_apply` deep-clones the World using ECS-owned clone helpers, applies and final-validates only the staging World, then atomically replaces the destination contents. Any validation, allocation, mutation fault-injection, or final-validation failure destroys staging and leaves the original World unchanged. Clone allocation injection (`ECS_TESTING`) and mutation/final-validation injection (`BREAK_WORLD_DELTA_TESTING`) are test-only hooks, not production behavior.

## Component Schema Rules

A registered component declares component ID, version, size, alignment, flags, and optional encode/decode callbacks. Registration rejects component ID 0 (reserved by the BRWD delta wire for entity create/destroy records) and IDs >= `ECS_MAX_COMPONENTS`, duplicate IDs, zero sizes, invalid alignment, and raw-byte schemas marked pointer-containing. Snapshot raw bytes are accepted only for deterministic POD schemas with `BREAK_SCHEMA_FLAG_RAW_BYTES`; resource references, derived caches, and pointer-containing components are rejected by the snapshot policy.

The registry is initialization/LogicThread-owned. It is not a synchronized hot-path object. A schema change changes the schema hash and therefore requires a new compatible snapshot/delta stream; schema negotiation and online schema updates are not implemented.

## Real, Ghost, Witness, and AoI

- **Real:** `BreakReplicationObject` registered by the replication owner, with stable AoI entity ID, owner ID, position, flags, and priority. Payload/version state is owned by the replication object. Version increments fail closed at `UINT64_MAX`: `register` updates and `mark_dirty` reject before allocating or replacing payload state, preserving the old Real payload and all Ghost state. `UINT64_MAX` is terminal for that object; no epoch rollover is implied.
- **Ghost:** per-connection state recording whether a baseline was sent and the last sent object version. Ghosts are destroyed on disconnect and are not authoritative.
- **Witness:** connection interest source with position, direction, velocity, radius or AABB half-extents, hysteresis, connection ID, and priority.
- **AoI scope:** spatial candidates are filtered by always-relevant, owner-only, and dormant flags, deduplicated across witnesses, and `enter`, `stay`, and `leave` are all returned in deterministic priority-descending/entity-ID-ascending order. Leave ordering uses the current object priority from the spatial index while the object remains indexed. With no witnesses, non-dormant `ALWAYS_RELEVANT` objects enter scope only when they are not `OWNER_ONLY`; owner-only objects require a matching connection witness. Candidate cell bounds use `max(enter_hysteresis, leave_hysteresis)`, while exact inclusion selects enter or leave margin from prior scope membership.

```mermaid
flowchart TD
    W[Witness set] --> G[Grid cell candidates]
    G --> P[Relevancy and owner/dormant policy]
    P --> U[Union and deterministic priority/ID sort]
    U --> C{Compare previous scope}
    C --> E[enter: baseline]
    C --> T[stay: dirty update if version changed and budget allows]
    C --> L[leave: destroy or dormant]
```

The explicit set contract is `enter = new - old`, `stay = new ∩ old`, and `leave = old - new`. Sphere and AABB shapes, hysteresis, multiple-witness union, duplicate suppression, boundary validation, and safe rejection of non-finite/negative inputs are covered by `test_ecs_replication`. Replication scheduling then sends complete records through the Break adapter, prioritizing higher-priority objects and deferring records that exceed the connection budget or outbound queue capacity.

## Thread Ownership and Lifecycle

```mermaid
flowchart LR
    subgraph LogicThread
        W[World/ECS mutation]
        S[Snapshot build and retain]
        A[AoI and replication state]
        G[Apply only validated complete deltas]
    end
    subgraph ReadOnlyWorkers
        D[Snapshot diff]
        C[AoI candidate computation]
    end
    subgraph NetworkThread
        R[Snowflake/Break adapter]
        Q[Owned bounded event and outbound queues]
    end
    W --> S
    S --> D
    S --> C
    D --> A
    C --> A
    A --> Q
    R --> Q
    Q --> G
```

The LogicThread owns mutable `World`, ECS structural state, schema registration, Real objects, Ghost maps, and connection scope state. Snapshot and AoI consumers may read only owned immutable values. Network callbacks and reactor workers handle bounded message views/copies and queue events; they must not call World/ECS/Lua/UI/RHI or mutate replication state directly. The adapter has one driver per reactor (`BREAK_NET_DRIVE_STEP` or its host-thread mode), and shutdown is terminate, join when applicable, destroy reactor, then publish stopped. The adapter's `timeout_ms` is currently compatibility-only because the underlying thread abstraction has no timed join.

Replication version safety is fail-closed: an object at `UINT64_MAX` cannot be registered again or marked dirty, and the rejection occurs before payload allocation, freeing, or version mutation. This is a terminal-version policy rather than an epoch rollover; callers must replace the object identity if they need a new version domain.

Lifecycle on a connection is: open connection state, compute scope, send baseline on `enter`, send dirty versioned payloads on `stay`, send destroy/dormant on `leave`, and discard all Ghost state on disconnect. Queue overload is reported without blocking the LogicThread; a later sync can retry unsent baseline or dirty records.

## Fragmentation and Validation Boundary

The transport payload limit is `BREAK_NET_MAX_PAYLOAD_SIZE` (64 KiB), and the total reassembly budget is `BREAK_REPLICATION_MAX_REASSEMBLY_SIZE` (16 MiB). `break_replication_fragment_payload()` rejects empty or over-budget payloads, rejects a zero fragment size, reports a caller-selected fragment size above the transport limit as `OVER_LIMIT`, and emits non-owning fragment views into the caller's payload. The caller releases only the metadata array with `break_replication_fragments_free()` and must keep the source payload alive until fragmentation is finished.

Each emitted fragment carries:

- `delta_id` and `base_id`;
- zero-based `fragment_index` and common `fragment_count`;
- fragment byte length and FNV-1a checksum.

`break_replication_reassembler_create(expected_base_id)` owns one in-progress delta assembly. `push()` validates non-empty data, transport size, base ID, checksum, index/count bounds, and rejects fragment counts or metadata allocations beyond the 16 MiB reassembly budget before allocating per-fragment state; it also rejects any `total_size` growth beyond that budget. It then fixes the first fragment's delta ID/count as the assembly identity. Later fragments with another delta/count are conflicts. Exact duplicate bytes return `DUPLICATE`; same-index bytes with different size/checksum/content return `CONFLICT`. Fragments are copied into reassembler-owned storage, so the input view may be temporary. Missing fragments return `INCOMPLETE`; only the final validated set produces a newly allocated contiguous payload and `COMPLETE`. The caller owns that result and releases it with `break_replication_reassembly_free()`.

Completion clears the assembly state. An incomplete or failed final allocation leaves collected fragments available for retry; `break_replication_reassembler_reset()` explicitly discards that state, and destroy also frees all owned fragment storage. The focused API has no timeout or eviction policy: the owning replication scheduler must bound lifetime and call reset/recreate on loss or expiry. The checksum is integrity validation, not cryptographic authentication. No Snowflake call and no World mutation belongs in this layer. The LogicThread applies only the fully reassembled result after its own base/schema/delta validation; the fragmentation API itself does not enqueue or apply deltas.

## Implemented vs Future Work

| Area | Implemented now | Not implemented / future boundary |
|---|---|---|
| Snapshot | Deep copy, generation-aware handles, canonical-ID schema hash, deterministic hash, refcount lifetime; LogicThread/structural-barrier build contract | Automatic barrier, mutex publication service, epoch reclamation; formal runtime/session publication integration |
| Delta | Immutable diff, base-world validation, generation prediction, staging final validation, ECS-owned deep clone, atomic replace commit, unchanged-on-failure behavior | Wire schema/tick fields, authority protocol; formal runtime/session integration |
| AoI | Grid, sphere/AABB, witnesses, flags, hysteresis, enter/stay/leave | Distributed spatial cells, occlusion/LOD policy, prediction; formal runtime/session integration |
| Replication | Real/Ghost records, baseline/dirty/destroy/dormant, budget and queue retry | Full authority handoff and client prediction/rollback; formal runtime/session integration |
| Transport | Break adapter queue boundary and owned payloads; Task 7 fragmentation/reassembly, checksum, reorder, duplicate/conflict, base validation, owned output, reset | Real Snowflake registration/socket send integration, timeout/eviction scheduler, cryptographic authentication |
| Logic | No network-thread mutation; LogicThread-owned apply boundary | Lua callbacks, editor RPC, online updates, security/authentication |

Distributed Cell services, cross-World persistent NetEntityId, client prediction, rollback, authority handoff, Lua logic integration, editor tooling, online schema updates, and security policy are deliberately outside this slice.

## Validation

Focused validation uses `test_ecs_replication`, `test_break_replication_fragment`, and, when Snowflake is enabled, `test_break_replication`. Earlier fragment and Snowflake replication focused evidence was **7/7** in normal, ASan, and TSan lanes, with independent fuzz smoke evidence of **5/5**. The Task 7 closeout record (2026-10-23, clean `build-sdd-t7`/`build-sdd-t7-asan`/`build-sdd-t7-tsan` trees, `BREAK_ENABLE_SNOWFLAKE=ON`): the focused runtime/ecs/net lane passes **16/16** in each of the normal, ASan+UBSan, and TSan trees; all five fuzz executables are explicitly built and `ctest -L fuzz` passes **5/5**; the full non-graphics/non-fuzz CTest run has 178 selected tests with **177 passed, 0 failed, and 1 platform skip** (`test_d3d12_dependency_gate`, Windows-only lane) out of 187 registered tests. `test_break_replication_fragment` passed in every lane in this record; it carries a pre-existing intermittent flake note parked outside this plan's commits. The historical `test_myui_text_layout` Hebrew boundary failure did not reproduce (the test passed in the full run); `test_vulkan` is graphics-labeled and was not exercised in this host run. Documentation changes are checked with `git diff --check`.


## 补充（2026-11-20）：arm64 ECS/replication 验证

arm64 lane 新增 `test_ecs`（45 例）、`test_ecs_system`（6 例）、`test_ecs_replication`（35 例）与 `test_replication_target_contract`，统一选择达到四十二项。原生与交叉 focused 均为 4/4，快照/增量/AOI 和事务回滚用例直接经 QEMU 执行，目标契约保持宿主 CMake 源码结构检查。

选择使用 `test_ecs(_system|_replication)?$` 与 `test_replication_target_contract$`，局部结尾锚点覆盖整个名称，防止未来派生前缀自动混入。本项证据不外推为 world streaming、网络传输或全量 arm64 覆盖。


## 补充（2026-11-23）：分片重组超时与驱逐

`break_replication_reassembler` 新增调用者时钟驱动的超时原语：`break_replication_reassembler_push_at(r, fragment, now, …)` 在接受分片（含完全相同的重复分片）时记录未完成 stream 的最近活动时间，结果与 `push` 一致；`break_replication_reassembler_expire(r, now, max_idle)` 在空闲达到 `max_idle` 时丢弃未完成 stream 并返回 true（`now` 早于记录时间视为 0 空闲，`max_idle=0` 立即驱逐）；`break_replication_reassembler_pending_bytes` 报告其占用的负载字节（不含每分片元数据，后者另有至多 16 MiB 的预算）。被拒绝的分片（CONFLICT、CHECKSUM_MISMATCH、BASE_MISMATCH、失败的 supersession 等）不刷新活动时间，因此无效分片无法让 stream 长期存活；完全相同的重复分片会刷新，这是有意的取舍：FNV-1a 不是认证，能重放已接受分片的一方本来也能伪造新分片，内存上限不变。由普通 `push` 开始的 stream 为“未计时”，`expire` 不驱逐它，之后同一 stream 的 `push_at` 也不会开始计时；要使用驱逐，应始终用 `push_at` 喂入分片。high-water 保留：更旧 delta 仍为 CONFLICT，被驱逐 delta 的迟到分片与完成后一样重新开始。模块不读墙钟、不新增结果枚举值。上文“fragment timeout/eviction 未实现”中的**驱逐原语**由此交付；周期性调用 `expire` 的调度器以及与 session/网络的接线仍未实现。


## 补充（2026-11-23）：多 delta 并发重组池

`BreakReplicationReassemblyPool` 在既有单流重组器之上提供固定槽位的多 delta 并发重组，不改变旧单流 API 或“较新 delta 取代旧流”的语义。本切片新增：

```c
size_t break_replication_reassembly_pool_expire(
    BreakReplicationReassemblyPool *pool, uint64_t now, uint64_t max_idle);
void break_replication_reassembly_pool_reset(BreakReplicationReassemblyPool *pool);
```

池按 `delta_id` 路由，槽位数为 1..64，所有活跃流共享创建时的 `max_pending_bytes` 负载预算。满槽或新增负载超预算返回 `OVER_LIMIT`，不覆盖活跃流且拒绝前后状态不变；完全相同的重复分片不重复计预算。完成或过期推进“已退出高水位”的最大值：严格小于它的新流返回 `CONFLICT`，等于它的迟到分片可重新开始，已经活跃的较旧流仍可完成。`completed_delta_id` 标识实际完成的 delta，payload 仍由 `break_replication_reassembly_free()` 释放。

`expire` 逐槽复用单流计时契约，只驱逐达到阈值的计时未完成流并返回数量；重复分片只刷新自己的槽，校验失败或冲突不刷新，时钟回退按 0 空闲，`max_idle=0` 驱逐全部计时流。`reset` 清空所有流、pending 计数和高水位，与同配置新池行为一致，同时保留槽位容量、负载预算和 expected base。所有池 API 均为所有者线程语义，不读墙钟，不引入锁、线程或网络调用。

`test_break_replication_fragment` 现为 **22/22**。测试覆盖三流独立过期、复位对照、高水位单调性、交织时非零 pending 字节，以及带 pending 数据销毁。八项定向变异（错误路由、满槽覆盖、漏 completed id、共享预算不累计、重复计预算、expire 漏槽、过期不推进高水位、reset 漏清 pending）均成功构建并被行为断言判红。完整 Vulkan 为 462 项注册、458 通过、4 条件 skip、0 失败；OpenGL 为 453 项注册、449 通过、4 条件 skip、0 失败；ASan+UBSan（含显式 leak 检测）与 TSan focused 均为 22/22、无诊断。

本项只交付传输无关的池原语。周期性调用 `expire` 的调度器、session/网络接线、真实网络与生产服务验收仍未完成；FNV-1a 仍不是安全认证。


## 补充（2026-11-24）：池预算范围与恢复/丢弃完成验收

`max_pending_bytes` 只限制池内各活跃流已接收、尚未完成或驱逐的**分片负载字节之和**，不是进程总 RSS 上限，也不包含全部分配。每个槽的分片元数据仍独立遵循单流原有 `BREAK_REPLICATION_MAX_REASSEMBLY_SIZE`（16 MiB）上限；池最多 64 槽，这些元数据及固定槽存储不共享 `max_pending_bytes`。完成时的拼装临时缓冲不计共享 pending；已移交调用方的 payload 也不再计入，其所有权和释放责任仍属调用方。因此不能由该配置推断总 RSS 或所有暂存内存的上限。

新增 `reassembly_pool_expire_releases_shared_budget_for_retry`：8 字节共享预算下，delta 59/60 共占 6 字节，单分片 delta 61 首次为 `OVER_LIMIT`；只驱逐较低 id 的 60 后 pending 降为 2 字节，原 61 分片重试完成，活跃较旧 59 随后完成，最终 high-water 仍为 61 并拒绝新 delta 60。新增 `reassembly_pool_complete_with_null_outputs_discards_and_recycles`：单分片完成时 `completed_delta_id`、`payload`、`payload_size` 全部为 NULL，仍返回 `COMPLETE`、pending 归零，容量 1 的槽可接收下一 delta，且高水位拒绝较旧流。

本次只补测试和文档，生产代码未变。focused normal、ASan+UBSan（显式 LSan）和 TSan 均为 **24/24**，无 sanitizer/leak 诊断。


## 补充（2026-11-24）：重组池周期过期调度

`BreakReplicationReassemblyPool` 新增 `break_replication_reassembly_pool_set_expiry_schedule`、`break_replication_reassembly_pool_disable_expiry_schedule` 和 `break_replication_reassembly_pool_tick`。调度默认禁用；set 启用或替换 `interval/max_idle` 并清纪元，第一次 tick 立即检查，后续仅在 `now-last_tick>=interval` 时执行一次 expire 并把纪元记录为本次 `now`。时钟回退不执行也不改纪元，长间隔不做 catch-up；`interval=0` 每次 tick 到期，`max_idle=0` 在到期 tick 清理全部计时未完成流。手动 expire 不推进纪元。

`push_at` 在校验、路由、容量与预算准入前先 tick，因此到期维护可先释放槽位；随后被拒绝的分片仍不刷新活动时间。disable 保留流并关闭调度、清纪元；reset 保留策略和创建配置、清空流与高水位并清纪元。所有入口仍为所有者线程串行语义，不新增分配、墙钟读取、锁、线程或网络调用。

TDD 先新增四组测试，三个缺失 API 的隐式声明在 `-Werror` 下构成编译 RED；实现后 focused 从基线 **24/24** 到 **28/28**。八项定向变异均成功构建并被行为断言判红：首次 tick 不立即执行 **27 通过/1 失败**，`>=` 改 `>` **24/4**，push 在准入后维护 **27/1**，回退按无符号差值 **27/1**，disable 后仍 tick **27/1**，reset 丢失策略 **26/2**，reset 保留旧纪元 **27/1**，长间隔循环 catch-up **27/1**；恢复后再次 **28/28**。

最终完整 Vulkan CTest 注册 **462** 项，**458 通过、4 条件 skip、0 失败**；OpenGL 注册 **453** 项，**449 通过、4 条件 skip、0 失败**。两者 skip 均为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计为执行通过。`ENGINE_USE_ASAN=ON + ENGINE_USE_UBSAN=ON` 且显式 `detect_leaks=1` 的 focused 为 **28/28**，TSan focused 为 **28/28**，均无 sanitizer/leak 诊断；未运行完整 sanitizer suite。

本项关闭“周期性调用 expire 的调度器”缺口，但应用仍必须在 owner tick/frame 调用 `pool_tick`，或由 `push_at` 触发维护；无流量且不 tick 时没有后台维护。session/网络接线、真实网络与生产服务验收仍未完成，FNV-1a 仍不是安全认证。


## 补充（2026-11-24）：分片重组池接入认证 Session

复制分片消息 `0x4009` 已注册为 v1、64 KiB、`AUTHENTICATED + IDEMPOTENT`，默认 registry count 在 crypto 开启/关闭时为 **30/29**。`BreakReplicationSessionBridge` 提供 create/destroy、open/close、send、tick、handler、poll/release 和 stats；它复用 `BreakReplicationReassemblyPool` 与 BRFG codec，不改变 snapshot、AOI 或 World delta 的线格式。

每个 connection key 在 open 时获得独立 pool 和 expected base；每连接 pending 乘积不能超过创建时的总预算，完成 queue 另有条数、单包和总字节上限。完成项按 FIFO 保存 connection、delta id 和 owned payload，只有 `poll_completed` 才执行 ownership-at-poll；`completion_release` 释放已取项，close 释放未取项和池，同 key 再 open 使用全新 high-water。stats 提供连接/pending/completion 快照以及 rejected、duplicate、completed、dropped、expired 计数。网络 handler 只重组并入队，不调用 aspect/World，不新增线程或锁。

两个真实 Snowflake loopback 用例验证 AUTH 后的乱序双 delta、相同 BRFG bytes 重复、错误 expected base 拒绝、FIFO/connection/delta/payload、poll 前 consumer 为 0，以及同 key 真实 close/reconnect 后不继承旧 high-water。bridge 现为 **19/19**，Session/wire/fragment 分别为 **43/43、9/9、28/28**。完整 Vulkan **464 通过 + 4 条件 skip/468，0 失败**，OpenGL **455 通过 + 4 条件 skip/459，0 失败**；skip 不计执行通过。ASan+UBSan（显式 `detect_leaks=1`）和 TSan focused 均 **4/4**，直接 case 计数同为 **19/19、43/43、9/9、28/28**，无诊断。

本项没有完成 **生产 core_app/editor 接线、aspect drain、World delta、可靠恢复或完整资产链**。后续 drain 仍需校验 `BRA1.schema_hash == expected_base` 并在所有者线程显式 apply；本项真实 loopback 不等于上述集成已经交付。


## 补充（2026-11-24）：AOI BRA1 包的 Session drain 边界

既有 AOI `BreakAspectReplication` 现在可通过 `BreakAspectSession` 把完成包交给远端 aspect store。open 的 expected base 固定为 `break_aspect_schema_hash(store)`，与 BRA1 内 schema hash 校验构成同一兼容边界。发送 fragment_size 收窄至 **65496**，不允许把 65536 数据片交给需要 40 字节头的 BRFG/v1。

网络 handler 不触碰 aspect/World。owner-thread 的 `break_aspect_session_drain` 才按 FIFO 调用 `break_aspect_apply`，每个 completion 都 release；apply 失败计入 rejected 并继续后续包，stats 保留 bridge 计数。`break_net`/`break_net_test` PUBLIC 传递 `break_online`，独立 link-only 测试 **1/1**。这只连接 aspect record，不定义 ECS snapshot/World delta 的线格式。

真实 socket 用例从 AUTH 后的 AOI enter/stay sync 产生 BRA1，经 0x4009 和 `poll_adapter` 到达 bridge。drain 前预 adopt 占位 handle 无 active aspect、revision 或可读字段；首次 drain 后 U32/I32=42/-17。内部 schema 不匹配的包被 drain 拒绝，原值不变；同 key close/reopen 后 delta 1 在旧 40/41 之后完成，最终值为 84/-34。三次发送/完成、consumer 0→3、applied/rejected/drained=2/1/3 均直接断言。默认 registry 负对照 **11/12**，恢复 **12/12**。

normal、ASan+UBSan（显式 `detect_leaks=1`）和 TSan focused 均为 **6/6、112/112**；aspect session/link/bridge/Session/wire/fragment 分别为 **12/12、1/1、19/19、43/43、9/9、28/28**。完整 Vulkan 注册 **463** 项，**459 执行通过、4 条件 skip、0 失败**；OpenGL 注册 **461** 项，**457 执行通过、4 条件 skip、0 失败**。四项为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。

**生产 core_app/editor 接线、World delta、可靠恢复和完整资产链仍未完成**。本项不改变 AOI、snapshot、delta 或 fragment/reassembly 的既有格式与高水位契约。


## 补充（2026-11-24）：core_app 的固定 POD 对象 AOI 复制

`core_app` 的可选 aspect transport 复用本节既有 AOI/fragment/session 组件，而不改变 ECS snapshot 或 World delta 格式。authoritative store 的槽 0 被保留，两个注册对象因此固定为 handle `{1,1}`、`{2,1}`，inbound store adopt 相同身份。schema 1..6 依次是 index、generation、x/y/z、flags；值只从现有两个 snapshot POD 实体读取。对象标记 `BREAK_AOI_OBJECT_ALWAYS_RELEVANT`，以零 witness 计算 AOI，scope 按连接保存且只在完整 sync 成功后推进。

`BreakAspectReplication` 负责 baseline/dirty 发送，`BreakAspectSession` 负责接收重组；只有 CoreAppThread 的显式 drain 调 `break_aspect_apply`，目标仅是 diagnostic inbound store。网络输入不会改变 simulation/World，也没有把共享 inbound handle 命名空间解释为按客户端权威合并。

真实 loopback 先验证两个固定 handle 的六类值与 snapshot 完全一致，再反序发送 3 个有效片及 1 个重复片，并发送 3 个 schema-mismatch 片。服务端 applied=1、rejected=1、drained=2、sent_fragments≥2、queue_depth=0、dropped=0；负对照移除 0x4009 handler 后为 **0/1**（0/0/0），恢复为 **1/1**。core_app network **12/12**、lifecycle **12/12**、ASan+UBSan **9/9**、TSan 直接目标 **7/7**、TSan 客户端 loopback **1/1**；两个 core_app TSan 场景受既有 Lua longjmp 环境限制。

**World delta、inbound 到 simulation、level rebaseline、可靠恢复仍未完成**；本项没有分布式 cell、预测回滚或完整资产链结论。


## 补充（2026-11-24）：ECS World snapshot/delta 的 BRWD/v1 表达

`world_delta_wire.{h,c}` 为既有 immutable snapshot 和 delta record 提供独立 BRWD/v1 编解码，不改变 `world_snapshot`、`world_delta`、AOI、BRA1 或 BRFG 的格式。60 字节消息头依次保存 magic/version/kind、schema/level、base/target id、base/target tick 和 record count；17 字节记录头保存 record kind、generation-aware u64 entity handle、component id 和 byte size。整数显式小端逐字节读写，count 上限 **1,048,576**，整包上限 **64 MiB（67,108,864 字节）**。

校验覆盖枚举范围、count/size 上限、精确剩余长度、零 handle/component、各 record 的 component/payload 形状、target tick 严格大于 base tick，以及 full 零 base 与 delta 非零 base id。full 只含 CREATE/ADD，delta 支持五种既有 record kind；canonical decode 的 payload 借用输入，重新编码与原文逐字节一致。失败输出清零，输入与 encode 输出缓冲按 API 契约保持不变。

重建继续使用 staging 隔离：full 从空 World 应用完整记录，遇到稀疏 entity index 时先创建临时占位、达到目标稀疏句柄后再销毁占位，因此 snapshot 不需要为缺失 index 伪造实体。delta 在 caller World 的 deep clone 上应用，先核对 base snapshot id/tick、schema hash 和 level generation。两边都重新构建 snapshot 并用 `break_world_snapshot_id` 验证 wire target id；schema/base/tick/hash 不符均拒绝，caller World 不变。

测试为 **21/21**：真实 4 实体、3 组件 full/delta 在同一 delta 中覆盖五种记录，另有宽 u64 id/tick、空记录 full、最大尺寸记录、稀疏 full 和 3–16 轮 canonical re-encoding。deterministic fuzz **2000** 次（534/1324/142 为 accepted/rejected/over_limit），libFuzzer **20000 runs**，均无发现。

本模块不直接写调用方 World，也不接 session、bridge 或 runtime owner drain。跨 level rebaseline、ACK/恢复、权威应用和生产启用仍未完成。

最终完整 CTest：Vulkan **471 注册、467 执行通过、4 条件 skip、0 失败**；OpenGL **462 注册、458 执行通过、4 条件 skip、0 失败**。五项 focused ASan+UBSan（`detect_leaks=1`）与 TSan 均为 **5/5 CTest、146/146 直接测试**，无诊断；条件 skip 不计执行通过。


## 补充（2026-11-24）：BRWD owner drain、ACK 历史与 full 恢复

`world_session.{h,c}` 现已把 World snapshot/delta 接入认证 Session。0x400A 的 BRFG base 是协议/schema/level 派生的固定 stream epoch；BRWD 内的 base/target snapshot id 才参与 delta 基线判断。接收 handler 只重组并入队，owner-thread 的 `break_world_session_drain` 先按连接取出 completion，再 decode、核对 confirmed base。delta 用 `break_world_delta_wire_rebuild` 重建并验证 target hash，再通过 `break_world_delta_apply` staging 提交；full 则在空 staging World 重建并验证 target 后原子替换 destination，不经过旧 World 的 allocator-history delta。任何 base/schema/level/hash/apply 失败都保留 World 和 baseline。

恢复由 0x400B 的 32 字节 BRWC 控制完成。ACK 包含 delta id、target id/tick；NEED_FULL 的 delta id 为 0，target 是接收方 last-good id/tick，并在每连接每 N tick 最多产生一次。发送方保存有界未确认历史：ACK 必须精确匹配三元组并裁剪到该项，full 在末片成功前不破坏旧历史。未知 confirmed baseline 或 NEED_FULL 会产生 fresh-delta-id full；entry/byte/packet 预算压力也会尝试 full，但若 full 本身超过 packet cap，publish 返回 INVALID，不消耗历史或 delta id。OVERLOAD 保存原 snapshot、BRWD bytes 和 fragment cursor，后续 publish 即使收到不同 World/tick 参数也只续发原 attempt。重连清空接收 baseline、发送 confirmed/history、pending control 和序号。

新增 recovery **6/6** 覆盖限速与控制线格式、ACK 裁剪、full/fresh id、entry/byte 上限、packet cap、OVERLOAD 字节一致性和重连清零；真实 loopback **2/2** 覆盖 AUTH、乱序重复、drain 后 snapshot id、base mismatch→NEED_FULL→full，以及移除/恢复 0x400A 的负对照。与 world session **11/11**、bridge **20/20**、aspect **12/12**、Session **43/43**、wire **9/9**、fragment **28/28**、ECS **35/35**、world delta wire **23/23** 合计 **189/189**。normal focused CTest **11/11**；ASan+UBSan（detect_leaks=1）与 TSan 九项 focused 均 **9/9**，八项变异均判红并恢复。

完整 Vulkan **463/467 执行通过、4 条件 skip、0 失败**；OpenGL **461/465 执行通过、4 条件 skip、0 失败**，skip 不计通过。**core_app 启用、生产 level rebaseline 策略、跨连接共享 World、跨 World 持久身份和权威 simulation 合并仍未完成**。本节只建立库级 at-least-once/final-consistency 边界，不声明 exactly-once 或完整资产链。


## 补充（2026-11-24）：core_app BRWD target 的 drain-only 重建证据

真实 core_app loopback 将库级 World session 契约推进到应用边界：客户端收到服务端 BRWD full/delta 后，以反序分片和每包一个重复片驱动真实接收桥。两个 completion 都先保持 World snapshot id、entity 状态和 confirmed baseline 不变，只有 `break_world_session_drain` 后才用 target tick 重建 snapshot，并要求其确定性 id 等于线上服务端 target id。一次实际运行的接收侧计数为 full=1、delta=1、target_matches=2、pre_drain=2、duplicates=2、reversed=9。

反向诊断输入先形成一个 full baseline，再发送篡改内部 base snapshot id 的 delta。服务端保留 last-good World 并返回 NEED_FULL；恢复 full 的 ACK 再次确认 diagnostic target id。服务端最终 applied=2、need_full=1、rejected=1，非 network trace 与离线运行一致，证明这些 apply 没有进入权威 simulation。移除 0x400A handler 时上述反向 apply 不发生，恢复 handler 后合同重新通过。

本项不引入跨 World 持久身份、预测回滚或资产依赖解析。**生产 level rebaseline、跨连接共享 live World、Runtime Core 映射、权威 simulation 合并和完整资产链仍未完成**；库级 World session 的既有验证与远端收据保持原记录，不在本节重复。


### 最终 HEAD 验证补充（2026-11-24）

代码与测试提交 `13d74092e52b084e8036c9d0324abd99079f584c` 的完整 CTest 实际结果：OpenGL 注册 **477**，**473 执行通过、4 条件 skip、0 失败**（310.06 s）；Vulkan 注册 **479**，**475 执行通过、4 条件 skip、0 失败**（297.11 s）。两项 skip 均为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。World loopback、clean-room 与两个 core_app archive 契约在两套后端均实际通过。后续仅追加验证文档，最终文档 HEAD 的 naming 门禁为 **2/2**；不重跑已完整通过的套件，不预写远端结果。


## 补充（2026-11-24）：ECS World stream 的显式 epoch 再基线

`BreakWorldSession` 现在支持 owner 显式、非零且严格递增的 level 换代。新 stream epoch 仍由 protocol version、schema hash 和 level generation 派生。pool/bridge 复用固定 slot 与 connection/completion 存储完成无分配复位，清 pending、retired high-water 和旧 completion；每连接再清 baseline、confirmed、history、attempt 与控制状态，保留 key 和 history 数组。接收 World 不因换代立即清空，而是在新 full 成功 drain 前保持旧内容；没有新 baseline 的 delta 只产生 NEED_FULL。full 仍在空 staging World 重建并验证 target 后原子替换，随后该连接才建立新 baseline；发送侧也须当前 ACK 后才发 delta。

初始代继续使用 32 字节 BRWC/v1。新代以 40 字节 BRWC/v2 在 offset 32 携带 level，outer/payload version 均为 2；精确版本、长度和当前 level 是控制修改 history/confirmed/force_full 的前置条件。这样即使 delta id、snapshot id 和 tick 跨代复用，旧 ACK 也不能碰撞新 history。BRWD/v1 的 60 字节头、record 编码和 target 重建规则不变。

真实 loopback 在同一 AUTH/TCP 连接完成 7→8，旧 epoch 反序/重复片及旧 v1/v2 控制不推进 World、baseline 或 history；新 full 前 delta 被拒绝并请求 full，新 full drain 后 snapshot id 等于新 target，当前 ACK 后才发布 delta。断言同时保留旧 World 到成功 drain 的边界和连接 key/session/TCP 身份连续性，不直接注入 completion。

本项不选择或加载资产，不做自动换级、schema online migration 或混合 level，也不实现共享 live World、Runtime Core 映射、权威 simulation 合并、跨 World 持久身份和完整资产链。AOI/BRA1 语义不变；既有集成复验收据不重复，本补充不预写远端结果。


## 补充（2026-11-25）：immutable snapshot 短锁 publication 与逐连接 delta 链

新增 publication 只发布 ECS structural barrier 后构建的 immutable snapshot。acquire/replace/close 的短锁不包裹 build、diff、AOI、编码、分片、发送、drain 或回调；acquire 在锁内 retain，replace 先完成准入再交换 current，旧 publication 引用在锁外 release。publish/close 是 single-owner 操作；destroy 前先 close 并停止并发 publication API。lease 不保存 publication 指针，依靠 snapshot refcount 在 replace/close/destroy 后保持旧字节可读，并由 lease release 最终释放、清零。

准入要求 target/schema/tick/level/closed/epoch 全部有效，失败保持 current 与元数据原子不变；同 level tick 严格递增，高 level 可复用同一 snapshot 并重置 tick。session 发布 borrowed target 时再检查当前 level，每个连接的 attempt/history 独立 retain。于是一次 S1/S2/S3 构建可以 fan-out 到多个连接，而 AOI/diff 使用各连接自己的 confirmed/newest-unacknowledged base；ACK、NEED_FULL、history、OVERLOAD 与 rebaseline 不跨连接传播。active OVERLOAD attempt 保留原 target、BRWD bytes 和 fragment cursor，优先于任何新输入。

真实双连接 socket/AUTH 用例同时验证交错收片、A 背压不妨碍 B、A NEED_FULL 不强迫 B full、B 的未确认 S2 作为 S3 base，以及两个 World 在各自 drain 前不变。释放调用方 S2/S3 lease 后 diff/ACK 仍有效；level 7→8 后旧 S1 lease 可读但不能发布，新代两连接均 full。普通和 ASan+UBSan/LSan focused 均 39/39，TSan library/server-socket 13/13；完整 core_app TSan 仍受既有 Lua longjmp 限制，混合客户端运行不冒充服务端覆盖。

这里共享的是只读 snapshot，不是可变 World，也不是通用 epoch/hazard 回收框架。跨连接共享 live World、跨 World 持久身份、权威 simulation 合并、Runtime Core 映射、预测回滚、自动换级与完整资产链仍未实现；AOI/BRA1 语义不变，不预写远端结果。


## 补充（2026-11-25）：Runtime 标量控制与 ECS 数据面的边界

独立 Runtime bridge 现在能把 open、close、rebaseline、ACK、NEED_FULL 交给既有 World Session。其 owned command 固定 **56 字节**：u32 kind/reserved_zero 与六个 u64（connection key、connection epoch、level、delta id、target snapshot id、target tick）。bridge 分配的非零单调 `connection_epoch` 隔离同 key 重连；它不等于 level、queue generation 或 publication epoch。完整 correlation 独立穿过 bus/queue/BRWC envelope，不改 BRWD、snapshot id 或网络 sequence。

生产者只复制标量，只有 owner drain 能调用 World Session。control queue 满不改变 World，排空后同内容/cid 可重试；OUTBOUND 饱和保留原控制及 level/epoch/cid，下一次先重试再继续 FIFO，每次 OVERLOAD 计数且 applied 只一次。close 停止新提交但保留 FIFO/pending drain；pending 非零 destroy=false 且资源保留，清空后 destroy=true，调用方随后才销毁 session/publication。admission 默认 false 保持全局 256，显式 true 的既有双连接公平行为不变。

**这里没有实现 Runtime snapshot/lease/BRWD/BRFG 数据面映射**，immutable publication、AOI、completion 和 authoritative World 不会因此自动接入 Runtime；Coordinator 自动注册、跨连接共享 live World、权威 simulation 合并与完整资产链也仍未完成。本节只追加本地控制面证据，不预写远端结果。


## 修订（2026-11-25）：标量控制共享 Bus 的计数与生命周期

Runtime 标量控制的 direct submit 不再 Bus fan-out，而是只 copy/enqueue 到目标 adapter；外部合法 `0x5753` publish 仍可到达每个订阅者，并仅在各自 drain 时改变对应 World Session。`submitted` 只计 direct 成功，`drained` 包括所有实际消费；pending 与 stats.queued 取 Runtime queue 的 `enqueued-dequeued`，pending 另加 transport control，避免外部消息造成无符号下溢。

destroy 现在先 close/退订再判断真实 pending，false 后没有新 ingress，旧 FIFO/pending 继续由 owner drain，成功重试不重复退订；epoch 耗尽是计数的 REJECTED。该修复不涉及 snapshot/lease/BRWD/BRFG 数据面、AOI、publication epoch 或权威 World 合并，World Session 仍只能从 owner drain 调用。
## 补充（2026-11-24）：重组元数据独立预算

复审发现，原池只按首片 payload 检查共享预算，而 `fragment_count` 对应的 fragment、ownership pointer 和 received bitmap 三个数组只受“每流 16 MiB”限制。小分片因此可在 64 条流上放大为约 870 MiB 动态元数据，payload 统计仍只有数十字节。

现在每条流记录三个数组的实际 `metadata_bytes`，池在分配前按 `fragment_count × (sizeof(BreakReplicationFragment) + sizeof(uint8_t *) + sizeof(uint8_t))` 检查共享元数据余额；complete、expire 和 reset 对称扣回。原 `break_replication_reassembly_pool_create` 保留，默认整个池最多 16 MiB 动态元数据；新增 `..._create_with_metadata` 允许调用方设置更低上限，`..._pool_metadata_bytes` 提供实际占用。固定池槽位、payload 与完成队列仍分别核算。

`BreakReplicationSessionBridgeConfig` 新增必填的 `max_metadata_bytes_per_connection` 和 `max_total_metadata_bytes`，与 payload 一样校验连接乘积且每连接上限为 16 MiB。bridge stats 新增 `pending_metadata_bytes`。零初始化配置若未设置这两个字段会明确创建失败，不会回退到无界分配。

新增池用例覆盖超限原子拒绝、重复片不重复计费、expire/reset/complete 释放；session 用例在真实 BRFG handler 入口拒绝 250000 片声明，并检查第二条流无法抢占剩余元数据。合入上游 rebaseline 后，普通及 ASan+UBSan 的 fragment/wire 分别为 **30/30、9/9**，无诊断。Snowflake session/socket 结果以新增 CI job 为准，不用本地未启用 Snowflake 的全量套件代替。

## 补充（2026-11-25）：Runtime snapshot notice 数据面的真实双 socket loopback 验证

本节只记录通过真实双 socket loopback 对 Runtime snapshot notice 数据面做端到端验证得到的本地证据，不改写上面的历史收据，也不预写远端结果。

immutable publication 仍只保留 latest-current：`break_world_snapshot_publication_publish` 以严格单调递增的 `publication_epoch` 替换当前快照，`break_world_snapshot_publication_acquire` 返回独立引用的 lease。loopback 测试先 publish E1，再 publish E2 覆盖 current；随后 `break_world_snapshot_lease_release` 把 lease 的 `snapshot/level_generation/publication_epoch` 清零，而调用方对 E1 的引用释放后，Session 上仍 pending 的 active attempt 继续独立持有 E1，续发字节与 `encode_full(E1)` 逐字节一致且不等于 E2。这坐实了 lease/epoch 与 snapshot id 是三类不同的身份：lease 是短锁引用，`publication_epoch` 是发布代次，snapshot id 是内容标识；adapter 判账用 epoch，wire 续发用 attempt 持有的 snapshot id，不依赖调用方指针寿命。

真实路径是 snapshot build → publication publish → direct notice（`submit_publish_current`）→ owner `drain` → 每连接 `break_world_session_publish_snapshot` → BRWD/BRFG 分片 → AUTH socket；入站侧每连接各自的 remote World 独立 drain，两条入站 S1 不会写进同一个 World。**这里仍然没有实现 AOI、共享 live World 或权威 simulation 合并**：每连接是独立的 outbound 快照流与独立的入站 World，没有可见性裁剪，也没有把多个连接合并到同一权威世界。

## 补充（2026-11-26）：跨 World 持久身份

World 的 `Entity{index, generation}` 只在所属 World 内有效，随 World 一起消失。`engine/src/ecs/net_entity_map.{h,c}`（属于 `break_ecs_replication` 与 `break_ecs_replication_test`）提供跨 World 的网络身份 `BreakNetEntityId`（u64，0 表示无）：对象迁入新 World（换级、cell 交接、重建的 inbound World）时把同一个 id 重新绑定到新 Entity，线上名字不变。

- **分配**：`bind_new(map, world_key, entity, &id)` 从 `first_id` 起严格递增分配，release 后也不复用，因此线上的过期 id 不会指向别的对象。`adopt(map, id, world_key, entity)` 登记别处（如权威端）分配的 id，并把本地分配器推到它之后。分配到 `UINT64_MAX` 之后为 `EXHAUSTED`，失败关闭。
- **一一对应**：每个 id 只绑定一个 `(world_key, Entity)`，每个 `(world_key, Entity)` 至多一个 id；重复绑定为 `CONFLICT` 且不改变状态。`rebind(map, id, world_key, entity)` 把已有 id 移到新位置，目标已被其他 id 占用为 `CONFLICT`，重绑到当前位置为 `OK`。
- **查询**：`entity(map, id, &world_key, &entity)` 与 `id(map, world_key, entity, &id)` 双向查找；`world_key` 是调用方选的 u32（例如关卡代际），映射表从不解引用 World。
- **有界**：最多 `capacity`（≤ 65536）个活绑定，满为 `OVERLOAD`；只在 create 时分配。非线程安全，由拥有 World 的线程（LogicThread）持有。
- **验证**：`test_net_entity_map` 8/8（normal/ASan+UBSan/TSan），覆盖配置校验、单调不复用、双向查找、跨 World 重绑、冲突、满表与释放、adopt 推进分配器、id 空间耗尽。五项变异判红：adopt 不推进分配器、rebind 不查占用、耗尽检查去掉、admit 不查 `(world_key, Entity)` 占用、rebind 冲突判定失效。arm64 QEMU lane 已加入该测试。

边界：本节只交付身份映射本身。它尚未接入 BRWD/aspect 线上格式、World snapshot/delta 或 core_app 换级路径；权威 simulation 合并、inbound apply、预测回滚、共享 live World 与 AOI 裁剪仍未实现。本节不预写远端结果。

## 补充（2026-11-26）：按连接的 AOI 快照裁剪

`break_world_snapshot_filter(snapshot, keep, user)`（`engine/src/ecs/world_snapshot.{h,c}`）从一个 immutable snapshot 派生出只含 `keep` 谓词所接纳实体的新 snapshot，并复制这些实体的组件字节；视图不引用原 snapshot，原 snapshot 可先释放。tick 与 schema hash 继承自原 snapshot，hash/id 与 `break_world_snapshot_build` 对同一组实体的计算完全相同（二者共用内部 `snapshot_seal`）。因此过滤视图可以直接进入既有 `break_world_delta_diff`/`apply` 链：两个视图之间的 delta 只描述该连接可见的实体，进入范围的实体作为新增、离开范围的作为删除。

典型接线：对每个连接用 `break_aoi_compute` 得到 scope，传入一个按 scope 判定的谓词得到视图，再以该连接上次 ACK 的视图为 base 做 diff。谓词在调用线程上按 snapshot 顺序逐实体调用一次；NULL snapshot/谓词或分配失败返回 NULL。

验证：`test_world_snapshot_filter` 5/5（normal/ASan+UBSan/TSan），覆盖只保留被接纳实体及其字节且原 snapshot 释放后视图仍有效、视图 hash/id 与直接 build 同一组实体一致、空客户端经 baseline 与 enter 两个 delta 后与目标视图 hash 相同、真实 AOI 球形 witness 驱动裁剪、空视图与 NULL 参数。四项变异判红：忽略谓词、tick 偏移、字节偏移错误、id 与 hash 脱钩。`test_ecs_replication` 35/35 不变。arm64 QEMU lane 已加入该测试。

边界：本节只交付裁剪原语；尚未接入 `BreakWorldSnapshotPublication`、world session 的逐连接 delta 链或 core_app 的 `--world-replication`，所以生产路径仍向每个连接发送完整 World。AOI 的实体 id 与 World Entity 的对应由调用方决定（测试中用 `index | generation << 32`）。本节不预写远端结果。

## 补充（2026-11-26）：World session 的按连接 AOI 过滤发布

`break_world_session_publish_filtered(session, connection, world, tick, keep, keep_user)`（`engine/src/ecs/world_session.{h,c}`）是 `break_world_session_publish` 的 AOI 版本：先对权威 World 构建完整 snapshot，再用 `break_world_snapshot_filter` 按该连接的谓词裁剪，把裁剪后的视图交给原有的 attempt/delta 链。该连接的 history 与 confirmed baseline 保存的就是它自己的过滤视图，所以 delta 的 base 与 target 都在同一连接的可见范围内；实体进入范围表现为新增，离开范围表现为删除，各连接互不影响。

行为约束：`keep` 为 NULL 时与 `break_world_session_publish` 完全相同；已有未完成 attempt 时只续发，不重建也不重新过滤（与未过滤版本一致）；中间的完整 snapshot 在过滤后立即释放，过滤视图的所有权交给 attempt，失败路径由 `world_session_build_attempt_from_snapshot` 统一释放。谓词在调用线程上按 snapshot 顺序逐实体调用一次。

验证：`test_world_session_recovery` 27/27（原 23 例，新增 4 例；normal/ASan+UBSan 含 leak 检测/TSan 均 27/27），新增用例覆盖：只发送范围内实体且远端重建的 snapshot id 等于过滤视图 id、`keep == NULL` 等同未过滤发布、两个连接使用不同谓词时各自收到不同视图、范围变化后同一连接先收到 full 再收到以自身过滤视图为 base 的 delta 且远端重建结果与目标视图一致。四项变异判红：忽略过滤、非 NULL 谓词也走未过滤发布、NULL 谓词返回 INVALID、过滤发布强制 full。`ctest -L "ecs|replication|session|runtime_core"` 34/34。

边界：只关闭库级 world session 的逐连接过滤发布。`BreakWorldSnapshotPublication` 的共享 target fan-out、Runtime adapter 的 direct notice 路径与 core_app `--world-replication` 仍向每个连接发送完整 World，没有接入该函数；如何从 `break_aoi_compute` 的 scope 生成谓词、`BreakNetEntityId` 与 World Entity 的对应、以及 ACK 与范围变化之间的 baseline 复用，由后续切片接入。权威 simulation 合并、inbound apply、预测回滚、共享 live World 仍未实现。本节不预写远端结果。

## 补充（2026-11-26）：AOI scope 到过滤谓词的适配器

`break_net_entity_scope_keep`（`engine/src/ecs/net_entity_map.{h,c}`）把一条连接的可见 `BreakNetEntityId` 集合变成 `BreakWorldSnapshotEntityFilter`，直接喂给 `break_world_snapshot_filter` 或 `break_world_session_publish_filtered`。`user` 是 `BreakNetEntityScope{map, world_key, ids, count}`：谓词用 `break_net_entity_map_id(map, world_key, entity, &id)` 把 snapshot 的 World Entity 解析成稳定 id，id 在 `ids` 集合中才保留。这样 scope 基于跨 World 稳定身份而非 World 局部 Entity，级别切换或 cell 交接后 World 重建、Entity 变化时，连接的可见集合仍由同一组 id 表达。

语义：没有绑定 id 的实体（`NOT_FOUND`）、id 不在集合中的实体、以及 `world_key` 不匹配的实体都被裁掉；NULL scope、NULL map 或 NULL snapshot 一律保留空（返回 false），不崩溃。查找是 O(count) 线性扫描，与 AOI scope 规模相称，且只在所有者线程发布时调用。典型用法：对每条连接用 `break_aoi_compute` 得到 scope id 集合，填 `BreakNetEntityScope` 后调用 `break_world_session_publish_filtered(session, connection, world, tick, break_net_entity_scope_keep, &scope)`。

验证：`test_net_entity_map` 新增 2 例（共 10 例，normal/ASan+UBSan 含 leak 检测/TSan 均 10/10）：范围外实体被裁、未绑定实体与错误 world_key 被裁、NULL 参数保留空。两项变异判红：成员判定恒真、NULL map 不拒绝。第三项“去掉查找失败的早返回”是等价变异：查找失败时 id 保持 0，而分配的 id 恒为非零，成员循环本就返回 false。`ctest -R "test_net_entity_map|test_world_snapshot_filter|test_ecs_replication"` 3/3。

边界：这是把 scope 接到过滤发布的最后一块库级胶水；`BreakNetEntityId` 与 Entity 的绑定（bind/adopt/rebind）仍由调用方维护，`break_aoi_compute` 输出到 `BreakNetEntityScope` 的组装、以及 Publication/Runtime adapter/core_app `--world-replication` 是否启用过滤，仍由各自后续切片决定。本节不预写远端结果。

## 补充（2026-11-26）：共享发布 target 的按连接 AOI 过滤

`break_world_session_publish_snapshot_filtered(session, connection, target, level_generation, keep, keep_user)`（`engine/src/ecs/world_session.{h,c}`）是 `break_world_session_publish_snapshot` 的 AOI 版本：对一个共享的 immutable `target` 按该连接的谓词裁剪出私有视图，再进入 attempt/delta 链（strict_tick，同非过滤版本）。`target` 是借用且不被修改，所以调用方可以把一份已发布的快照 fan-out 给多条连接，每条用不同 scope 得到各自的视图；这正是 publication 共享 fan-out 路径（`BreakWorldSnapshotPublication` + Runtime adapter）需要的按连接裁剪原语，区别于 `break_world_session_publish_filtered`（对权威 World 现场构建再裁剪）。

行为约束：`keep` 为 NULL 时与 `break_world_session_publish_snapshot` 完全相同；已有未完成 attempt 时只续发，不重新过滤；过滤视图拥有权交给 attempt，`target` 的引用计数不变；过滤失败返回 INVALID。

验证：`test_world_session_recovery` 29/29（原 27 例，新增 2 例；normal/ASan+UBSan 含 leak 检测/TSan 均 29/29）：一份共享 target fan-out 给两条连接、各自得到与独立 `break_world_snapshot_filter` 视图相同的 target id 且共享 target 实体数不变、`keep == NULL` 等同未过滤。两项变异判红：忽略过滤直接用 target、NULL keep 也走过滤路径。

边界：这是共享 fan-out 路径的按连接裁剪原语；core_app `net_world_publish_runtime` 与 Runtime adapter 尚未调用它（仍发送完整视图），AOI scope 到谓词由 `break_net_entity_scope_keep` 提供、scope 的生产组装与启用由后续切片接入。本节不预写远端结果。

## 补充（2026-11-26）：按连接过滤发布回传目标身份

`break_world_session_publish_snapshot_filtered_id`（`engine/src/ecs/world_session.{h,c}`）与
`break_world_session_publish_snapshot_filtered` 行为相同，但回传该连接实际 target 的 id/tick：
`keep` 非空时是过滤视图的 id/tick，`keep` 为 NULL 时是共享 target 自身的。这解决
`docs/design/runtime_world_aoi_integration.md` 记录的约束——Runtime adapter 的 attempt/epoch
对账需要“该连接应得的目标 id”，而各连接过滤视图的 id 互不相同。`publish_snapshot_filtered`
现在是 `_id(..., NULL, NULL)` 的薄封装。输出只在 OK/OVERLOAD（存在新建或续发 attempt）时写入，
续发路径在续发前从 `state->attempt.target` 取出 id/tick（续发成功后 attempt 会把 target 移交 history 并清空），因此续发以 OK 完成时同样写出参；两个 out 指针均可为 NULL。续发回传的是旧 attempt 的
身份而不是本次 `target` 的，调用方不能据此把续发记到当前 epoch；Runtime adapter 在续发时只用
lease 身份对账（2026-11-27 修复，见 `docs/design/runtime_world_aoi_integration.md` 变异检查更正）。

验证：`test_world_session_recovery` 31/31（原 29 例，新增 2 例；normal/ASan+UBSan 含 leak 检测/
TSan 均 31/31）：过滤发布回传视图 id/tick（≠ 共享 target）、NULL keep 回传 target 自身 id/tick
且允许 NULL 输出。两项变异判红：回传 target id 而非视图 id、完全不写输出。

边界：仅库级原语与回传；Runtime adapter 改用它对账、core_app 启用过滤仍由后续切片按
`runtime_world_aoi_integration.md` 实施。本节不预写远端结果。

## 复查记录（2026-11-26）：过滤实现的两处可疑点经核实不是缺陷

对已推送的 `break_world_snapshot_filter` 做了一次针对性复查，重点是「测试只走顺利路径」这类
盲区（同日在重试队列排空里确实发现过这种缺陷）。两处最初判断为可疑，核实后都不是缺陷，
记录在此以免后来者重复怀疑或「修」掉正确代码：

1. **中途失败的清理路径**：失败分支调用 `snapshot_destroy(view)`，而 `view->entity_count`
   此时已被设为最终的 `kept_count`，但只填充了 `slot` 个条目。`snapshot_destroy` 会一直循环到
   `entity_count` 去 `free(entities[i].components)`。看似会释放未初始化指针——但
   `view->entities` 由 **calloc** 分配，未填充条目的 `components` 为 NULL，`free(NULL)` 合法。
   不是缺陷；这条依赖 calloc，改成 malloc 就会变成真缺陷，所以不要改那次分配。
2. **谓词返回不一致**：两趟遍历之间若 `keep` 对同一实体给出不同答案，计数与拷贝循环可能
   不一致。实际实现第一趟把结果记进 `kept[]` 数组，第二趟只读 `kept[i]` 而不再调用 `keep`，
   所以谓词每个实体恰好被调用一次，不一致的谓词无法让两趟脱钩。这是正确结构。

**覆盖缺口与随后发现的真缺陷**：`engine/src/ecs/world_snapshot.c` 原本没有分配失败注入钩子，
上述清理路径与其余 OOM 分支从未被测试执行过。随后按 `editor_test_hooks.h` 的模式新增了
`world_snapshot_test_hooks.h`（仅 `BREAK_WORLD_DELTA_TESTING` 构建可见，生产归档经 `nm` 核实
不含任何 `break_world_snapshot_test_*` 符号），并写了逐个预算扫描所有分配点的用例。

扫描**立刻**在 `break_world_snapshot_build` 里打出一个 NULL 解引用崩溃（ASan：SEGV at
`snapshot_destroy`）。原因：build 在分配实体数组**之前**就把 `entity_count` 设为 `live_count`；
实体数组分配失败时走到 `snapshot_destroy`，它循环 `entity_count` 次去读 `entities[i]`，而
`entities` 为 NULL。这条路径在生产构建中同样可达（只要 calloc 返回 NULL），只是从未被执行。

注意它和上面第 1 点的区别：filter 的清理之所以安全，是因为 view 的实体数组先分配成功、
calloc 置零后才进入逐条填充；build 的清理则是在**实体数组本身分配失败**时触发，此时连
被置零的数组都不存在。上一版复查记录只看了 filter 一侧，把「依赖 calloc 所以安全」的结论
不加区分地写得像是覆盖了整个 OOM 路径，是不准确的，这里更正。

修复：`snapshot_destroy` 在遍历前检查 `entities` 非空。修复后同一扫描在 ASan（含 leak 检测）
下 6/6 通过，无泄漏。

## 复查记录（2026-11-26）：同类清理缺陷的横向排查

修复 `snapshot_destroy` 的 NULL 解引用后，横向排查了 `break_ecs_replication` 其余分配点是否有
同一模式（count 在其数组分配之前被赋值、且 destroy 用 count 驱动遍历内层指针）：

- `world_delta_wire.c`：`records` 在使用前分配，失败即返回；`break_world_delta_wire_clear`
  只做平坦 `free(records)`，无 count 驱动的内层遍历。安全。
- `net_entity_map.c`：`capacity` 在 `slots` 分配成功**之后**才赋值，失败路径只 `free(map)`。
  是正确顺序（恰与崩溃点相反）。安全。
- `world_delta.c`：两个并行数组无条件 `free`（`free(NULL)` 合法），`break_world_delta_release`
  平坦释放，无 count 驱动内层遍历。安全。
- `world_snapshot_publication.c`：单一结构体分配，失败只 `free` 自身。安全。

结论：该崩溃模式仅存在于 `world_snapshot.c` 的两段式结构（entity 数组与其内层 component 数组），
build 与 filter 共用 `snapshot_destroy`，两处已由同一个 `entities != NULL` 守卫覆盖。不是跨模块
的系统性缺陷。

## 补充（2026-11-27）：可靠的每 epoch 广播

`BreakWorldSnapshotPublication` 只保存最新快照：读得慢的一方会跳过中间发布的 epoch，这是有意的 coalesce 语义。需要每个 epoch 都送达时，使用新增的 `BreakWorldSnapshotLog`（`engine/src/ecs/world_snapshot_log.{h,c}`，编入 `break_ecs_replication`）。

- **模型**：环形保存最近 `capacity` 个快照（1..1024）；每个读者（1..256）有自己的下一个 epoch，`read` 按 1、2、3……的顺序交出，不跳过。epoch 从 1 开始，每次发布加 1；快照的 tick 必须大于上一个快照的 tick，tick 0 因此也被拒绝。
- **满时的策略**：只有发布需要最旧快照的槽位时才丢弃它。若此时仍有读者没读到它：
  - 默认返回 `FULL`，什么都不变，由生产方稍后重试，不丢失任何 epoch。
  - 设置 `evict_slow_readers` 时，驱逐这些读者，每个读者只计一次 `evicted_readers`，被驱逐后不再阻塞日志。它的下一次 `read` 返回一次 `LAGGED`，之后从最旧的保留 epoch 继续。中间缺失的部分要当作新的基线处理：对 World 复制来说，就是改发 full 快照，而不是 delta。
- **读者**：后加入的读者从加入之后的下一个 epoch 开始；移除读者后，它阻塞的快照不再等待它，id 可复用。`backlog` 返回尚未读取的 epoch 数；对被驱逐的读者，返回它在 `LAGGED` 之后将读到的数量。
- **线程**：所有调用共用一把内部互斥锁，发布、读取和读者管理可以在不同线程上进行。lease 持有自己的快照引用，日志销毁后仍然有效。

**测试**：`test_world_snapshot_log` 8 例，先以链接失败为 RED。覆盖：
- 两个读者按序读到全部 epoch，读取与发布交错。
- 慢读者导致 `FULL`，腾出一个槽位后重试得到下一个 epoch。
- 驱逐恰好发生在第一次需要该槽位的发布上，并且只计一次；`LAGGED` 之后从最旧的保留 epoch 继续。
- 后加入的读者从下一个 epoch 开始。
- 移除读者后释放它阻塞的快照，id 可复用。
- 配置、schema、tick 和参数校验，非 OK 结果把 lease 清零。
- lease 比日志活得久。
- 两个读线程对一个发布线程，经过容量为 4 的日志，各自收到 2000 个 epoch，顺序正确、无驱逐。

**变异**：47 项全部判红或消除。初轮存活 6 项：
- 3 项是冗余检查，已删除：
  - 不驱逐时不存在被标记为 lagged 的读者。
  - `last_tick` 从 0 开始，已经拒绝 tick 0。
  - 空闲槽位清零后 `lagged` 本来就是 false。
- 2 项补测试后判红：驱逐计数随发布逐步检查；被驱逐读者的 `backlog`。
- 1 项补断言后判红：非 OK 读取时 lease 被清零。

另有 1 项是有意构造的等价对照，用来检查脚本本身。

**验证**：
- normal、ASan+UBSan、TSan（连跑 3 次）下 8/8。
- 契约测试 44/44。
- `build-current-vk` 非 fuzz 466/466，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，本测试 8/8，相关测试 22/22。

仍未完成：Runtime adapter 和 core_app 的 World 发布仍使用 coalesce 的 `BreakWorldSnapshotPublication`，没有改为可选的可靠日志。

### 接到 World session：`break_world_session_publish_from_log`

`break_world_session_publish_from_log(session, connection, log, reader, level_generation, &epoch)` 把日志里该读者的下一个 epoch 发给这个连接。每个 epoch 都按顺序送达，而不是只送最新的。

- **续发优先**：连接上有活动 attempt（之前 OVERLOAD）时，先续发它；在它完成之前不读取新的 epoch，所以不会有 epoch 被它挡住而跳过。续发的 attempt 自己记着它携带的 epoch（`BreakWorldSessionAttempt.log_epoch`），OVERLOAD 和 SENT 时都报告这个 epoch。由 `publish_snapshot` 等其他调用发起的 attempt，报告的 epoch 为 0。
- **发送**：下一个 epoch 经 `break_world_session_publish_snapshot` 发出，即在 ACK 建立基线前发 full，之后发 delta。
- **只在 attempt 建立后消费**：日志新增 `break_world_snapshot_log_peek`/`_advance`，先 peek、后 advance。只有返回 OK 或 OVERLOAD（attempt 已存在）时才 advance。包构建失败（例如超过包大小上限）返回 INVALID，同一个 epoch 下次还会提供，不会丢失。`advance` 只接受该读者的下一个 epoch；如果 peek 之后读者被驱逐，`advance` 拒绝，读者必须重新 peek 并处理 LAGGED。
- **LAGGED**：读者被驱逐，中间的 epoch 已经丢失，delta 链断了。此时把连接标为 force_full，下一个包发 full，内容为**最新**的保留 epoch，较旧的保留 epoch 被跳过；之后恢复 delta。最初实现发的是最旧的保留 epoch，core_app 接线测试发现：这样读者恢复后仍然落后整整一个日志的长度，很快又会被驱逐。因此改为跳到最新。
- 返回值：SENT、IDLE（已是最新）、OVERLOAD、CLOSED（未知连接、会话关闭或 reactor 已停止）、INVALID。

**测试**：
- `test_world_snapshot_log` 增至 10 例：
  - peek 不消费，advance 只接受下一个 epoch 且只生效一次。
  - peek 后被驱逐时 advance 拒绝，peek 先报 LAGGED、再从最旧的保留 epoch 继续。
- `test_world_session_recovery` 新增 6 例，共 37 例，先以链接失败为 RED：
  - 两个连接读同一个日志：A 逐个发送并 ACK，依次为 full、delta、delta。B 的传输队列满时 epoch 1 停在 attempt 上，再次调用仍续发同一个 attempt、不读新 epoch；队列清空后，B 按序收到 1、2、3。
  - 驱逐后即使已有 ACK 过的基线也发 full，之后恢复 delta，且 delta 的基准是那个 full。
  - 包构建失败时 epoch 不被消费。
  - 续发时没有日志返回 INVALID 且保留 attempt；reactor 停止后续发返回 CLOSED。
  - 续发其他调用发起的 attempt 时报告 epoch 0，随后发送日志的下一个 epoch。
  - 参数校验。

**变异**：25 项，判红或编译失败（等价于判红）23 项。存活 2 项：
- 把「attempt 存在时才记录 log_epoch」改为无条件记录：这只在 attempt 不存在时有区别，而 attempt 不存在时没有人读这个字段，属于等价变异。
- 清零 attempt 时保留 log_epoch：`world_session_build_attempt_from_snapshot` 建立新 attempt 时会先整体清零，旧值不会泄漏到新 attempt，同样等价。

初轮另有 4 项存活，都已补测试或重构后判红：
- 原先放在连接上的 epoch 字段改到 attempt 上，由 attempt 的生命周期管理。
- CLOSED 映射（补了 reactor 停止的用例）。
- 无日志时的续发。
- 包构建失败时不消费。

**验证**：
- ASan+UBSan、TSan 下两个测试分别为 10/10、37/37。
- Snowflake ASan 构建 `-L "network|snowflake|session|ecs|replication"` 40/40。
- `build-current-vk` 非 fuzz 466/466，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，相关测试 22/22。Windows 未开 Snowflake，World session 不在其中编译。

core_app 的接线见 `docs/design/core_app_integration.md` 2026-11-27「可靠的 World 发布 `--world-reliable`」。Runtime adapter 的发布路径仍使用 coalesce 的 publication。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：权威合并

此前对端发来的 World 状态只落到每个连接自己的入站 World，从不进入权威 World。新增 `BreakWorldMerge`（`engine/src/ecs/world_merge.{h,c}`，编入 `break_ecs_replication`），它是入站状态进入权威 World 的唯一通道，并且按实体、按组件决定对端能改什么。

- **身份**：用持久 id（`net_entity_map.h`）匹配实体。权威映射表负责在权威 World 中解析 id；每个连接对自己的入站 World 另有一张映射表，因为对端的 Entity 值属于对端自己，而一个 id 在一张表里只能绑定一个位置。绑定在别的 world_key 下、或实体已不存在的 id 视为找不到。
- **所有权**：权威方用 `grant(connection, id)` 授予写权限。重复授予给同一连接返回 OK；该 id 已属于其他连接时返回 CONFLICT；达到容量返回 OVERLOAD。`revoke` 撤销单个 id；`revoke_connection` 在断线时一次撤销该连接的全部 id，并返回撤销的数量。连接只能写自己拥有的实体，入站 World 里的其他实体一律忽略。
- **可写组件**：只合并登记过的组件，最多 32 个。每个组件有一个 validate 回调，参数是权威值、对端的提议值，以及一份可修改的「接受值」（初始为提议值的副本）。回调的返回值有三种：
  - ACCEPT：写入接受值，可以先夹紧再接受。
  - KEEP：该组件保持不变，批次继续。
  - REJECT：拒绝整个批次。

  与权威值逐字节相同的组件不调用回调，计入 unchanged。
- **事务性**：`merge_connection` 先校验完所有值并暂存，全部通过后才写入；任何 REJECT 都让权威 World 保持原样。入站 World 中可写组件的注册大小与权威 World 不同时，在调用任何回调之前就拒绝。
- **不改结构**：对端不能创建或销毁权威实体，也不能增删组件。拥有的实体如果在入站 World 中缺失，或任一侧缺少某个可写组件，就跳过，计入 skipped。不允许把权威 World 本身当作入站 World 传入。
- 所有调用都在拥有权威 World 的线程上进行，不加锁。

**测试**：`test_world_merge` 10 例，先以链接失败为 RED。覆盖：
- 拥有的实体取校验后的值（超出步长时夹紧）。
- 不拥有的实体被忽略，另一连接写自己的实体不受影响。
- 只合并可写组件，KEEP 不打断批次。
- 一批中多个实体、多个组件的值各自写到正确位置。
- 任一值被拒绝时整批不生效，统计中的 rejected 加 1。
- 对端删组件、删实体、建实体，以及权威侧删组件，都不改变权威结构。
- 授予、冲突、撤销、按连接撤销、容量限制，撤销后不能再写。
- id 在任一侧缺失，或绑定在别的 world_key 下时跳过。
- 配置与参数校验，包括恰好等于上限的组件数和容量。
- 组件大小不一致时，不调用回调就拒绝。

**变异**：44 项全部判红。初轮存活 4 项，补测试后判红：两个上限的边界、批次中多值的暂存偏移、大小不一致时的拒绝计数。

**验证**：
- ASan+UBSan、TSan 下 10/10。
- `build-current-vk` 非 fuzz 467/467，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，本测试 10/10，相关测试 23/23。

仍未完成：core_app 中把每连接诊断 World 接入合并（需要先确定哪些实体归哪个连接、以及具体的校验规则）。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：Runtime adapter 的日志发布路径

**缺口**：`BreakRuntimeWorldSession`（`engine/src/runtime/runtime_world_session.{h,c}`）只能从 coalesce 的 `BreakWorldSnapshotPublication` 发布，慢连接会跳过中间 epoch。

**实现**：`BreakRuntimeWorldSessionConfig` 新增可选字段 `log`（借用的 `BreakWorldSnapshotLog`），与 `publication` 互斥。
- **读者跟随连接**：OPEN 时为连接添加一个日志读者，从打开之后发布的下一个 epoch 开始读；读者添加失败时 OPEN 以 REJECTED 拒绝，会话也不打开。CLOSE 和成功的 destroy 移除读者。REBASELINE 替换读者，旧关卡未读的 epoch 不会发到新关卡。
- **发布**：publish-current 通知触发时，对每个就绪连接循环调用 `break_world_session_publish_from_log`，直到 IDLE、OVERLOAD 或预算用完。`publish_connection_budget` 在日志模式下表示每次 drain 最多发送的 epoch 数，剩余部分由 continuation 在下一次 drain 继续，不需要新的通知。OVERLOAD 计入 `publish_overloads` 并在下一次 drain 续发。
- **终止结果**：INVALID/CLOSED 计入 `publish_terminal`，该连接标记为阻塞，直到下一个通知才再次尝试同一个 epoch，避免每次 drain 空转重试。
- **配置约束**：`log` 与 `publication`、`publish_waits_for_ack`、`publish_keep` 同时出现时 create 返回 NULL；`publish_requires_ready` 与预算可用。日志模式下连接快照中的 publication epoch 字段保持 0。

更新（2026-11-30）：上一条中「`log` 与 `publish_keep` 同时出现时 create 返回 NULL」已不再成立。`log` 现在只与 `publication`、`publish_waits_for_ack` 互斥；设置 `publish_keep` 时，日志路径通过 `break_world_session_publish_from_log_filtered` 把每个 epoch 按连接裁剪成该连接的视图，keep user 的取法与 publication 路径相同（有 `publish_keep_user_for` 时取其返回值，否则用 `publish_keep_ctx`），并且每次发送前都重新解析一次。OVERLOAD 续发沿用最初构建的视图。`publish_keep_user_for` 没有 `publish_keep` 时仍被拒绝。旧条目保留原文。

**测试**：`test_runtime_world_session` 新增 8 例，共 68 例，先以编译失败（配置无 `log` 字段）为 RED：
- 配置互斥与不支持的门控被拒绝。
- 一次 drain 把 3 个已发布 epoch 全部发出（日志 `delivered` 为 3），coalesce 的 publication 只会发最新一个。
- 读者随 OPEN/CLOSE/destroy 增减；后打开的连接从下一个 epoch 开始。
- 预算为 1 时 3 个 epoch 分 3 次 drain 发完，期间 pending 为 1。
- OVERLOAD 后续发，再发剩余 epoch。
- REBASELINE 丢弃旧关卡未读 epoch。
- 未就绪连接保留积压，就绪后一次补发。
- 包构建失败（超过包大小）为终止结果，无新通知时不重试，下一个通知再次尝试。

**变异**：11 项全部判红：每连接只发一个 epoch、CLOSE/REBASELINE/destroy 不处理读者、不设置 continuation、忽略就绪门控、不走日志路径、通知不清除阻塞、终止结果不阻塞。

**验证**：联网构建 `-R "runtime|world|core_app"` 96/96；ASan 构建 `test_runtime_world_session` 68/68；`build-current-vk` 非 fuzz 470/470，fuzz 24/24。Windows 实机 MSVC 全量构建通过，`runtime_world_session|world_session|world_snapshot` 3/3；Windows 构建未开 Snowflake，本模块不在其中编译。

**仍未完成**：core_app 的 Runtime adapter 仍传入 `publication`；`--world-reliable` 路径直接驱动日志，尚未改为经 adapter 的日志模式。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-27）：Runtime adapter 日志模式 ACK 门控（`publish_log_max_unacked`）

**背景**：日志模式默认无节流，每次 publish-current 通知到来时把每个连接的所有未读 epoch 一次性发出。在高 epoch 速率或高延迟链路上，可能发出远超 session 历史上限的 epoch，导致 ACK 对不上（session 历史被新的 full 覆盖）或占满发送窗口。`core_app --world-reliable` 路径用两个检查来解决这个问题：等待未确认的 full ACK，以及控制在途 delta 数量上限。

**实现**：`BreakRuntimeWorldSessionConfig` 新增可选字段 `publish_log_max_unacked`（u32，0 = 关闭，默认；1..1024）。设置后，每次 drain 在送出新 epoch 之前先检查：
1. `history_count != 0 && confirmed_snapshot_id == 0`：有未确认的 full 在途，停止。full 替换 session 历史，旧的 ACK 不再匹配，必须等新 full 的 ACK 建立基线后才继续。
2. `history_count >= publish_log_max_unacked`：在途 delta 达到上限，停止。

两个检查均跳过 `attempt_pending`（已有活动 attempt，续发不读新 epoch）和 `force_full`（NEED_FULL 修复包必须放行）的连接。ACK 缩减 history 后，下一个 publish-current 通知或 continuation 触发时继续发送。

**配置约束**：`publish_log_max_unacked` 非零时必须设置 `log`，不能与 `publication` 同用，且值不超过 1024（与 `WORLD_SESSION_MAX_HISTORY_ENTRIES` 对齐）；创建时校验，违规返回 NULL。

**测试**：`test_runtime_world_session` 新增 6 例，共 74 例，先以"无 `publish_log_max_unacked` 字段"编译失败为 RED：
- 无日志时设置被拒；`publication` 与非零值同用被拒；边界值 1024 允许，1025 拒绝。
- 有未确认 full 时停在第一个 epoch，ACK 到来后下一次通知继续发送其余 epoch。
- 在途 delta 达到上限（2）时停止，ACK 覆盖两个后下一次通知发出剩余 epoch。
- NEED_FULL 触发的修复 full 不受门控阻挡。
- `max_unacked=0` 时与旧行为相同，5 个 epoch 一次全发。

**变异**：8 项，7 项判红：0 判断翻转、`force_full` bypass 移除、confirmed 检查翻转、`history_count` 守卫移除、`>=` 改 `>`、`publication` 配置校验跳过、`> 1024` 改 `>= 1024`。第 8 项（移除 `attempt_pending` bypass）是等价变异：pending attempt 时 `force_full` 仍为有效 bypass，delta attempt 只在两个检查都通过时建立，ACK 只能缩减历史而不会让检查翻转，行为不变；已在代码注释中标注。

**验证**：
- 联网 Debug 构建 `build-core-app-net`：`test_runtime_world_session` 74/74。
- 新建的 ASan+UBSan 构建 `build-rws-asan`（`ENGINE_USE_ASAN=ON`、`ENGINE_USE_UBSAN=ON`、Snowflake 开启，`detect_leaks=1`）：74/74，无 sanitizer 或泄漏诊断。旧的 `*-asan` 树缓存了已移除的 X11 选项，无法重新配置，因此新建了这个树。
- 在 `build-core-app-net` 运行完整 CTest，停止时已完成 233 项，其中没有失败（包括 `test_core_app_network_world_reliable` 和 `test_core_app_network_world`）。这一轮没有跑完，不算全量通过；全量结果以下方 `build-current-vk` 的记录为准。

**仍未完成**：core_app 的 `--world-reliable` 路径直接驱动日志（非通过 Runtime adapter），adapter 仍传入 `publication`；把 adapter 改用日志模式、并启用 `publish_log_max_unacked` 是后续切片。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-29）：core_app 预测槽为什么用固定实体

`core_app --world-replication --prediction` 把每个连接的预测体放进权威 World（布局与测试见 `docs/design/core_app_integration.md` 同日补充）。槽实体共 8 个，在创建权威 World 时一次建好，索引 3..10、generation 1，连接开闭与认证只改组件 7..9 的值（bit0 = 预测已打开且连接已认证），运行中从不创建或销毁实体。

不按连接动态创建/销毁，原因在 `world_delta_wire.c` 的重建规则：
- full 重建（`create_full_entity`）会按 wire 上的编号逐个占位，必要时调整 generation，因此 full 总能还原服务端的 index/generation。
- delta 的 `BREAK_DELTA_ENTITY_CREATE` 只调用接收方 World 的 `world_create_entity`，再要求结果与 wire 上的 index、generation 相同，否则整包失败并回退到 NEED_FULL。接收方的空闲编号栈来自它自己的 full 重建过程（占位实体创建后再销毁），与服务端分配器的空闲栈顺序不保证一致。服务端销毁一个槽后再为新连接创建，复用的编号在客户端上很可能对不上，每次连接变化都会多一轮 NEED_FULL + full。

固定槽让 delta 只含 `COMPONENT_UPDATE`，完全不经过这条编号校验路径。代价是 World 中总有 8 个实体（含空槽的 0/0/0），实测 full 为 986 B / 16 片，低于 core_app 单包 64 片的上限。真实 TLS 场景 `test_core_app_network_world_prediction` 中，客户端在第一个 delta 后即看到自己的槽与本地 `core_app_prediction_step` 推算一致（位置 9、速度 3），期间无 NEED_FULL。

本节不改变 `break_world_session` 或 `world_delta_wire` 的行为。运行中创建/销毁实体时 delta CREATE 的编号一致性仍是调用方需要处理的约束。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：delta CREATE 按 wire 上的编号创建实体

`break_world_delta_apply`（`world_delta.c`）与 `break_world_delta_wire_rebuild` 的 delta 分支（`world_delta_wire.c` 的 `create_entities`）处理 `BREAK_DELTA_ENTITY_CREATE` 时，改用内部原语 `world_create_entity_at`（`ecs_internal.h`）在接收方 World 上创建**恰好**为记录所给 index 与 generation 的实体，不再调用 `world_create_entity` 后比对结果。`world_delta.c` 中对接收方分配器的预测（`predicted_generations`、`predicted_free_stack`）已删除，改为预检：本包所有 DESTROY 生效后 CREATE 的编号不得存活；同一包内不得有两条 CREATE 指向同一编号；CREATE 的 index 不为 0、generation 不为 0、index 小于 `ECS_MAX_ENTITIES`。任一条不满足时整包失败，World 不变。staging 上应用后原子替换，以及最终 `world_matches_snapshot` 目标校验均保持不变；wire 格式、快照 hash 与 full 重建（`create_full_entity`）不变。

效果：按连接裁剪的视图中，实体进入、离开、再进入范围，以及在 full 留下的空洞编号上首次进入、同一 tick 多个实体进入，都以 delta 应用，不再触发 NEED_FULL 与 full。修复前的实测（`build-aoi-net`）：实体 b 在范围内 → 离开 → 再进入，三次 `break_world_delta_apply` 依次为 OK、OK、APPLY_FAILED。回归测试：`test_ecs_replication` 的 `filtered_view_entity_leaves_and_reenters_as_deltas`、`filtered_view_first_enter_at_full_gap_index_applies_as_delta`、`filtered_view_two_entities_reenter_in_one_delta`；`test_world_delta_wire` 的 `world_delta_wire_filtered_view_leave_and_reenter_rebuilds_as_deltas`；`test_world_session_recovery` 的 `world_session_publish_filtered_entity_reenters_scope_without_need_full`（真实 world session，NEED_FULL 计数为 0）。拒绝路径由 `snapshot_delta_rejects_create_of_index_live_after_destroys_before_mutation`、`snapshot_delta_rejects_duplicate_create_before_mutation`、`snapshot_delta_rejects_out_of_range_create_before_mutation` 与 `world_delta_wire_rejects_create_of_index_live_after_destroys`、`world_delta_wire_rejects_duplicate_create_in_one_packet` 覆盖。设计见 `docs/superpowers/specs/2026-11-30-world-delta-explicit-create-design.md`。

对上文 2026-11-29 补充的说明（2026-11-30）：该节末尾「运行中创建/销毁实体时 delta CREATE 的编号一致性仍是调用方需要处理的约束」一句，由本补充取代：delta CREATE 现在按 wire 上的编号放置实体，接收方分配器的历史不再影响结果。旧条目保留原文。core_app 预测槽仍使用 8 个固定实体，本补充不改动它；在 core_app 中启用 AOI 裁剪是单独的后续切片。

修正（2026-11-30）：上述预检起初漏掉两类原先由分配器预测隐式拒绝的输入：同一包内两次 DESTROY 同一编号，以及 DESTROY 后又以相同 index 与 generation CREATE 同一句柄。现在两者都在任何变更前被拒绝（wire delta 路径对后者同样拒绝），由 `snapshot_delta_rejects_duplicate_destroy_before_mutation`、`snapshot_delta_rejects_create_of_handle_destroyed_in_same_packet_before_mutation`、`world_delta_wire_rejects_create_of_handle_destroyed_in_same_packet` 覆盖；上段测试名 `world_delta_wire_rejects_create_of_index_live_after_destroys` 已更名为 `world_delta_wire_rejects_create_of_live_or_generation_zero_index` 并加入 generation 0 情形。超出客户端 entity_count 的首次进入由 `filtered_view_first_enter_beyond_client_entity_count_applies_as_delta` 覆盖。generation 有意不要求单调：再进入时 generation 低于客户端死槽，正确性由最终目标快照校验与目标 hash 约束。测试钩子 `break_world_delta_test_append_entity_record` 声明在 `world_delta.h` 的 `BREAK_WORLD_DELTA_TESTING` 块中，`test_replication_hook_symbol_contract` 用 `nm` 确认正式 `libbreak_ecs_replication.a` 不定义任何测试钩子符号。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：core_app 预测槽二维化后的 full 大小

上文 2026-11-29 补充记录的「full 为 986 B / 16 片」是一维槽（组件 7..10）时的实测。预测槽新增组件 11（y）与 12（vy）后（`docs/design/core_app_integration.md` 同日补充「预测体二维化」），`test_core_app_network_world_prediction`（`build-aoi-net`）实测 full 为 1522 B / 24 片，仍低于 core_app 单包 64 片（4096 B）的上限，cmake 对该上限的断言不变。旧条目保留原文。

本提交自身的远端工作流结果不在此预写。

## 补充（2026-12-13）：权威合并的连接接线

**缺口**：`BreakWorldMerge` 只按 connection 值授予和撤销写权限，不知道连接何时打开、关闭，也不知道关卡重建。调用方需要自己维护「哪个连接拥有哪些 id」，失败时还要自己回滚。

**实现**：新增 `BreakAuthorityMerge`（`engine/src/ecs/authority_merge.{h,c}`，编入 `break_ecs_replication`），作为传输层使用的策略层，内部持有一个 `BreakWorldMerge`。
- **槽位**：每个连接占一个槽位，最多 32 个。槽位 `slot` 对应的 connection 值是 `slot+1`，0 仍表示无人拥有。
- **open**：授予的 id 就是传入的列表，由权威方决定，通常只有该连接控制的实体，关卡几何和其他连接的 Actor 对它只读。open 是全有或全无：超过 `max_owned_per_connection` 返回 OVERLOAD，id 属于其他槽位返回 CONFLICT，id 为 0 或列表内重复返回 INVALID；失败时槽位保持调用前拥有的 id 不变。对已打开的槽位再次 open 会替换授予列表，不在新列表中的 id 被释放，可以授予其他连接。
- **close**：撤销该槽位的全部授予并返回数量；关闭未打开的槽位返回 0。权威实体留在权威 World 中继续由权威方模拟，只是对端失去写权限，所以已关闭连接的迟到包不会写入。
- **reset**：关卡重建时撤销所有槽位的授予，旧关卡的 id 在新关卡中含义不同。
- **apply**：把入站 World 交给 `break_world_merge_connection`。未打开的槽位不拥有任何 id，结果为 OK 且不写入。REJECTED 不改变权威 World，并计入 `break_authority_merge_rejected`，调用方据此给该连接发 need-full。
- 只在拥有权威 World 的线程上调用，不加锁。

**测试**：`test_authority_merge` 10 例，先以缺少实现为 RED。覆盖：未授予时不写入；只授予列出的 id；close 后迟到写入被忽略、权威值保留；跨连接冲突；拒绝批次不改权威值并计数；reset 清空全部授予；参数校验与 OVERLOAD；失败的重新 open 保留旧授予；成功的重新 open 释放旧 id；重复 id 与 0 id。

**变异**：8 项中 6 项判红。存活的 2 项是冗余分支（open 前的冲突预检、apply 中对未打开槽位的提前返回），底层 `BreakWorldMerge` 已给出相同结果，因此删除了这两段代码。

**验证**：ASan+UBSan（detect_leaks=1）下 10/10。

仍未完成：core_app 中在连接 OPEN/CLOSE/REBASELINE 时调用本模块，并为连接控制的实体定义具体的校验回调。


## 补充（2026-12-14）：core_app 接入权威合并（客户端视角）

设计：`docs/superpowers/specs/2026-12-14-core-app-authority-merge-design.md`。参考 3.1.2 只允许客户端写回声明为可委托的 aspect，并在连接进入关卡时只把该连接自己的 actor 委托给它。

`CoreAppNetTransportConfig.world_client_view`（需要 `world_replication` 与 `prediction`）打开后：

- 每个预测槽多一个组件 19（`u32` 视角偏航，1/65536 圈），schema 与诊断 World 都注册它。未打开时 schema 不变，已有回路与客户端不受影响。
- transport 为每个槽绑定一个持久 id（`BreakNetEntityMap`），并持有一个 `BreakAuthorityMerge`，可写组件只有 19，每连接最多拥有 1 个 id。
- World 连接打开成功时授予该连接自己的槽，并为它新建入站 id 映射；关闭时撤销授予并销毁映射；`net_world_sync_level` 确认新关卡时对所有仍打开的连接重新授予（open 会替换旧授予，所以不需要先 reset）；身份目录把已打开 World 的连接迁回自己的槽（`net_slot_move`）时，撤销旧槽的授予与映射，并在新槽重新授予和新建映射（`identity_directory_reclaim_moves_the_client_view_grant`；变异：不迁移时新槽无入站映射，不撤销旧槽时旧槽仍被拥有，均 RED）。
- 每个 tick 在 `break_world_session_drain` 之后对该连接调用 `break_authority_merge_apply`，写入计 `client_view_merged`，被拒计 `client_view_rejected` 并让该连接下一次发 full。合并后的组件 19 随权威 World 发布给所有连接。

测试 `client_view_merges_only_the_connections_own_slot` 先编译失败为 RED：自己的槽合并；别人的槽不变；另一个连接写自己的槽也能合并；换关卡后两个连接都被重新授予（`client_view_regranted = 2 × level_rebaselines`）并能继续写；关闭后入站 World 消失、授予被撤销，而另一个连接的授予保留。`test_core_app_net_transport` 172/172，net_transport/core_app_network/remote/prediction/level_user/world 相关 90/90。变异：不授予、授予全部槽、关闭不撤销、换关卡不重新授予、不调用合并均 RED。

命令行：`core_app --network --world-replication --prediction --world-client-view` 打开该功能；缺 `--network` 报 "network options require --network"，缺另两项报 "--world-client-view requires --world-replication and --prediction"，`--connect` 客户端不接受它（`test_core_app_target_contract` 覆盖三种拒绝与 `--help` 列出）。打开时每次 world stats 之后追加一行 `event=network_client_view_stats merged=… rejected=… regranted=…`。

**两进程回路**：`test_core_app_network_world_client_view` 用 `--network --world-replication --prediction --world-client-view` 启动真实 `core_app`，独立测试客户端模式 `world-client-view` 经 TLS/AUTH-v2 连上两个连接 A、B。A 在自己收到的 World 中把自己槽和 B 槽的组件 19 分别改成 0x4000 与 0x1234，作为 BRWD full（64 字节分片）发给服务端；服务端 drain 后 ACK，B 随后收到的权威 World 中 A 槽为 0x4000、B 槽仍为 0；服务端 trace `network_client_view_stats merged=1 rejected=0`。变异：把 A 同时授予 B 的槽，回路 RED。

实现细节：入站 id 映射在连接打开时直接采用服务端的槽实体句柄（对端重建收到的 full 时保持服务端句柄），不再在测试中按需创建实体。

生产客户端第 1 步（2026-12-14）：`core_app --connect --level-users --world-client-view` 被接受（此前作为服务端专用选项拒绝），`CoreAppRemoteConfig.world_client_view` 为真时客户端 World 注册组件 19，因此能应用这种服务端的 World（手工两进程运行：客户端退出 0，entities=10）。合同测试 `remote_client_view` 先 RED 后 GREEN；合同/remote/命名相关 45/45。

生产客户端第 2–4 步（2026-12-14）：

- **找自己的槽**：`remote_own_slot` 在 presentation World 的预测槽（实体 3..10）中找唯一一个 flags 在线且组件 10 等于本客户端 AUTH key id 的槽。
- **发送**：每次 `remote_drain_world` 提交新的 presentation 并发完 World 控制之后，若本地视角偏航（`core_app_remote_input_view_yaw`）与自己槽的组件 19 不同，深拷贝 presentation、写入偏航、用 `break_world_delta_wire_encode_full_snapshot` 编码 BRWD full，按 64 字节分片经 `BREAK_NET_MESSAGE_ID_WORLD_DELTA` 发出；trace 追加 `view_sent`、`view_yaw`（放在 `predict_x` 之后，不打乱已有字段）。full 中除组件 19 外的内容对服务端没有作用：权威合并只接受授予该连接的那一个值。
- **服务端可观测**：打开 `--world-client-view` 时，world stats 之后对每个组件 19 非零的槽追加 `event=network_client_view slot=… yaw=…`。

两进程回路 `test_core_app_network_remote_client_view`：生产服务端 `--prediction --level-users --world-client-view`，生产客户端 `--connect --level-users --world-client-view`，scenario 在第 100 帧 `mouse-move 40 0`。客户端 `view_yaw = 4294904776`（round(-40 × 0.00333 × 45 / 2π × 65536) = -62520），服务端 `merged=1 rejected=0`，且只有 `slot=0 yaw=4294904776`。连续 3 次通过。变异：不发送（`merged` 缺失）、写到下一个槽（服务端拒绝合并），均 RED。remote/core_app network/transport/合同/world delta wire/命名相关 88/88。

仍未完成：更多可委托组件（只有视角）；视角尚未用于移动方向（移动仍以 `camera_yaw = 0` 计算）。

## 补充（2026-12-14）：从快照编码 BRWD full

`break_world_delta_wire_encode_full_snapshot(snapshot, level_generation, &wire, &size)` 把一个快照编码为 BRWD_FULL：按快照顺序每个实体一条 ENTITY_CREATE，后面按组件 id 顺序每个组件一条 COMPONENT_ADD；`wire` 由调用方 `free`，失败时为 NULL（分配失败与 decode 一样报 OVER_LIMIT）。此前独立测试客户端自己拼装这种 full，生产客户端发送视角也需要它，所以移入库中，测试客户端改为调用它。

测试 `world_delta_wire_full_of_a_snapshot_rebuilds_it` 先编译失败为 RED：记录数与 fixture 的 full 相同、重建后快照 id 相同、NULL 快照为 INVALID 且不分配。`test_world_delta_wire` 28/28；使用 inbound full 的 World 回路与 world session/命名相关 17/17。

## 补充（2026-12-14）：客户端视角俯仰（组件 20）

参考的输入 aspect 发送眼睛方向单位向量 `lookDirection`（`IPlayerInput.h:15`），同时带偏航与俯仰。Break 保持组件 19（偏航）不变，在 `--world-client-view` 下给每个预测槽再加组件 20：`i32` 俯仰，1/65536 圈，正值向上看。服务端 schema、诊断 World、授权合并（`config.component_count = 2`）、生产客户端与独立测试客户端同步注册，schema hash 因此只在打开该选项时改变。

- **服务端校验**：组件 20 只接受 |值| ≤ 14564（80/360 × 65536 = 14563.56 取整，即参考站立/蹲伏的 ±80°）。参考服务端不夹取俯仰，Break 因为合并是客户端输入的入口而加了这道校验，属于与参考的差异。
- **客户端发送**：`remote_send_view` 把 `core_app_remote_input_view_pitch` 的弧度换算为 `lround(pitch / 2π × 65536)`，偏航或俯仰任一与 World 中自己槽的值不同就发 BRWD full。trace 在 `view_yaw` 后追加 `view_pitch`。
- **服务端可观测**：`event=network_client_view slot=… yaw=… pitch=…`，偏航或俯仰非零的槽才输出。

测试：transport 单元测试 `client_view_pitch_merges_within_the_standing_limits`（schema 无组件 20 时 RED）：自己槽写 −14564 合并，14565 被拒且值不变、`client_view_rejected` 增加，别的连接写这个槽不生效；去掉越界检查的变异 RED。两进程回路 `test_core_app_network_remote_client_view` 的 scenario 第 120 帧加 `mouse-move 0 -2`，断言客户端 `view_pitch=3126` 且服务端只有 `slot=0 yaw=4294904776 pitch=3126`（先 RED）；客户端不写组件 20 的变异 RED。独立测试客户端回路 `test_core_app_network_world_client_view` 随 schema 更新后通过。

仍未完成：服务端还没有用视角方向结算开火或视线。姿态相关的俯仰限制在 2026-12-14 当时记录为“趴下、梯子等”未做；2026-12-20 起客户端已按站立/蹲伏/趴下夹取（蹲伏与趴下同时按住保持蹲伏范围，单独趴下才收窄），剩余未做的是梯子、抓重物下限、趴下圆柱限制和参考的姿态状态机/有效性守卫，见文末“补充（2026-12-20）：远端视角俯仰的姿态限制”。


## 补充（2026-12-20）：远端视角俯仰的姿态限制

**客户端夹取（2026-12-20 crouch-first 更正）**：组件 20 的来源 `core_app_remote_input_view_pitch` 现在按本 tick 求值出的 held 动作夹取本地俯仰（`engine/apps/core_app/core_app_remote_input.c:38-42,48-79`）：站立与蹲伏 −80°..80°，趴下 −35°..45°。姿态顺序是参考 crouch-first：参考 `FigureOutStance`（`Game/GameDll/PlayerInput.cpp:779-792`）先测 `ACTION_CROUCH` 再测 `ACTION_PRONE`，`OnActionProne`（`:1229-1262`）不清 `ACTION_CROUCH`，所以蹲伏与趴下同时按住保持蹲伏范围（±80°），只有单独趴下才收窄到 −35°..45°。本段此前的“趴下优先于蹲伏”已被本次更正取代。常量由固定 `CORE_APP_REMOTE_VIEW_PITCH_LIMIT` 换成 `CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT`、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT`、`CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT`（弧度）。切片外的 open item：`core_app_simulation_intent` 仍是 prone > crouch > stand，只喂武器散布，本切片未改。

**重夹行为**：夹取作用于“已存俯仰 + 本 tick 增量”（参考 `ClampAngles` 夹 `currentViewPitch + m_deltaAngles.x`，`PlayerRotation.cpp:465-480`；鼠标增量每帧清零，`PlayerInput.cpp:773`）。收窄姿态会把已存俯仰拉回最近的合法值且不需要鼠标输入（+80° 在只剩趴下、蹲伏已松开后的下一帧为 +45°；蹲伏与趴下同时按住期间保持 +80°）；松开姿态不移动已在更宽范围内的俯仰（−35° 松开趴下保持 −35°，继续向下移动才到 −80°）。上段 2026-12-14 的“趴下、梯子等姿态相关的俯仰限制”未做是当日历史。

**服务端门与线不变**：组件 20 的权威合并门仍是固定 ±80°（`|值| ≤ 14564`，`core_app_net_transport.c:114,1399`），没有改成按姿态；客户端趴下范围落在该门之内。组件 19/20 的编码、`--world-client-view` schema 与 hash、BRWD full 编码、BRCF 布局、`core_app_remote_input_view_pitch` 的签名和单位、Snowflake 与网络代码都没有变化。

**实测证据（2026-12-20 crouch-first 更正后）**：测试 `view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change`（`engine/tests/test_core_app_remote_input.c:877-932`，fixture `engine/tests/data/core_app_remote_view_pitch_stance.scenario`）。Task 3 RED（更正前，先改测试期望、夹取仍是 prone 优先）：**27 passed / 1 failed / 28 total**，失败在二者同时按住的期望 `test_core_app_remote_input.c:902: fabs(pitch - stand) < 1e-9 is false`；Task 3 GREEN（`d64af166`）：`test_core_app_remote_input` **28/28**、`test_core_app_actions` **4/4**，相关 CTest 选择 17/17、注册数 684 不变。Task 4 Step 1 Snowflake+ASan+UBSan（`build-aoi-asan`，`BREAK_ENABLE_SNOWFLAKE=ON`，Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，`-fsanitize=address,undefined -fno-omit-frame-pointer`，`ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`）在更正后的代码上重建两个目标并运行：**28/28** 与 **4/4**，退出码 0，无 sanitizer/leak 诊断。切片最初一轮（prone 优先版本）的 RED 为 27/1、失败在 `test_core_app_remote_input.c:900`，属于已更正的历史。

**剩余边界**：梯子（−40°..80°）、抓重物把下限抬到 −35°、趴下圆柱限制（`g_proneAimAngleRestrict_Enable`）仍未实现，因为 Break 的远端客户端没有梯子、持物或 `raise_distance` 状态；参考的姿态状态机与有效性守卫（`Player.cpp:1298-1310`）也未实现，Break 只读本 tick 的 held 动作、没有既往姿态状态；服务端仍没有用视角方向结算开火或视线。

**完整门禁（2026-12-20）**：在 `a44bcd8d` 上首跑失败——未过滤 CTest 为 684 项中 4 项失败（452.05 秒），三项合同中 2 项失败；失败项为 `test_core_app_checkout_attributes_dangling`、`test_core_app_naming_contract`、`test_core_app_contract_compat`、`test_core_app_ctest_config_contract`。门禁日志显示单一原因：本切片在 `core_app_remote_input.c` 的两处注释里写了参考源文件名，而 `core_app` 中性角色命名合同禁止 `core_app` 源码出现旧角色词；不是时序失败，也不是既有缺陷。`8e552312` 把两处注释改为引用参考函数名 `GetStanceAngleLimits` 与 `FigureOutStance`（仅注释，合同与测试未改）；`d660def8` 改写了计划 Task 5 段落里一处引用合同 CJK 违禁词的句子。全新独立评审 `agent-936` 核验该修复波：生产改动仅注释、去注释后的对象代码与基线逐字节相同、扫描范围内无违禁词、合同通过、无新破坏。在 `d660def8` 上复跑：构建退出码 0，未过滤 CTest **684 项全部通过、0 失败（570.04 秒）**，4 项按配置跳过，三项合同 **3/3（54.30 秒）**。本段改变了文档 HEAD，推送前在该 HEAD 上再跑一次完整门禁，其结果不在仓库内回写。

## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-23）：simulation 姿态顺序修正

上文 2026-12-20 的切片外 open item 已关闭：`core_app_simulation_intent` 现与远端视角一样按参考 **crouch > prone > stand** 求值（`029f58c3`）。同时按住 crouch/prone 返回 CROUCH，单独 prone 返回 PRONE；该 stance 仍只用于武器散布，组件 19/20、BRPI、World schema 和 Snowflake 未变。

`simulation_intent_prioritizes_crouch_over_prone` 在旧实现上以同时按下断言取得 **153 PASS / 1 FAIL**，修复后 runtime、weapons、projectile、core_app combat 普通与 ASan+UBSan 均为 **4/4 PASS**。完整普通 CTest **619 项 = 615 PASS + 4 个既有条件 SKIP + 0 FAIL**。完整姿态状态机、梯子、抓重物和胶囊限制仍未交付。


## 补充（2026-12-23）：core_app prediction slot 的生产持久身份 scope

`f2ba9066` 把 `client_view_ids` 的创建与 8 个 prediction slot 的持久 id 绑定前移到 `net_world_create_prediction_slots`，在设置 `world_prediction_slots_created=true` 前完成，`world_key=1`。映射不再依赖 `--world-client-view`；client-view merge 只复用同一映射，`net_client_view_destroy` 仍是统一释放与清空 slot id 的入口，没有第二套身份命名空间。

`81234a93` 在 `CoreAppNetPredictionInterest` 中借用该映射组成 `BreakNetEntityScope`。`net_world_prediction_keep_user` 每次按连接设置 map、`world_key=1`、slot id 数组和固定槽数；`net_world_prediction_keep` 先保留固定对象、距离、同组、level-user 与未分配槽等既有判定，最后才调用 `break_net_entity_scope_keep(&interest->scope, snapshot, entity)`。因此物理上可见但没有持久 id 绑定、绑定已释放或持久 id 不属于该 slot 集合的实体会被裁掉；legacy publication 与 reliable log 共用同一谓词。这不是新的空间 AOI 规则，也没有改变正常可见实体的 delta 或线上字节。

TDD 证据：无 `--world-client-view` 的映射存在性测试先因 `CoreAppNetWorldTestView` 缺少 `prediction_ids` 编译 RED，实现后 direct **177/177**。legacy 与 reliable 的真实解绑测试在未接 scope 时为 **177 PASS + 2 FAIL**，接入后 **179/179**，相关网络回归 **5/5**。临时把最后的 scope 调用改为 `return true`，两项解绑测试再次失败、其余 177 项通过；精确恢复后重新得到 **179/179 + 网络 5/5**。

边界：`break_aoi_compute` 与空间网格仍有意不接 core_app；未把持久 id 接入 BRWD/aspect 编码，未交付跨 World 换级身份迁移、新 schema、消息 ID 或客户端权限。sanitizer、完整 CTest 与远端工作流结果以 `docs/Implementation_Status.md` 的实际记录为准，本节不预写。


## 补充（2026-12-24）：immutable snapshot 的实体与组件联合视图

`BreakWorldSnapshotViewFilter` 同时接受 `keep_entity` 与 `keep_component`，`break_world_snapshot_filter_view` 从 immutable snapshot 构造私有视图。先按 snapshot 顺序逐实体求值实体谓词，再只对保留实体的组件求值组件谓词；每个组件每次新建视图只求值一次，第二遍使用缓存的接纳结果。组件可以全部被过滤而实体仍保留，组件字节按原顺序深拷贝；源 snapshot 释放后视图仍有效。tick/schema hash 继承，内容与 `snapshot_seal` 的 hash/id 规则一致。空参数或两个谓词均为空、分配失败均返回 NULL，失败不留下半成品视图。旧 `break_world_snapshot_filter` 保持签名与 NULL 谓词语义，作为仅实体过滤的兼容包装。

World Session 新增 `break_world_session_publish_snapshot_view_id` 与 `break_world_session_publish_from_log_view`。publication 和 reliable log 对每个新 target/epoch 使用同一联合视图描述；full 和后续 delta 都以接收方视图为 base/target。OVERLOAD resume 保留原 attempt 的视图、target id 与游标，不重新调用实体或组件谓词。可靠发布在过滤失败时返回 INVALID，不消费 reader epoch；peek、lease release 和 advance 顺序不变。旧 filtered API 继续以仅实体过滤包装新入口，NULL filter 的旧行为不变。

TDD 先取得缺少联合视图 API 的编译 RED，再以实际 full/delta、每连接谓词和 resume/epoch 测试验证。`test_world_snapshot_filter` **10/10**，`test_world_session_recovery` **49/49**，相关 Session CTest **3/3**。snapshot 测试覆盖深拷贝、调用顺序与次数、空组件实体、0..15 分配预算和原子失败；变异包括全部保留、删除空组件实体、第二遍重调谓词、引用源 bytes、漏 `snapshot_seal`，均按预期判红后恢复。Session 变异覆盖 resume 重滤、失败提前 advance、旧包装丢弃 keep、只接 publication，均判红后恢复。

这仍是传输前私有视图，不修改权威 World，不新增通用 ACL、schema negotiation 或线上身份编码。证据为本机直接测试；完整 sanitizer、全量和远端结果见 `docs/Implementation_Status.md`，不预写。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-24）：BRWD/v2 身份记录与联合接收事务

`BreakNetEntityMap` 新增深拷贝 clone、仅清绑定而保留分配器高水位的 reset、无失败 commit，以及按 id 规范排序的 binding hash。候选与 live 不共享 slots，回滚只销毁候选；commit 交换内部状态并释放旧 live 的 slots。hash 混合 `BRWI2`、记录数及排序后的 id/Entity 小端字段，不包含接收方本地 world_key，空映射也固定非零；0 保留给无效输入或分配失败。`binding_at` 提供有界只读迭代，其顺序不是线上规范顺序。

BRWD/v2 头为 72 字节：原 v1 的 60 字节字段保持原位，offset 60 为最终完整映射 hash，offset 68 为 identity count。World records 从 offset 72 开始，之后是固定 17 字节的 `kind || id:u64 || index:u32 || generation:u32` 身份记录，最多 65,536 条。full 只允许 BIND 并表示完整目标集；delta 的 UNBIND 必须精确匹配 id/旧 Entity，BIND 表示新增或重绑，顺序不影响结果。所有 BIND 先移除旧位置再统一 adopt，因此同一包可交换位置。最终绑定必须指向 target snapshot 的活实体，candidate hash 必须等于线上 hash。v1 golden 与旧 helper 不变，v1 不允许身份字段，旧 rebuild/apply 拒绝 v2。

`break_world_delta_wire_apply_identity` 先把 v2 转为只含 World records 的浅视图，复用现有 rebuild 得到 target，再构造并验证映射候选。full 继续使用空 staging World 的原子替换，delta 继续使用既有 diff/apply；只有 World 成功才 commit map 并返回 target。任何 decode/base/schema/level/target/身份/容量/hash/World 失败都保留 World 和 live map。

`BreakWorldSessionConfig.identity_capacity` 默认 0。启用后 open 为每个连接独立创建 map，分配失败不留下 bridge 连接；close/destroy 释放，rebaseline 在新 full 前保留 last-good map。`break_world_session_identity_entity` 与 `..._identity_id` 只查询该连接的 confirmed map，失败清零输出。drain 中 v2 走上述联合 apply，随后才推进 baseline 和 ACK；无 map 的 v2、任何事务失败都不 ACK，按既有规则 NEED_FULL。

BRWD 初交付基线验证：`test_net_entity_map` 15 例、`test_world_delta_wire` 44 例、`test_world_session` 22 例；focused 普通和 ASan+UBSan+LSan 均 **6/6 PASS**。真实双 socket `world_session_two_sockets_apply_independent_brwd_v2_identity` 通过固定 Snowflake Session/BRFG 验证每连接 full/delta/失败/恢复，loopback **11/11**。共享 map、提前 commit、失败仍 ACK、hash 不校验等变异均判红并恢复。

2026-12-25 复审补强：身份去重不再对每条记录扫描全部前序记录。至多 32 条时保留既有逐对检查；更多记录时使用 key/index 辅助数组，先按 id 排序查重，再仅对 BIND 按完整 Entity 排序查重，最坏复杂度为 `O(n log n)`，原记录顺序和 canonical re-encode 不变。辅助数组分配失败返回 `OVER_LIMIT`，decode 清理已分配记录并保持输出为零。新增第 45 个 wire 用例，以 65,536 条合法记录检查编码/解码的比较次数上界、两种大集合重复、逐字节顺序及分配失败，不依赖耗时阈值；测试计数钩子与故障注入仅在 `BREAK_WORLD_DELTA_TESTING` 变体中编译。

本轮 `test_world_delta_wire` 为 **45/45**，map/wire/Session/loopback **4/4 PASS**。独立 AppleClang ASan+UBSan 的 map/wire **2/2 PASS**，无地址或未定义行为报告；此平台不支持 `detect_leaks=1`，以 `detect_leaks=0` 运行支持项，不构成 LSan 证据。上述初交付基线的 sanitizer 范围不冒充本次新增用例的 LSan 验证。

本项不接 core_app、Runtime adapter 或 aspect，不自动生成权威映射发布，不承诺跨 World 换级迁移、跨机、TLS 或完整资产链。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-25）：core_app 的 BRWD/v2 权威身份生产发布

`ec6b0189` 给 `BreakWorldSessionConfig` 增加可选的借用 `identity_publisher`：NULL 继续发布 v1；非 NULL 时每个 attempt 都 clone 权威映射，并与 World target 一起进入 history/confirmed。S1 已 ACK、S2 未 ACK 时，S3 的 World 和身份都以 S2 为基线，不能用最后 ACK 的 S1 或当前映射代替历史。full 按 id 输出完整 BIND，delta 输出精确 UNBIND/BIND 和目标 hash，空身份变化保持 `count=0 && records=NULL`。

`7b15a7a3` 在 attempt 编码前按 target snapshot 的实际实体集合过滤 clone。隐藏 id 不上线，在 delta 中表现为 UNBIND，恢复可见时为 BIND；OVERLOAD resume 只读冻结的 World/map/payload/cursor。clone、身份编码或容量失败在首片前返回 `BREAK_NET_SEND_OVERLOAD`，不创建 attempt、不推进序号；delta 编码失败与分片失败不得回退为 full。可靠日志仅在 result==OK 或 OVERLOAD 且 attempt 确实存在时消费 epoch，三类 no-attempt 故障均保留 backlog。close、full、rebaseline 和 destroy 同步释放 World/map。测试还覆盖零身份变化、位置交换、空 full、源映射在 pending 后改变以及恢复预算后的原 delta id 重试。

`7333dc3e` 增加默认关闭的 `--world-identity`，要求 `--world-replication`。服务端固定对象使用 id 1/2，预测槽使用 3–10，独立于既有 `client_view_ids` 的 1–8；映射在 World/预测槽创建后绑定，在 Session 后销毁。生产 `--connect` 以同一开关启用每连接接收 map，CLI 合同覆盖非法组合、服务端/远端接受和 help，但未把独立测试客户端误记为该生产客户端的专用验收。

`132211c4` 增加 `test_core_app_network_world_identity` 与 `..._reliable`。两个不同设备经真实 TLS/AUTH-v2 和独立 World Session 收包：固定 id 正反映射正确，B 断开产生 UNBIND、重连产生 BIND；仅 A 的线上 identity hash 被篡改时，A 保留 last-good 并 NEED_FULL、B 继续 delta，A full 恢复后继续。publication 精确检查 UNBIND/BIND；reliable 允许慢读者逐出后以 full 重同步到同一状态，仍拒绝引用被拒绝基线的过期 delta。普通关联选择 **7/7 PASS**，Clang ASan+UBSan+LSan 的 recovery、loopback、map 和两个生产场景合计 **5/5 PASS**，无诊断；完整门禁与远端结果以 `Implementation_Status.md` 的最终记录为准。

边界：不同实体的历史重绑由 Session 真实 socket 用例覆盖，生产固定对象/预测槽不为此虚构运行时改绑 API。aspect、跨 World 换级身份迁移、共享 live World、跨机和完整 CryENGINE parity 仍开放。独立 scoped review（含最终测试环境修正复核）为 **Ready: Yes**，无未关闭发现；完整门禁与远端结果以 `Implementation_Status.md` 的最终记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-25）：Aspect BRA2 的身份关联与迁移边界

`BreakAspectStoreConfig.persistent_identity` 是默认 false 的可选开关。启用后，调用方通过 `break_aspect_object_bind_identity` 把非零 u64 绑定到一个 live Aspect 对象；启用但未绑定的对象仍输出逐字节兼容的 BRA1。绑定后的记录改用 BRA2：在 20 字节 BRA1 固定头之后、record epoch 之前插入 offset 20..27 的 `persistent_id:u64le`，即 BRA2 的 epoch 从 offset 28 开始。身份不进入 Aspect schema hash，也不改变 BRWD、BRFG 或消息 ID。

该 u64 是调用方提供的关联值，Aspect 网络库不反向依赖 ECS `BreakNetEntityMap`。它不能替代 World/Entity 映射，也不提供 BRWD/v2 的位置交换或跨 World 重绑语义。BRA2 仍携带原 `object_id`，接收方必须已有相同 index/generation 的 pre-adopt live 对象；persistent id 只用于学习、查询和冲突检查，不能选择另一个 handle 或自动创建对象。

live 对象不能改绑，同 id 重绑幂等，其它 live 对象不能占用同一 id。合法首条 BRA2 可由 pre-adopt 对象学习身份，但只有 schema、身份唯一性、mask、所有值、精确包结束和 epoch/hash 全部可提交时，身份才与值、active mask、record epoch/hash 一起生效。DORMANT/DESTROY 控制记录也在完整校验后原子提交身份；malformed、stale 或 conflict 不留下半次绑定。后续 BRA1 保留身份。显式对象销毁退休 generation 后，gen2 可重新绑定同一 id，旧 generation 的延迟包仍为 STALE。

既有 AOI enter/stay/leave 无需第二套 scheduler：baseline、dirty 和 DORMANT 都经同一编码器产生相应 BRA1/BRA2，dirty/epoch/budget 重试规则不变。实际用例固定 id `0x1020304050607080`，在 AOI enter/stay/leave 后均按 id 找到原 handle，DORMANT 后 active mask 为 0 而身份保留；Tasks 1–3 的 direct/replication/session 最终 focused CTest 为 `5/5 PASS`。

本切片只关闭 Aspect 线上身份表达与关联缺口。core_app aspect 持久身份生产启用、跨 World/跨 handle 自动迁移、共享 live World、权威 simulation 合并和完整 CryENGINE parity 仍开放；BRA2 的 gen2 复用不是跨 World 迁移。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：core_app 固定 Aspect 身份的生产使用边界

core_app 现在以独立、默认关闭的 `--aspect-identity` 使用既有 BRA2，而不是改变 ECS/BRWD 身份事务。服务端开关要求 `--aspect-replication`，只把两个既有 POD 对象的 `{1,1}`/`{2,1}` 绑定到持久 id **1/2**；默认配置和未绑定对象继续 **BRA1**。该开关与 `--world-identity` 独立，启动绑定失败走既有回收路径。

两种真实验收拓扑分别是：生产服务端与独立 `test_core_app_net_client aspect-identity` 学习 id 1/2；canonical `test_core_app_remote_peer` 与生产 `core_app --connect --aspect-identity`（另跑公共组件 driver）学习自定义 source/target id `1234605616436508552`/`2464388554683811993`（hex `0x1122334455667788`/`0x2233445566778899`）。remote 只 pre-adopt 原 handle，不预绑这两个 id；身份仍须与值、active mask 和 epoch/hash 在完整 BRA2 校验后原子提交。BRCE 的 target 保持 **4294967298**，不改用 persistent target id。

实测为 Task 1 transport **190/190**、focused **2/2（10.84 秒）**，Task 2 默认 BRA1/新 BRA2 回路 **2/2（48.47 秒）**，Task 3 direct **10/10**、当时 focused **10/10（32.08 秒）**。最终修正的 `combat_aspect_identity_ready` 配对在 level/combat source/target 已建立后发送同一完整 BRA2：启用方学习 target id 并保持 source id=0；未启用方 `errors=1`，保留 World applied=1、SHOT/DAMAGE 和 health=93，同时 Aspect initializations/applied/rejected/drained/projection/identities 全为 0。首个 completed packet 在任何 Aspect commit 前被拒绝会回收半初始化 receiver。CI 精确选择本地注册 **79**，两个新增名字注册 **2** 项，语义 **1/1 PASS**；远端执行 **NOT RUN**。

本项不交付动态 id 分配、跨 World/跨 handle 自动迁移或共享 live World；gen2 复用仍不是跨 World 迁移。两种验收不冒充生产服务端/生产客户端专用 Aspect 回路，该组合 **NOT RUN**。跨机、实体平台、QNX、`#326`、全进程 core_app TSan 与完整 CryENGINE parity 也未关闭。Task 4 的本地最终门禁按实际输出记入 `docs/Implementation_Status.md`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：Aspect AOI Real 的两阶段退休调度

`1a75065f` 为 `BreakAspectReplication` 增加显式退休入口和 pending 查询。retire 先把 Real 移出 AOI 空间索引，再标记 retiring 并逐连接安排控制记录；AOI 查找只接受 active Real，因此旧 enter/stay 输入不会复活正在退休的对象。普通 scope leave 仍只产生既有 DORMANT/DESTROY 控制，不自行退休本地 handle；显式 retire 则会把可见 Ghost 的 pending DORMANT 升级为 DESTROY，并清除从未收到 baseline 的 Ghost。

最终化是独立的第二阶段。每个连接的 DESTROY 仍经既有 encode/fragment/budget/send 路径推进，只有完整成功才清该 Ghost；预算和回调失败保留可重试状态。每次完整成功 sync 和 disconnect 后扫描所有 retiring Real，只有所有相关连接均不再阻塞时才执行 Store destroy 和 Real 清理。多连接、多 Real、callback 失败、预算恢复和 disconnect 的直接回归合计 **21/21**；真实 Session/socket 回归合计 **16/16**。

Task 1 先以缺少两个公开 API 的编译 RED 开始，再实现到 direct **17/17** 和 focused **5/5**。Task 2 的新行为在既有生产实现上直接 GREEN，随后分别对“只扫描首连接、disconnect 不扫描、超预算误记 sent、DESTROY 清 BRA2 身份”做临时变异，均取得预期 RED，按原 SHA-256 恢复后回到 **21/21**。Task 3 的真实双 socket 用例对“只扫描首连接”变异取得 A 完成后过早本地退休的 RED，精确恢复后回到 **16/16**。这些变异均未提交。

本切片不改变 BRA1/BRA2 字节、BRFG、schema hash、record epoch 或远端 apply。本地 Store generation 的最终退休与远端身份生命周期必须分开理解：远端 DESTROY 清 active mask 而保留 BRA2 identity，本地 gen2 复用不等于远端自动 adopt，更不提供跨 World/跨 handle 迁移。core_app 没有自动调用退休 API；共享 live World、权威 simulation 合并、完整资产链和完整 CryENGINE parity 继续开放。Task 4 本地门禁和最终 HEAD archive 只按实际结果记录于 `docs/Implementation_Status.md`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：Aspect 退休后的显式跨 handle 身份切换

`2591fbec` 的 `break_aspect_object_migrate_identity` 把同一 Store 内的非零 persistent id 从旧 handle 显式切换到新 handle。API 在 owner 线程执行，完整预校验全部成功后才进入无分配、无 I/O、无回调的原子提交；任何错误都在首次写入前返回，source/target 的身份、值、active mask、revision、record epoch/hash 与 schema hash 保持原样。错误矩阵覆盖非 owner/disabled、零 id、非法或相同 handle、source 过期/未绑定/id 不符、防御性 id 冲突、used target（含空 placeholder）、target 旧 generation、同槽非下一代和 generation 溢出。

同槽只接受严格下一代；不同槽只接受未使用且 generation 不低于该槽退休代的 target。不同槽提交会退休 source，同槽提交会重建原槽；二者都只保留 target 的 live id。target 的值存储、active mask、value revision、record epoch/hash 和自动编码器历史均清零，schema lock/hash 保留。**旧值和 epoch 不转移**，后续唯一合法起点是 fresh BRA2 **epoch 1 baseline**。

与 AOI 退休组合时，同槽 gen2 和不同槽 replacement 都必须遵守：authority 旧 Real retire → 每连接 DESTROY 完成 → 注册替代 Real 并绑定同 id → remote 显式 cutover → 新 AOI enter/sync 发 baseline。cutover 必须先于 replacement baseline 的计算和发送；未迁移的独立 fixture 中 gen2 baseline 返回 `STALE`，成功 fixture 不复用该拒绝状态。旧 gen1 BASELINE、DIRTY、DESTROY 的真实保存字节在新 baseline 后重放均为 `STALE`，并且新值、epoch 1 和 id→target 映射不变。

直接 Store **27/27** 覆盖空 placeholder/id 冲突和完整失败矩阵，replication **23/23** 覆盖同槽与异槽的 fresh baseline、旧包和精确 BRA2 magic；临时保留 target 旧 record epoch 的变异使 fresh-epoch 断言 RED，恢复后回到 **23/23**。这只是单连接应用显式编排能力，不自动逐连接迁移，不搬 ghost/dirty/encoder/epoch 状态，也不提供多连接协调、跨 World、core_app 自动替换或共享 live World。Task 4 本地最终门禁按实际结果记入 `docs/Implementation_Status.md`。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：显式迁移的 automatic-encoder 直接覆盖

`ecc11c99` 将 direct Store 覆盖补至 **30/30**。新增探针不复用 AOI scheduler 的显式 epoch，而是直接调用 automatic wrapper 建立 epoch 1/2 历史：成功时证明同槽 source 和异槽旧 target 的 encoder 历史都不会污染 fresh BRA2 epoch 1；失败时证明错误 generation 和 used-target 拒绝不会清 source/target high-water/hash。公开重放、下一自动包、完整字节和 apply 是观察边界，没有增加 test-only getter。

未修改生产实现，初始 direct/focused 为 **30/30、5/5**。两类区分性变异均得到预期 RED，生产源码按原 SHA-256 恢复后重回 **30/30**。本项只补终审 Minor 的证据，不改变“不搬 encoder/epoch/ghost/dirty 状态”的设计，也不关闭自动/跨 World 迁移、多连接协调或共享 live World。


## 补充（2026-12-26）：跨独立 Store 的显式身份 handoff

`145858cf` 把现有同 Store 身份切换扩展为独立双 Store 原语，但保留 fresh-lifecycle 边界。API 要求两个 Store 都由当前 owner 线程持有、schema hash 相同且 persistent identity 开启；target 必须与 source 的完整 handle 不同。两个 Store 都扫描全部 live 槽排除 id 冲突，target 必须 unused 且 generation 不属于旧退休代，source gen max 不能退休时返回 OVERLOAD。所有失败在首次写入前返回。

提交只退休 source 并初始化 target，不复制值、ghost/dirty、active/revision、record 或 automatic encoder 历史。新 target 从 BRA2 epoch 1 baseline 开始；不同 handle 是旧 World epoch 1 重放隔离的必要条件。source Store 的 id 反查必须 STALE，target Store 只反查 replacement。

两组 AOI 直接验收由 `d0fa9310` 交付，replication **25/25**。no-handoff fixture 独立拒绝 gen2 baseline；成功 fixture 先 handoff 再 sync，旧 BASELINE/DIRTY/DESTROY 在 A/B 两端都 STALE。初次“不退休 source”变异因旧 handle generation 已推进而未被旧 handle getter 捕获，补上 source Store `find_identity=STALE` 后精确得到 **24 PASS + 1 FAIL / 25**；恢复后 **25/25**。

真实双 Session/socket 验收为 **19/19**，到达/drain、旧包拒绝和计数见 `online_session_network.md` 及状态文档。本项不是共享 live World、自动迁移或跨 World 状态持久化，多连接仍须应用分别显式编排。


## 补充（2026-12-26）：跨 Store active 状态接续

`8ce7ef59` 把既有跨 Store 提交提取为 `copy_state` 私有 helper，身份 API 走 false，状态 API 走 true。校验顺序、相同 handle 重放防御、双 Store 全槽 id 冲突和 generation 规则不变。状态路径只复制 source active mask 中的值/长度，并接续 active mask/dormant；未激活历史保持 target 初始化零值。

本地 value revision 与 record/encoder 不复制。target revision=0、record epoch/hash=0、encoder epoch/hash=0；第一次自动 baseline 为 epoch 1，第一个实际 setter 变化将 revision 推到 1。不同 Store value stride 按各自 `value_at` 布局逐 Aspect 复制，零长度 BYTES 和 dormant 均有直接测试。

direct **39/39**，包含四种类型、不同 stride 和失败原子性；真实 Session **20/20**，保留身份对照。状态值在 baseline 前可读不等于 record 已推进，也不等于 authority 自动同步。版本化持久化、schema 转换、自动/多连接协调和共享 live World 仍开放。
## 补充（2026-12-26）：退休 generation 与 baseline 交付边界

同 Store 异槽和跨 Store 身份迁移都拒绝已退休的 max-generation target，返回 `OVERLOAD` 且不改变 source/target；不能借清空 record epoch 复活相同完整 handle，继而接受旧 BRA2。两个直接回归覆盖旧高 epoch 包与 fresh epoch 1 的冲突，最终 direct **37/37**。同槽合法下一代到 `UINT32_MAX` 不受限制。

AOI 退休另区分 baseline attempted 与完整成功：任何基线分片进入发送回调即属于可能已交付，retire/leave 必须据此安排控制记录；只有全部回调成功才设置 baseline_sent 并结束重试。这样 post-delivery callback error 不再让远端残留 active 对象，退休最终化仍等待 DESTROY 成功或 disconnect。新增 post-delivery 退休回归后 direct **26/26**，既有部分发送、重试和真实 Session 合同保持。


## 补充（2026-12-26）：换级 force-baseline 的 Ghost 边界

`43198d75` 的 `break_aspect_replication_force_baseline` 是 owner 显式、按连接生效的窄入口。NULL/非 owner、零连接和未知连接沿用既有拒绝分类；有效调用仅遍历目标连接的 ghost 数组并清除 `baseline_sent`。它不改 `baseline_attempted`、dirty、pending leave、in-scope、Real/Store 或其它连接，不分配内存，也不直接发送。因而 post-delivery 退休所需的 attempted 历史、leave/reentry 控制和其它连接的发送序列保持原语义。

后续 enter/stay sync 复用现有完整 active baseline、record epoch、分片、预算和重试路径。记录后回调失败仍保留 attempt high-water 和 dirty，下一次 sync 以新 epoch 重试；force 本身不吞 pending leave，已有 DORMANT/DESTROY 重试仍按原控制记录完成。core_app 只在非零旧水位低于最高 level 时调用一次 force，首次或迟到连接由既有首次 baseline 覆盖，发送失败由 ghost 重试而不重复 force。

普通换级不重建 Store，不改 persistent identity、完整 handle、active mask 或 authority value revision。远端 record epoch 仍只由成功 apply 推进；包到达但未 owner drain 时不提前改变投影。这与显式跨 Store handoff 的 fresh Store 生命周期是不同能力。

直接验收最终为 replication **28/28**，既有 direct **41/41**、Session **20/20**；core transport **191/191** 验证两个对象在 level 9→10 后重发两个 BRA1，同级和回退 level 不再发送。临时不清 `baseline_sent`、清零整个 ghost、拒绝路径误清状态和跳过 core_app force 均取得区分性 RED，随后精确恢复。自动跨 Store/跨 World 持久化、多连接自动协调、共享 live World 与权威 simulation 合并未由本项交付。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：core_app 权威客户端视角只读快照

`8a7d6847` 在 transport 内为八个连接各保存一份 `CoreAppNetClientViewSnapshot`，并提供 `core_app_net_transport_client_view_snapshot` 只读查询。该切片当时只从当前连接自己的 `world_authoritative` prediction slot 中、成功且 `report.written != 0` 的 authority merge 之后读取组件 19/20；2026-12-29 起增加文末所述 fresh 完整 unchanged 路径。它从不从 diagnostic inbound 直接取值。写入前用局部 staged 填齐 slot、非零 session、level、原始量化 yaw/pitch 和方向，再单次提交；缺少 19 或 20 时不发布半快照，rejected merge、他人 slot 和非可写组件不推进当前快照。

查询对非空 `out` 先整体清零。NULL transport/out 或越界 slot 返回 `BREAK_RUNTIME_INVALID`；功能未启用、尚未 open/merge、close 后、旧 session 或旧 level 均返回 `BREAK_RUNTIME_OK` 和全零无效快照。open 在 map 分配与授权前先清对应槽，close 在任何功能开关提前返回前清槽，rebaseline 在重新授权前清全部槽；查询另核对 `world_open`、当前非零 session 和 level generation。因此旧连接或旧关卡残留组件不会重新变有效，而当前代 rejected merge 保留上一份有效快照。

`yaw=0,pitch=0` 是合法看向 +Z 的视角，`valid` 不由 0/0 决定。yaw 是 wrapping u32，但一圈相位只取低 16 位：`yaw_radians=(yaw & 0xffff)*2π/65536`；pitch 以有符号 i32 乘同一比例。方向为 `(sin(yaw)*cos(pitch), sin(pitch), cos(yaw)*cos(pitch))`，double 中间计算后转 f32。直接测试还证明没有新 applied packet 时 diagnostic inbound 的变化不影响查询，合法 0/0、越界 pitch、他人 slot/组件、close、同槽新 session 重连和 level rebaseline 都有明确断言。

查询不分配、不加锁、不执行网络或 World 写操作，只供 CoreAppThread 使用；这是 core_app 内部 POD API，不进入 wire 或公共 ABI。`d98516f4` 在成功提交后通过该查询追加 `network_authoritative_view` 诊断，既有 `network_client_view` 与 stats 保持原样。诊断行不是送达、交互或开火计数。

本项只交付 authoritative-only 的只读数据面，不把合并视角接入 BRCF，不交付通用交互、视锥/LOS、共享 live World 或完整 CryENGINE parity；原“服务端读取合并的视角组件 19/20（交互与视线）”开放项仍保留。完整证据与 Task 1 清理变异的等价性边界见 `docs/Implementation_Status.md` 和 Task 3 报告。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：只读权威视角成为单载具进入门输入

`ff666dd2` 和 `f5f9dbbf` 将前述每连接 `CoreAppNetClientViewSnapshot` 接入现有远端载具进入裁决。transport 在当前服务端应用 tick 同时生成 input 与 view intent；open/close/rebaseline 和 session/level 查询门继续隔离旧代。client-view 开启而无有效快照时 REQUIRED/no-VALID fail-closed，关闭时零 flags 保留 legacy。

真实进入仍先满足原 3 m 水平 reach，再比较眼位（人物位置 +0.25Y）到 chassis 中心的归一化三维目标向量与权威 view direction，严格 **dot > 0.8**；缺 applied intent、零长度或非法方向拒绝。exit、local enter、驾驶与 session leave 不看该门。旧 7/8 字段录像保持 legacy，新 12 字段录像保存 flags 与三个 f32 bits，record→replay 使用相同应用 tick 数据，不读取实时 transport。

Cry 参考仅用于当前窄门：`CInteractor` 的 `"p"` 邻近查询与 `dotToItem > bestDotResult`。这不交付完整 Interactor、多候选优先级、世界 AABB/AABB fallback 或物理 LOS，也不把合并视角接入 BRCF。离线 fixture tick 60 从 +X（dot 约 -0.332）修为 +Z（约 0.913），正式 remote 首次鼠标为 0.1，原 enter/exit 与 replay 一致断言均保留。

因此原“服务端读取合并的视角组件 19/20（交互与视线）”开放行继续代表通用交互/视线能力；共享 live World、跨机和完整 CryENGINE parity 仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：权威视角的单载具视线段/AABB fallback

`576f0ed7` 与 `8f8a4270` 扩展前述每连接权威视角的现有玩法消费者。remote enter 仍先过 3 m 水平 reach 和严格中心 dot；仅 dot 失败时，当前 intent 必须精确为 REQUIRED|VALID，才以同一 eye/view/reach 构造线段，对完整旋转后的权威 chassis 世界 AABB 做六轴 SAT。缺 applied intent、REQUIRED/no-VALID、非法方向或几何失败均 fail-closed，旧 session/level 的无效快照不会经 box 路径复活。legacy 和既有 dot winner 不被新盒测试否决。

SAT 保留参考边界：面/边/角接触和内部起点相交，三轴同时精确 `min==max` 的点盒、反向 bounds 与 NaN/Inf 拒绝；平面退化盒仍按 SAT。fixture bits **3210656048 1050693244 1052966569** 对应中心 dot **0.710799**、盒内目标距离 **1.837998**，所以 tick60 是真实 box fallback。tick80 仍同时背向并离开 AABB，tick90 仍走原 dot winner；tick1、exit70、legacy 五事件、100 条数据及 101 quit 不变。

本项不修改权威 World、组件 19/20、transport 快照生命周期、BRPI/BRWD/BRCF、wire/schema 或录像字段，也不把合并视角用于开火。local enter、exit、驾驶和 session leave 不变；完整 Interactor、多候选、物理 LOS、OBB/render bounds、共享 live World 与完整 CryENGINE parity 仍开放，原“交互与视线”开放行保留。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-29）：Aspect 换级 baseline 的 CSNP/AOI 门控

core_app 在 AOI sync 之外保存每 slot `aspect_csnp_level`。只有 CSNP 编码成功且发送给该 slot 返回 OK 才记录其 level；落后水位使该 slot 不参与新 level 的换级 AOI sync，失败不会先清 Ghost baseline 或增加 `level_baselines`。当前 level CSNP 接受后，旧非零 `aspect_synced_level` 落后的 slot 在 outbox 后执行一次既有 `break_aspect_replication_force_baseline` 和 AOI sync，输出完整 active mask，而非依赖自然 DIRTY。

已经处于当前 level 的普通 sync 保留原 outbox 前顺序；首次/迟到连接的初始 baseline 也不改为换级请求。新 level 等待按 slot 独立生效，不暂停其它已就绪连接。身份目录触发 `net_slot_move` 时，AOI scope/result、首包标志以及 synced/CSNP 水位一起迁移，源槽清零；关闭、释放、新增和销毁路径均清理。

真实 outbound 回归解析 BRFG 中的 BRA kind/mask，区分 full 与 DIRTY，并验证 encode/send 故障后只恢复一次 full。另有真实身份 reclaim 用例覆盖临时 slot 已完成 baseline、同 tick 换级且值不变、迁移后恰好一次 full。最终直接 **199/199**、相关聚焦 CTest **4/4**；AOI 算法、复制 wire 与显式跨 Store 状态 handoff 均未改变。

## 补充（2026-12-29）：fresh unchanged merge 与不猜槽的客户端 full

`BreakWorldMerge`/`BreakAuthorityMerge` 的通用权限模型不变：每连接仍只拥有当前分配给自己的 prediction slot，组件仍只有 19/20，pitch 限幅不变。core_app 的变化只在调用时机和快照发布：每槽 `break_world_session_drain` 前后比较 `applied_packets`，只有实际增加才 merge；不能用 drained、分片到达或 diagnostic 残留代替。既有 `written!=0` 路径不变，unchanged 只有在 `report.entities==1、skipped==0、written==0、unchanged+kept==2` 时才视为完整视角。随后读取的仍是 authoritative World 中本连接 slot 的 19/20，并用 staged 一次发布。

因此 fresh full 即使 0/0 与 authoritative 初值完全相同，也能建立有效 +Z 快照；同值 full 可在 close/reopen 的新 session 或 rebaseline 的新 level 重新建立快照。无 applied、malformed、rejected 和他人 slot 不推进当前快照；close/rebaseline 后更不能复活旧值。缺组件 19 或 20 的 unchanged merge 不满足完整条件，非法 pitch、越权写和 record/replay 的既有拒绝不变。

正式 remote 不再依赖 `remote_own_slot` 或“值不同”门控。每个成功呈现的新 World 包后最多发送一次 full：在 presentation clone 上遍历 `{3+i,1}`，对实际同时具有 19/20 的所有候选槽写当前量化值，再沿用原 full 编码、delta id、epoch 和分片路径。authority firewall 只合并当前连接拥有的槽，所以共享 PSK 的重复 key-id、匿名缺组件 10 和 slot 迁移均不需要客户端猜槽。unchanged full 的 clone/编码/带宽/merge/trace 成本是明确接受的；`view_sent` 不是 merge ACK，也没有新增 merge ACK。

现有 transport 测试已改为先编码并排入真实 BRWD full，再由 drain 增加 applied 后验收；直接修改 diagnostic 只用于证明无 fresh packet 不更新，不能冒充 merge。remote self-test 在实际发送边界重组/解码 full，分别覆盖重复身份和无组件 10；真实单/双正式 remote CTest 覆盖生产合并与共享 PSK 双向隔离。匿名发送编码/direct 合并不宣称匿名正式 remote 生产回路已验收。`remote_prediction_project` 与 `core_app_remote_prediction_world` 仍保留唯一 `remote_own_slot` 资格，未包含在本修复内。
