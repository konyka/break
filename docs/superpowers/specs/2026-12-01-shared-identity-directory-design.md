# core_app 多服务端实例共享身份目录（设计）

日期：2026-12-01

状态：设计已确认，待编写实施计划。实现采用 TDD；本文件不表示功能已经交付。

## 1. 背景

当前 `core_app` 的身份目录完成两件事：

- `net_reclaim_identity_slots` 在认证后按目录寻找空闲槽，并迁移整条连接的每槽状态，使同一设备重连时尽可能回到原槽。
- `--identity-directory-file` 每 60 tick 原子保存单进程目录，并在启动时读回，使该行为跨一次服务端重启保持。

现有文件是“槽号 → 最后身份”，只适用于一个写者。多个服务端实例若各自读取一次后定时覆盖同一文件，会丢失其他实例刚写入的记录，也不能在认证时原子解决同一身份的偏好槽。

本子项目增加一种独立的共享目录模式，让同一本地文件系统中的多个服务端实例通过共享存储协议协调“设备身份 → 偏好槽号”。默认模式和已有单实例文件格式保持不变。

## 2. 目标与非目标

### 2.1 目标

1. 同一 `key_id` 的设备从任一参与实例重连时，都能读到同一个偏好槽；该槽在目标实例可用时迁回，不可用时不抢占。
2. 多实例并发首次登记身份时，不丢记录、不产生同一身份相互冲突的偏好槽，也不把各实例的连接数合并成一个全局 8 连接上限。
3. 共享文件的读取、合并和原子替换是一个跨进程互斥协议；任何实例都不能直接用自己的旧快照覆盖最新文件。
4. 锁忙、损坏输入、容量满、写入失败、提交后持久性未知和解锁异常均有明确结果；运行期失败不破坏最后确认的快照。
5. 新增行为只在显式共享模式下生效。既有单实例持久化、匿名发布、预测、World、认证和命令行默认行为保持兼容。
6. 以真实多进程 TLS + AUTH v2 场景验收，不以两个内存对象或一次文件读写代替多实例证据。

### 2.2 非目标

- 不实现跨机器 TLS 目录服务、服务发现、目录复制或故障转移。
- 不承诺 NFS、SMB 或其他网络文件系统的锁与原子重命名语义；首轮只验收本地文件系统。
- 不共享 World、连接、物理状态、输入队列或关卡状态，不做服务端之间的连接交接。
- 不实现连接所有权、强制单实例登录、活跃实例租约、实例 ID 或 fencing token。
- 不自动驱逐历史身份，不允许运行时通过外部手改文件变更既有身份记录。
- 不把 Windows 构建、线程互斥或源码级合同写成 Windows 多进程端到端证据。

## 3. 方案取舍

### 3.1 采用：共享文件协议

复用 `break_keyring_lock` 的 POSIX/Win32 锁实现和 `PlatformAtomicWriter` 的原子替换能力，新增固定容量、严格解析、锁内读改写的共享目录模块。

优势是改动集中、默认路径不受影响，并能用现有进程、故障注入和 sanitizer 测试设施验收。限制是只覆盖共享本地文件系统。

### 3.2 后续独立项目：TLS 目录服务

跨机器部署应另建服务项目，复用 `break_net` 的 TCP/TLS、AUTH v2、消息注册、相关 ID 和限额。它需要独立设计请求协议、租约、重连防护、恢复、服务发现和可用性，不与本文件混合交付。

### 3.3 不采用：身份哈希直接取槽

哈希取槽无法避免不同身份碰撞，也不能表达“记录槽空闲时迁回”的现有语义，因此不满足验收目标。

## 4. 可复用基础与新增部件

现有基础：

- `engine/src/platform/keyring_lock.h`：`BreakKeyringLock`、阻塞独占锁和释放检查。
- `engine/src/platform/platform_fs.h`：`PlatformAtomicWriter` 及 `platform_atomic_writer_commit_status` 的三态提交结果。
- `engine/src/crash/break_crash_cluster.c`：独立 sidecar 锁保护“读取—修改—原子替换”的 POSIX 参考。
- `engine/tests/test_fork.h`：POSIX 子进程超时等待和读取辅助。

新增部件：

1. `core_app_identity_shared.{h,c}`：只负责共享目录的固定容量内存快照、严格格式、查询、刷新及原子登记，不持有网络或 World 指针。
2. `break_keyring_lock_try_acquire`：在现有锁类型上增加非阻塞获取，返回 `OK`、`BUSY`、`FAILED` 三态；既有阻塞 `break_keyring_lock_acquire` 和释放接口不变。
3. transport 适配：共享模式下按身份查询偏好槽，认证后登记未知身份，周期刷新其他实例新增的记录，并复用 `net_slot_reusable` 与 `net_slot_move`。

所有新增代码遵循仓库现有 C11、命名、固定容量、所有者线程和 Google 风格约束，不引入第三方依赖。

## 5. 配置与兼容性

新增配置字段和命令行选项：

```c
const char *identity_directory_shared_file;
```

```text
--identity-directory-shared-file PATH
```

规则：

- 与 `--identity-directory-file` 互斥。
- 要求 `--keyring-file`；共享 PSK 不能把不同设备作为独立身份登记。
- 不要求 `--prediction` 或 `--world-replication`，身份目录仍服务于连接槽本身。
- 路径必须非空，并能安全容纳后缀 `.lock`；长度超限在创建配置时拒绝。
- 未设置时不分配共享目录状态，不改变任何既有 trace、schema、连接分配或文件。

## 6. 文件格式与内存模型

### 6.1 格式

共享模式使用独立格式，不读取或改写单实例文件：

```text
# core_app shared identity directory 1
6465766963653061 1
6465766963653062 1
```

每条记录为：恰好 16 个小写 hex 字符的 `key_id`、一个空格、一个十进制槽号和换行。

约束：

- 头部必须精确匹配；空文件、截断行、额外字段、非法 hex、非法槽号、重复身份和非规范顺序均拒绝。
- 槽号为 0 到 `CORE_APP_NET_MAX_CONNECTIONS - 1`。
- `key_id` 全零的记录无效。
- 身份唯一；不同身份可以具有相同偏好槽。
- 记录按 `key_id` 的 8 字节无符号字典序排列，写文件时稳定排序。
- 最多 1024 条，与逐设备 keyring 的容量一致；合并后的并集超限返回 `OVERLOAD`，不写文件。
- 记录只新增，不随断开删除，也不因本地迁移改变。

### 6.2 偏好与占用分离

文件记录的是长期偏好，不是任何实例的当前占用证明。各实例继续独立执行本地 8 槽限制。

- 未知身份首次认证时，以其首次认证所在槽作为候选偏好。
- 已知身份永远使用文件中的偏好，不因某次连接暂时落到其他槽而改写。
- 偏好槽被其他连接占用，或仍有异步 World 工作时，连接留在当前槽；后续同步在槽可复用时再迁移。
- 同一身份并发到达两个实例且文件尚无记录时，第一个成功提交的记录生效；后一个实例在锁内读到后采用该记录，不再提交自己的候选值。
- `net_slot_move` 只迁移本进程连接状态，不修改共享文件。

因此，不同实例的总连接数可以超过 8；同一偏好槽也不表示全局独占。

### 6.3 快照刷新与不可变记录

- 启动时，数据文件 `ENOENT` 只表示首次使用，内存从空目录开始；其他读取或解析错误拒绝启动。
- 启动成功后，数据文件消失不再解释为首次使用，而是同步失败。
- 运行期每 60 tick 尝试一次刷新，认证后的未知身份登记可立即触发读写。
- 刷新允许增加本进程尚不知道的身份。
- 本进程最后确认快照中的身份，在新文件中必须仍存在且偏好相同；删除或修改既有记录属于 `CONFLICT`，整次刷新拒绝并保留旧快照。
- 损坏、冲突或读取失败不产生部分更新。

“记录不可变”使本切片不需要 revision、实例 ID 或 fencing token。所有正常写者都在锁内读取最新文件并做并集合并，不存在用旧快照覆盖新状态的正常路径。

## 7. 锁与原子登记协议

锁文件为 `<identity-directory-shared-file>.lock`。它是稳定 sidecar，不参与原子重命名；不能锁数据文件本身，否则 rename 后不同进程可能锁到不同 inode。

登记流程：

1. 以安全的 owner-only 方式打开或创建 sidecar；支持的平台拒绝符号链接和非普通文件。
2. 调用非阻塞锁获取。
   - `BUSY`：不读、不写，保留待登记状态，后续共享同步周期重试（至多每 60 tick 一次）。
   - `FAILED`：报告失败，不改变最后确认快照。
3. 在锁内完整读取并严格解析最新文件。
4. 与最后确认快照检查不可变记录约束，再查询或新增目标身份。
5. 若身份已经存在，直接采用文件中的偏好，无需重写。
6. 若身份不存在且容量允许，把合并后的规范完整内容交给 `PlatformAtomicWriter`。
7. 检查 open、write 和 commit 结果。
8. 无论成功或失败都关闭数据相关资源，并检查锁释放与 sidecar fd 关闭；失败路径不得遗留本进程持有的描述符。
9. 按下方三态规则更新内存快照和诊断。

锁内文件大小、记录数和路径长度均有固定上限。运行期不等待锁；启动时遇到 `BUSY` 也以明确阶段失败，不引入无限等待。

## 8. 失败与恢复语义

### 8.1 提交前失败

sidecar open、锁获取、读取、解析、冲突、容量、atomic open/write，以及 rename 前的 commit 失败，均不表示登记成功。

- 数据目标保持原值；最后确认快照不被部分替换。
- 当前认证连接不被强制断开，保留在本地槽，共享偏好处于待同步状态。
- 后续共享同步周期重试（至多每 60 tick 一次）时必须重新执行完整锁内协议，不能直接把内存快照写到文件。

### 8.2 rename 后结果不确定

`PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN` 表示新内容已经可见，但目录持久性未知：

- 本次解析出的偏好可被当前进程使用。
- 状态必须记录为 `durability_unknown`，不能宣称完整持久化成功。
- 后续操作先重新读取确认，不盲目重复写入。

解锁或关闭在 rename 后失败时，同样按“同步结果未知”处理；必须尝试关闭 fd 以释放 OS 锁，后续写入前先刷新。若无法证明目标是否已替换，则保留待同步状态并只通过重新读取恢复判账。

### 8.3 可观测性

新增共享目录专用 trace 和计数，至少区分：

- `saved`、`loaded`、`unchanged`；
- `busy`、`conflict`、`overload`；
- `failed`，并带 `stage=open|lock|read|parse|write|commit|unlock|close`；
- `durability_unknown`；
- 降级后的恢复。

相同持续错误不每 tick 刷屏；状态首次变化、首次出现新的失败阶段和恢复时记录。trace 不包含 PSK、keyring 内容、环境变量值或凭据。

共享目录不可用不绕过 TLS/AUTH，也不改变设备认证结果；它只是不能承诺本次偏好已跨实例同步。

## 9. transport 接入顺序

共享模式下，`net_sync_sessions` 的顺序为：

1. 同步会话认证和关闭状态。
2. 对新认证且具有非零 `key_id` 的连接执行共享查询或登记；待同步连接在后续共享同步周期重试（至多每 60 tick 一次）。
3. 到期时刷新共享目录，吸收其他实例新增的身份。
4. 对每个已认证连接查询偏好槽。
5. 使用 `net_slot_reusable` 判断目标槽；只有完全可复用时才调用 `net_slot_move`。

关闭、释放或会话变化仍执行现有本地清理，但不删除共享记录。异步关闭槽的防护与最近修复后的 `net_slot_reusable` 完全相同。

单实例模式继续使用原有 `identity_directory` 数组和文件协议，两套实现不能互相覆盖文件。

## 10. 线程与资源边界

- `core_app_identity_shared` 只由 transport 所有者线程调用，不创建线程，不引入后台回调。
- 内存快照在创建时分配固定容量，热路径不随记录数增长而再次分配。
- 单次读写有严格字节上限，正常文件约数十 KiB。
- 锁获取不等待；本地文件系统 I/O 仍可能产生有限系统调用延迟，网络文件系统不在首轮验收范围。
- 目录对象在 transport 停止并销毁后释放；不存在异步文件完成持有可能已释放的 transport 指针。

## 11. TDD 与验证

### 11.1 单元与协议测试

新增共享目录测试和锁测试，先观察目标行为失败，再实现：

- 缺失文件首次打开、规范读写、按身份查询、稳定排序和往返一致。
- 不同身份共享偏好槽；重复身份、全零身份、坏头部、截断、额外字段、非法 hex、非法槽号、非规范顺序和容量上限拒绝。
- 刷新只添加新身份；删除或修改最后确认记录返回 `CONFLICT`，旧快照不变。
- 非阻塞锁在另一持有者未释放时返回 `BUSY`，释放后可获取；POSIX 与 Win32 分支共用同一结果语义。
- 两个写者按受控交错执行时，每个写者都在锁内重新读取，最终文件保留全部身份且同一身份只有一个偏好。
- 锁、读取、解析、atomic open/write/commit、durability unknown、unlock/close 故障分别验证目标文件、内存快照、待同步状态和诊断。
- 关键变异至少包括：锁内不重新读取、直接覆盖旧快照、允许重复身份、误拒重复偏好槽、目标槽未检查异步关闭、提交失败仍清除待同步状态。

### 11.2 真实多进程场景

新增独立进程场景，不以进程级 AUTH 域下的两个 transport 对象替代：

1. 实例 A 使用逐设备 keyring，让设备 B 占槽 0、设备 A 占槽 1，并持久化 A 的偏好。
2. 实例 B 使用同一共享目录但独立端口，先让另一设备占用本地槽 0。
3. 设备 A 经真实 TLS + AUTH v2 连接实例 B；初始分配到其他槽后，最终迁到偏好槽 1。
4. 设备 B 已在实例 B 占用偏好槽时，设备 A 不抢占；目标槽经历异步关闭并完全释放后才迁移。
5. 多个独立写进程受控并发首次登记，最终文件不丢身份，所有实例刷新后得到相同视图。
6. 运行中制造锁忙、写失败和损坏刷新，连接继续执行既有认证行为，诊断明确，恢复后收敛。

POSIX 使用 `fork`/独立可执行进程和超时辅助执行竞争测试。Windows 至少运行锁与目录库的可用测试并参与 CI 构建；没有 Windows 多进程实测时，文档明确保留该证据缺口。

### 11.3 回归与交付门槛

- 既有 `test_core_app_net_transport` 125 项、`test_core_app_network` 41 项及新增用例全部通过。
- 普通、ASan+UBSan、TSan 的定向测试通过；真实 core_app 进程的既有 Lua/TSan 限制单独记录，不伪称通过。
- 默认关闭与单实例模式的行为、文件、schema 和 trace 合同不变。
- `build-aoi-net` 全量构建与 CTest 通过，命名、目标和仓库合同通过。
- `git diff --check` 通过，完成独立代码评审并修复阻断问题。
- 更新 `docs/Implementation_Status.md`、`docs/design/core_app_integration.md`、`docs/cross_engine/missing_capabilities.md` 和安全边界文档，均按日期追加，不改写历史。
- 提交并直接推送 `origin/master`，检查主 CI、Windows D3D12 和适用的兼容工作流。

## 12. 完成定义与后续边界

本子项目完成的准确含义是：多个本地服务端实例能通过共享文件原子协调不可变的“身份 → 偏好槽”，并在真实多进程认证场景中保持重连槽连续性，且默认路径无回归。

以下内容仍是独立后续项目：跨机器目录服务、连接所有权和租约、跨实例 World/物理状态交接、历史身份回收策略，以及 Windows 多写者实机证据补齐。它们不能从本文件的共享文件实现中自动推导为完成。


## 13. 实现记录（2026-12-01）

本节只追加交付事实，不改写以上已确认的设计历史。实现 BASE 为 `70e82fb89f04e1fa4283fb3bfe995fdfda7b8fb9`；文档与最终验证直接在该提交上进行。

### 13.1 实际提交

| 提交 | 内容 |
| --- | --- |
| `d3b35272e72cd22ebce3721d124545a08095f77c` | 非阻塞三态 keyring 锁获取 |
| `a4b53a402869354cbc95be8131636de2d6e13216` | 严格共享快照、刷新及解析 fuzz |
| `08d5c7c0321f7da9edcc4d9089c2ba452abb4982` | 锁内重读、原子登记、容量与真实写进程竞争 |
| `72c6375548b6dbf6a55ce607350868797e455238` | transport、CLI、pending 与本地槽迁移接线 |
| `add42b5704a1430458f8f27dd0750488f6aed566` | 真实双实例 TLS + AUTH v2 + World 槽场景 |
| `6d26abd27b1982c624c74ca45b426cce9e59958c` | 将测试迁移预算改为 15 秒期限及确定性 72 包回归门 |
| `70e82fb89f04e1fa4283fb3bfe995fdfda7b8fb9` | 60 tick 周期刷新、失败恢复、诊断与统计 |

### 13.2 实际接口与行为

- 平台层新增 `BreakKeyringLockTryResult` 与 `break_keyring_lock_try_acquire`，结果严格区分 `OK`、`BUSY`、`FAILED`；原阻塞 acquire/release 接口保持不变。
- 共享模块公开 `CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES=1024`、`CORE_APP_IDENTITY_SHARED_MAX_SLOTS=8`，以及 `CoreAppIdentitySharedResult`、`Stage`、`Outcome`、`Config`、`Record`。正式 API 为 `create`、`destroy`、`refresh`、`resolve`、`lookup`、`count`；parse/encode/fault 入口只存在于 `CORE_APP_IDENTITY_SHARED_TESTING` 测试编译域。
- `CoreAppNetTransportConfig` 在既有本地目录字段之后追加 `identity_directory_shared_file`，CLI 对应 `--identity-directory-shared-file PATH`。共享模式要求 keyring、排斥本地 identity directory 和共享 PSK；未配置时不创建共享对象，原单实例目录路径不变。
- 数据文件采用精确头部、严格递增且唯一的 16 位小写 hex `key_id`、单个空格、0..7 偏好槽与 LF；最多 1024 条。不同身份可以共享偏好槽。锁内协议为 sidecar 非阻塞加锁、完整重读与严格解析、不可变子集检查、有序并集、`PlatformAtomicWriter` 提交及清理。
- 新认证连接可立即登记；每 60 tick 的共享同步严格按 refresh、pending resolve、reclaim 执行。refresh 非 OK 时本周期不写 pending。只有 `OK` 与 `DURABILITY_UNKNOWN` 清除 pending；`BUSY`、`FAILED`、`CONFLICT`、`OVERLOAD` 留待后续周期。迁移仍使用完整 `net_slot_reusable`，不会占用仍在异步关闭的槽。
- `event=identity_directory_shared` 记录实际 result/stage/operation，恢复以 `result=recovered` 加 `outcome` 表示；停止时 `event=network_identity_shared_stats` 输出八项 API 计数。持续相同错误限流，但计数不因未写 trace 而遗漏，且不记录 key_id、PSK、keyring 或环境变量值。
- Task 5 的最终测试合同不是旧稿的 64 包上限：客户端迁移循环采用 15 秒 deadline，驱动在 A 仍处初始槽 3 且 progress 至少 72 包后才释放 C，再要求 A 迁到偏好槽 2。该期限与 72 包门是测试同步和回归机制，不是新的产品协议或生产功能。

### 13.3 最终验证事实

- `git diff --check` 与完整 `cmake --build build-aoi-net -j2` 通过。完整 `ctest --test-dir build-aoi-net --output-on-failure -j2` 共注册 529 项：525 项执行通过、0 失败、4 项条件 skip，耗时 423.05 秒。skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，均不计为执行通过。
- ASan+UBSan 指定目标构建通过；`ASAN_OPTIONS=detect_leaks=1` 下六项 focused CTest 6/6 通过，包含共享目录、transport、锁、两个真实进程场景和 fuzz smoke，无 ASan、LeakSanitizer 或 UBSan 报告。显式两路径回退实际执行根构建树 fuzz 二进制：seed 97、20,000 次、accepted=815，退出 0。
- TSan 的共享目录、transport、锁三项库级测试 3/3 通过，无竞态报告。真实 `core_app`/Lua 进程未在 TSan 下运行，不能据此作进程级 TSan 结论。
- 命名、目标、兼容、CTest 配置及三个既有网络回归共 8/8 通过。目标合同实际用 `nm` 拒绝正式 `core_app` 中任何 `_for_test` 或 `test_hook`。直接运行 transport 为 133/133，包含本地目录重启持久化和共享默认关闭保持本地行为两项。
- 各任务的 RED/GREEN、有效变异与恢复证据见 `.superpowers/sdd/2026-12-01-shared-identity-directory/task-1-report.md` 至同目录 `task-6-report.md`；本次最终复验没有把历史 mutation 结果伪装成重新执行。

### 13.4 仍未覆盖的边界

本实现只关闭本地共享文件系统上的多实例“身份到偏好槽”协调。记录不是连接租约或全局占用证明，不提供跨机器目录服务、跨实例 World/物理/会话状态交接、历史身份回收或全局槽独占。网络文件系统语义未验收。Windows 多写者、rename 后失败、真实 OS lock fault 与真实 TLS 场景仍只有后续执行计划，没有 Windows 运行证据。

后续可为 60 tick 调度增加 wall-clock cadence 断言，以区分 tick 数正确与实际时间调度异常；这只是测试改进建议，本次未实现，也不构成新功能声明。独立全分支评审、远端工作流及其收据不在本实现记录中预写。


## 14. 终审修正：首次创建、确认后删除与 sidecar 检查（2026-12-01）

本节只追加最终全分支评审后的行为修正，不改写前述设计历史。

- **首次创建许可与既有确认状态分离。** 只有启动读取得到数据文件 `ENOENT` 时，对象才持有 `initial_creation_permitted`。该许可在数据文件成功打开并进入读取、或原子写已经 rename 时消耗；单纯首次空快照、BUSY 或 rename 前 open/write/commit 失败不会消耗它。因此首次使用尚无任何数据文件时，后续 60 tick refresh 仍得到 OK 的空快照，transport 能在 refresh 后重试 pending resolve；其他 refresh 失败仍在该周期跳过 pending 写入。
- **确认后的文件消失不是首次使用。** 一旦上述许可已消耗，header-only 与含记录文件后来得到 `ENOENT` 时，refresh 和 resolve 都返回 `FAILED/READ`，保留最后确认快照且不创建文件。特别是空确认快照不再允许借 resolve 静默重建 header-only 文件，非空确认快照也不再退化为 `CONFLICT`。
- **所有 sidecar 入口共用同一检查。** create、refresh 和 resolve 在任何数据读取或写入之前打开 `<path>.lock` 并返回 `FAILED/OPEN` 拒绝异常 sidecar。POSIX 使用 `O_NOFOLLOW|O_CLOEXEC`、0600 创建模式和锁前 `fstat` 普通文件检查；Win32 使用 `_O_NOINHERIT` 和普通 CRT 创建模式，在 `_get_osfhandle` 得到的同一 OS handle 上要求 `FILE_TYPE_DISK`，并经 `GetFileInformationByHandleEx(FileAttributeTagInfo)` 拒绝目录、reparse point 和 device。Windows 分支目前只有源码级实现，没有 Windows 运行证据。
- **零身份不再进入 pending。** 全零 `key_id` 在认证接入点只产生一次显式 `FAILED/WRITE` 诊断，不设置 pending，也不会在后续 60 tick 周期重试 resolve。

新增回归先在 `a68d4bf8c02d7d77d9290a3eedd4e809f340d865` 的生产实现上观察到预期失败：首次空目录 refresh 不许可后续创建、header-only 删除后被重建、非空删除返回冲突、符号链接 sidecar 被接受、真实 RingClient 的首次 BUSY/write 故障无法恢复，以及零身份 120 tick 后失败计数大于 1。修复后普通 focused 结果为共享目录 26/26、transport 135/135、锁 5/5；完整 RED/GREEN 命令和后续矩阵记录于最终修复报告。


## 15. 终审修正：Win32 sidecar 必须在打开时拒绝 reparse point（2026-12-01）

本节是最终 review 剩余 finding 的独立修正，不改写前述设计历史。§14 的 Win32 CRT `_open`/`_get_osfhandle` 描述由本节取代。

- **根因**：CRT `_open` 可以跟随指向普通文件的符号链接。对跟随后的 target 再做 `FILE_TYPE_DISK` 与 reparse/device 属性检查，不能证明 sidecar 路径本身未经过 reparse point。
- **打开协议**：`shared_open_sidecar` 的 Win32 分支先以 `MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS)` 转换既有有界 UTF-8 路径，失败在任何数据 I/O 前映射为 `FAILED/OPEN`。再以 `CreateFileW` 使用 `OPEN_ALWAYS`、`GENERIC_READ|GENERIC_WRITE`、`FILE_SHARE_READ|FILE_SHARE_WRITE` 和 `FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT` 打开 reparse point 本身。
- **验证与所有权**：同一 HANDLE 必须满足 `GetFileType == FILE_TYPE_DISK` 和 `GetFileInformationByHandleEx(FileAttributeTagInfo)` 成功，且 DIRECTORY、REPARSE_POINT、DEVICE 属性均不存在。验证后 `_open_osfhandle` 使用 `_O_RDWR|_O_BINARY|_O_NOINHERIT` 转为 fd；转换失败用 `CloseHandle`，成功后 fd 拥有 HANDLE，既有 `_close` 是唯一关闭入口。`BreakKeyringLock` API 与非阻塞语义不变。
- **共同入口与 POSIX**：create/refresh 经 `shared_read_snapshot`、resolve 直接调用，仍只有这一个 sidecar helper。POSIX 的 `O_NOFOLLOW`、`O_CLOEXEC`、0600、`fstat` 普通文件检查和行为保持不变。
- **TDD 与编译证据**：新 `test_core_app_identity_shared_windows.cmake` 只抽取该 helper 的 Win32 分支，避免把数据文件 `_open` 误判为 sidecar；旧 HEAD 上得到预期 RED，修复后 GREEN。Zig 0.16.0 以 x86_64-windows-gnu、C11、`_WIN32`、testing macro 和全部警告视为错误编译真实 C 源成功，无 stub。合同注册为 `platform_contract`，CMake 找到 Zig 时同时执行实际编译。
- **实际回归**：普通 focused 7/7（20.79 秒）；ASan+UBSan/leak 6/6（52.25 秒，含两个真实场景），显式 fuzz 20,000 次 accepted=815；TSan 库级 3/3（6.05 秒，不运行真实 core_app/Lua）；普通命名/目标/兼容/网络/Win32 合同 10/10（235.30 秒）。完整普通构建通过，CTest 530 项中 526 项执行通过、0 失败、4 项既有条件 skip，421.78 秒。
- **剩余边界**：这些结果是源码、交叉编译和 Linux 运行证据，不是 Windows 原生运行验收。Windows reparse/symlink、多写者、真实 OS lock fault 和 TLS 场景仍须按跨平台矩阵执行；Windows CI 在独立 focused review 与获授权 push 后检查，不预写结果。

## 实现修正（2026-12-02）：数据文件打开不得阻塞

§7 要求运行期不等待锁、不引入无限等待，但数据文件原以阻塞 `O_RDONLY` 打开，并且是在持锁期间打开的。若数据路径被换成 FIFO，`open()` 会一直阻塞，其他实例长期得到 `BUSY`。POSIX 数据文件现以 `O_RDONLY | O_NONBLOCK | O_CLOEXEC` 打开，读取前 `fstat` 要求普通文件，否则返回 `FAILED/READ` 并保留上次快照。目录、FIFO、设备文件因此都在读取前被拒绝。Win32 分支未改。回归用例为 `shared_identity_fifo_data_path_fails_without_blocking`。

另外，§11.2 的真实场景中两个 core_app 实例是先后启动的；与运行中 server 并发的写者只有 `test_core_app_identity_shared_process` 这个 helper 进程。两个 core_app 进程同时运行并争锁的情况目前没有进程级测试，只有库级 fork 用例覆盖。
