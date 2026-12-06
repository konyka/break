# core_app 跨机器 TLS 身份偏好目录（第一期设计）

日期：2026-12-02

状态：三项关键设计决策已由用户全部确认；书面规格待审阅。本文件不表示功能已经实现或通过验证。

已确认的关键决策：

1. core_app 是目录服务完全受信的设备认证证明者和目录写者。
2. core_app 冷启动允许最多 5 秒的有界同步目录引导；进入运行期后目录网络操作全部非阻塞。
3. 第一期只交付 POSIX 强持久化目录服务端；Windows 以原生目录客户端连接 POSIX 服务为验收边界，不从当前 Win32 PAL 推导 rename 后持久性未知或断电持久性语义。

## 1. 背景

`--identity-directory-shared-file` 已让同一本地文件系统中的多个 core_app 实例协调不可变的“设备 `key_id` → 偏好槽”记录。它不提供跨机器协议、网络认证、服务恢复或远程缓存，也不表示连接所有权。

本目录第一期把同一偏好语义移到独立 TLS 服务中。设计重点是请求幂等、持久化判账、缓存不丢失已确认记录，以及目录故障时 core_app 的可预测降级。它不是连接租约或分布式状态交接项目。

现有基础与限制：

- `break_net` 有 TLS acceptor、envelope、SessionManager、相关 ID 和限额，但没有生产级主动 TCP 客户端。
- `CONNECTION_OPENED` 在 TLS 握手前产生；应用消息只会在握手成功后产生。不能把 `OPENED` 当作 mTLS 已完成。
- AUTH v2 配置是进程全局域。目录服务因此使用独立进程和 mTLS，不在目录连接上伪造设备 `key_id` 或安装另一套全局 AUTH。
- `break_http` 已有显式 CA、DNS/IP 验证和 TLS 1.2 下限的 OpenSSL 客户端模式，但其阻塞 HTTP 请求循环不能放进 CoreAppThread。
- `PlatformAtomicWriter` 在 POSIX 能区分未提交与 rename 后持久性未知；仅重新读取可见文件不能证明目录项已经持久化。
- 客户端双 World 预测和物理角色回滚是另一组依赖，不属于本项目的替代实现或隐式交付。

## 2. 目标与非目标

### 2.1 目标

1. 不同机器上的多个 core_app 实例可以通过一个目录服务登记和读取相同的不可变偏好。
2. 同一身份的并发首次登记采用 first-commit-wins；重复请求不创建重复记录，也不重复推进 revision。
3. 目录协议具有明确的版本、固定小端布局、容量、相关 ID、严格解码和快照身份。
4. 目录服务在提交前失败、rename 后持久性未知、进程崩溃、重启及损坏输入下保持一致判账。
5. core_app 运行期目录故障不关闭设备连接、不清空最后确认缓存，也不把未知结果当作登记成功。
6. 只有本地设备 AUTH v2 成功后，core_app 才能以该设备身份发起 RESOLVE。
7. 默认关闭远程模式，现有单实例文件、本地共享文件、设备 TLS + AUTH v2、World 和槽迁移行为保持兼容。
8. 以独立目录进程、至少两个 core_app 进程和真实 mTLS/设备 AUTH v2 场景验收，不以两个内存对象代替。

### 2.2 非目标

- 动态服务发现、多副本、选主、故障转移和跨地域部署。
- 活跃连接租约、全局槽独占、实例 fencing、强制单实例登录和连接所有权。
- 跨实例 World、物理、预测、输入队列、会话或 admission 状态交接。
- 历史身份回收、tombstone、偏好修改、自动过期和吊销联动。
- 多目录后端并行、自动代理、HTTP 服务或新增第三方网络框架。
- 客户端镜像 World/表现 World 接线、远端实体插值和物理角色预测。
- NFS/SMB 的锁与 rename 保证，或不配合写者造成的本地存储破坏防护。
- 备份回滚、灾难恢复或多台机器各自使用本地 sidecar 时的全局单写者保证。
- Windows 强持久化目录服务端及 rename 后故障语义。Windows 原生客户端证据不替代这部分。

## 3. 方案取舍

### 3.1 采用：单写者、mTLS、不可变偏好

一个独立目录进程串行处理登记，使用受控本地目录中的持久化文件。core_app 使用独立客户端证书连接；设备接入仍由 core_app 的 TLS + AUTH v2 保护。

优点是记录模型与现有本地共享目录一致，重试不需要分布式事务，运行期故障可使用只读缓存降级。限制是目录服务为单点，且写授权粒度是受信 core_app，而不是单个设备。

### 3.2 不在本期采用：目录通道 AUTH v2

当前 `break_session_set_auth` 为进程全局配置。让目录客户端与设备 acceptor 共存于同一 AUTH 域，会产生 CHALLENGE、密钥解析和 non-NEW 会话生命周期耦合；先改造每 manager 认证域仍不能省去主动 TLS 客户端。

目录服务因此不安装进程全局 AUTH，使用 mTLS 和显式 external-auth 来源。设备 AUTH v2 保持原合同。

### 3.3 不在本期采用：连接租约与完整所有权协调

现有 `net_slot_move` 只迁移本进程连接状态。要让租约具有实际意义，还需全局连接所有权、fencing、崩溃恢复和跨实例状态交接。把这些内容混入本项目会使偏好目录与分布式所有权无法分别验收。

### 3.4 不采用 QUIC 或 HTTP 作为基线

QUIC 默认关闭、要求特定 OpenSSL 版本，现有服务端绑定和相关 ID 能力不直接满足本协议。HTTP 会增加不必要的请求语义和长连接适配。本期使用现有 envelope 与固定二进制消息。

## 4. 组件与依赖边界

新增部件如下，名称遵循现有 C11/Google 风格：

1. `break_identity_directory_wire`
   - 纯协议编解码、规范记录、快照 hash 和消息定义。
   - 不依赖 socket、文件、World 或 SessionManager。
2. `break_identity_directory_client`
   - 单所有者线程的主动 TCP/TLS 客户端。
   - 负责连接代次、非阻塞握手、有界缓冲、请求关联、超时和重连。
   - 不直接访问 core_app 槽或 ECS。
3. `core_app_identity_directory_store`
   - POSIX 单写者持久化、严格文件格式、原子登记和恢复。
   - 不读取网络消息，不持有连接指针。
4. `core_app_identity_directory_server`
   - 独立服务逻辑：mTLS、external-auth、请求处理、限额、背压和诊断。
   - 通过独立可执行程序 `core_app_identity_directory` 启动。
5. `core_app_identity_remote`
   - core_app 侧缓存、overlay、待登记队列、刷新调度和 transport 适配。
   - 只由 CoreAppThread 调用，不创建后台线程。

为隔离消息域，为 envelope/reactor 增加可选 registry：

- 新 `_with_registry` 编解码入口和 CREATED 状态的 reactor registry 设置入口。
- 旧 API 继续委托默认 registry，旧字节和未知消息行为不变。
- 目录 reactor 与主动客户端使用只含四个目录消息的 registry。
- registry 为借用不可变对象，生命周期覆盖使用它的 reactor/client。

reactor 还增加独立于 AUTH 的传输连接代次：每次 accept 分配非零 `connection_epoch`，并把它附到 OPENED、MESSAGE、CLOSED 和事件通知。Session 条目保存该代次；目录服务使用带代次检查的 external-auth、业务准入及原子 send/close API。旧发送 API 和不关心代次的现有消费者保持兼容，目录路径不接受未指定代次的事件。

另增加返回成功/失败的单调时钟读取 API。旧 `time_microseconds()` 保持不变，新目录超时路径不得吞掉时钟失败。

## 5. 配置与兼容性

### 5.1 core_app

新增一组远程目录参数：

```text
--identity-directory-address IPV4_OR_IPV6
--identity-directory-port PORT
--identity-directory-ca PATH
--identity-directory-cert PATH
--identity-directory-key PATH
--identity-directory-server-name DNS_NAME
```

规则：

- 前五项与远程模式共同必需；`server-name` 可选。
- 端口为 1..65535。连接地址必须是数字 IP，不执行 DNS 解析。
- 设置 `server-name` 时使用它做 SNI 和 DNS 证书验证；未设置时验证连接 IP 的 IP SAN，不能用 CN 代替。
- 远程模式要求 `--network` 和逐设备 `--keyring-file`，不允许用共享 PSK 区分设备。
- 与 `--identity-directory-file`、`--identity-directory-shared-file` 互斥。
- 目录客户端证书和私钥有独立配置，不回退复用 core listener 的证书或私钥。
- 未配置远程模式时，不创建目录 socket、SSL_CTX、缓存或新增 trace，也不改变默认 registry。
- 冷启动目录引导总期限固定为 5000 ms，覆盖 TCP、TLS 和初始 FULL。运行期连接与单次请求期限均为 2000 ms，见第 10.2 节；所有期限都通过测试时钟验证，不提供无界等待。

### 5.2 独立目录程序

```text
core_app_identity_directory \
  --bind HOST:PORT \
  --tls-cert PATH \
  --tls-key PATH \
  --tls-client-ca PATH \
  --storage PATH \
  [--port-file PATH] \
  [--initialize]
```

- `verify_peer=1` 和 `tls-client-ca` 必需，无证书客户端在握手中失败。
- `--port-file` 在真正开始监听后写入，退出时删除，供受控测试使用。
- `--initialize` 只在数据文件和 `<storage>.lock` 都不存在时允许初始化；任一已存在都拒绝，不覆盖历史状态。
- 正常启动要求两个文件都存在且身份一致；sidecar 缺失不是自动初始化条件。
- 服务端强持久化模式只在 POSIX 注册为可运行能力。其他平台构建线协议和客户端，不以此宣称服务端持久化通过。

## 6. 线协议

### 6.1 消息与共同规则

| 消息 | ID | 方向 |
| --- | --- | --- |
| RESOLVE | `0x4010` | core_app → 目录 |
| RESOLVE_RESULT | `0x4011` | 目录 → core_app |
| SNAPSHOT | `0x4012` | core_app → 目录 |
| SNAPSHOT_RESULT | `0x4013` | 目录 → core_app |

四项均为协议 v1、`AUTHENTICATED` phase、`DUPLICATE_IDEMPOTENT`。这里的 idempotent 指会话消息准入；业务幂等仍由不可变目录记录保证。

共同规则：

- 所有整数显式 little-endian，不发送 C struct 内存布局或 padding。
- envelope correlation 必须非零；只匹配当前连接 generation 中的 outstanding 请求。
- 服务端 transport `connection_epoch` 与客户端 generation 是两个不同边界：前者防止 Snow key 复用误投，后者防止客户端旧响应误配。两者都不能由 correlation 替代。
- envelope sequence 在一条连接内保持现有严格顺序，重连后重建解析器和发送状态。
- 未定义状态、标志、记录数、槽号、key_id、revision、hash 或尾部字节均拒绝。
- 一个目录连接最多一个 outstanding 请求。收到第二个未完成请求时关闭连接；客户端重试使用相同业务参数和新 correlation。
- 服务只在收到首条有效目录消息后进行 mTLS external-auth，再让 SessionManager 应用该消息。握手失败或只有 `OPENED` 的连接不能进入认证状态。

状态值：

```text
OK = 0
UNCHANGED = 1
INVALID = 2
CAPACITY_FULL = 3
RETRY_LATER = 4
```

语义错误返回 `INVALID` 并关闭连接。`CAPACITY_FULL` 只用于新身份。存储恢复、暂时 I/O 故障和过载重试使用 `RETRY_LATER`；不得把未知提交结果编码为 `OK`。

### 6.2 RESOLVE

请求恰好 12 字节：

```text
key_id[8] || candidate_slot:u32
```

响应恰好 40 字节：

```text
status:u32 || preferred_slot:u32 || revision:u64 ||
key_id[8] || directory_epoch[16]
```

规则：

- 请求 key_id 不得全零，候选槽为 0..7。
- 已存在身份在任何容量状态下都返回 `OK` 和原偏好，不执行写入，revision 不变。
- 新身份在容量允许时原子登记并返回实际偏好；并发不同候选以首先持久化的记录为准。
- 新身份达到 1024 条时返回 `CAPACITY_FULL`，不写文件。
- 非 `OK` 响应的 `preferred_slot` 为 0，revision/epoch 取最后确认状态；客户端不得据此采用槽 0 作为偏好。
- 响应 revision 是生成响应时最后确认目录的 revision，不是该记录的独立 commit revision。

### 6.3 SNAPSHOT

请求恰好 64 字节：

```text
directory_epoch[16] || known_revision:u64 || known_hash[32] ||
flags:u32 || reserved_zero:u32
```

- `flags` 只允许 bit0 `FORCE_FULL`，其他位和 reserved 非零均拒绝。
- 初次引导使用全零 epoch、revision、hash 和 `FORCE_FULL`；这是唯一允许全零 epoch 的请求形式。
- 运行期请求携带最后完整 base 的三元组。存在未合并 overlay 时必须设置 `FORCE_FULL`。
- known revision 大于当前 revision、hash 不符或 epoch 不符时，服务返回 FULL 或暂时错误，绝不能返回 `UNCHANGED`。

响应头恰好 64 字节，后接零条或多条 12 字节记录：

```text
status:u32 || directory_epoch[16] || revision:u64 ||
record_count:u32 || snapshot_hash[32] ||
(record key_id[8] || preferred_slot:u32) * record_count
```

- FULL 使用 `OK`，记录严格按 8 字节无符号 key_id 字典序排序且唯一。
- FULL 必须满足 `revision == record_count`，范围为 0..1024。
- 最大响应为 `64 + 1024 * 12 = 12352` 字节；以静态断言证明小于全局 payload 上限。
- `UNCHANGED` 和错误响应不携带记录，`record_count` 为 0，revision/hash 表示最后确认目录；客户端不得把错误头当作空目录。
- 服务只有在请求仍匹配、客户端未强制 FULL，且 known epoch/revision/hash 与当前完整状态完全一致时才返回 `UNCHANGED`。

### 6.4 快照 hash

```text
SHA-256(
  "BRIDIR1" || directory_epoch[16] || LE64(revision) ||
  LE32(record_count) || canonical_wire_records
)
```

记录编码就是 SNAPSHOT 中的规范 12 字节记录。空目录也按上述输入计算非零 hash。hash 用于检测内容分支和误关联，不是 MAC；mTLS 才提供对端认证和传输完整性。

## 7. 客户端缓存不变量

客户端缓存只存内存，不从本地文件离线引导。它包含：

- 一个完整 base：epoch、revision、hash 和全部记录。
- 每个已确认 RESOLVE 的 overlay：key_id、preferred_slot、响应 revision 和 epoch。
- 当前请求 generation/correlation，以及待处理操作。

不变量：

1. 只有完整且验证通过的 FULL 能替换 base；RESOLVE 只能合并对应 key 的 overlay。
2. 响应必须匹配当前 generation、correlation、消息类型、版本、outstanding key 和请求形状。
3. 同一 epoch 的 FULL revision 不得小于 base revision。revision 相同则 hash 和规范记录必须一致。
4. revision 更大的 FULL 必须包含 base 的全部不可变记录且值一致。
5. 对 `overlay.revision <= full.revision` 的每项，FULL 必须存在相同 key/value，否则整份拒绝。
6. 接受 FULL 后只清除已被覆盖的 overlay；`overlay.revision > full.revision` 的项保留。
7. base 已含相同 key/value 的 RESOLVE 不制造冗余 overlay。新 overlay revision 大于 base revision 时，下一次 SNAPSHOT 必须 FORCE_FULL。
8. `UNCHANGED` 只在 base 完整、无未合并 overlay、请求未 FORCE_FULL，且返回三元组与 base 完全一致时接受。
9. epoch 改变、revision 回退、同 revision 不同 hash、覆盖校验失败、旧 generation 或旧 correlation 均不修改 base/overlay。
10. 错误、超时、容量满和断线不清除已有缓存。

运行中检测到 epoch 改变或不可调和的内容分支时，客户端进入明确的内容冲突降级状态，停止新目录请求并保留旧缓存，不自动接受新目录。运维重新初始化目录后需重启 core_app；冷启动没有旧缓存，会把经 mTLS 验证的初始 FULL 作为新的信任起点，因此运维必须确认重新初始化是有意操作。

## 8. POSIX 持久化与恢复

### 8.1 文件与初始化

数据文件使用独立规范文本格式：

```text
# core_app remote identity directory 1
epoch <32 lowercase hex>
revision <decimal>
sha256 <64 lowercase hex>
<16 lowercase hex key_id> <decimal slot>
...
```

约束：

- 精确头部和 LF、无额外字段、无截断、无非规范顺序；数据文件最大 32768 字节，超过即拒绝。
- epoch 为初始化时用加密随机源生成的 16 字节非零值。
- revision 等于记录数，hash 按第 6.4 节从记录重算并验证。
- 数据和 sidecar 使用 owner-only 权限，父目录属于受控本地服务账户信任域。
- 该格式与两个已有本地目录文件不兼容，不能互相覆盖。

sidecar `<storage>.lock` 含精确格式头部和同一 epoch。初始化顺序：

1. 验证两个目标均不存在，打开 no-follow、owner-only sidecar 并取得非阻塞排他锁。
2. 写入 sidecar 的 epoch，fsync sidecar 文件及父目录。
3. 以 revision 0 和空目录 hash 原子创建数据文件，完成全部持久化步骤。
4. 复核 sidecar、数据、锁 fd 与路径身份后才开放监听。

任一步失败都不开放服务。部分初始化遗留不能由普通启动自动删除或重建，需要显式运维处理。

### 8.2 正常启动与锁生命周期

正常启动要求 sidecar 和数据均存在：

- 在读取数据之前取得 sidecar 锁，校验 sidecar epoch、数据 epoch、规范记录和 hash。
- 第二个服务实例使用同一存储时必须因锁忙失败。
- 启动验证后以相同 epoch、revision、hash 和内容重新原子提交一次，并完成父目录 fsync，再开放监听。这样即使上次进程在 rename 后持久性未知时退出，也先重新确认当前可见状态，而不是仅重读就宣称 durable。
- 锁持有到 reactor 完全停止、SessionManager 和请求状态销毁之后。停止超时时保留服务对象、fd 和锁，不能提前释放。
- 每次提交前比较锁 fd 与 sidecar 路径身份；sidecar 被替换、删除或 epoch 不符时停止写入并报告冲突。

锁只协调同一受控本地目录中的配合进程。它不能约束不配合写者，也不是跨机器 fencing。运维恢复旧备份不在本期支持范围；尤其在所有 core_app 同时冷启动时，epoch 和 hash 不能证明一份同 epoch 的旧备份没有回滚。需要重新初始化时必须使用新 epoch，并重启全部 core_app。

### 8.3 新身份提交

1. 先查已确认记录；存在则直接返回，不检查容量、不写文件。
2. 没有 pending recovery 时，重读并严格验证当前数据与 `last_confirmed` 一致。
3. 在内存构造有序新快照，令新 revision 等于新记录数并计算 hash。
4. 原子写入完整新内容。
5. 只有完整持久化成功才替换 `last_confirmed` 并返回 `OK`。
6. rename 前失败保持原确认状态并返回 `RETRY_LATER`；后续重试重新执行完整协议。

### 8.4 rename 后持久性未知

服务保留 `last_confirmed` 和 `pending_commit` 两份状态：

- 原请求返回 `RETRY_LATER`，pending 新记录不得出现在成功 RESOLVE 或 SNAPSHOT 中。
- 暂停所有新身份写入；已确认记录仍可只读查询。
- 恢复时重新读取目标，只有内容与 pending 完全一致，才以相同 epoch、revision、hash 和内容重新原子提交。
- 只有这次完整持久化成功才将 pending 提升为 confirmed 并继续服务。
- 如果 rename 已成功报告后目标却是旧内容或第三种内容，按外部冲突/篡改处理，不能解释为未提交后盲目重写。
- 重复失败保持 recovery 状态；损坏和已确认文件消失不自动重建。

### 8.5 崩溃判账

- 提交前崩溃：记录可能不存在，客户端以相同身份和原候选重试。
- durable commit 后、响应前崩溃：重试读到已存在记录并返回原偏好，revision 不重复增加。
- rename 后结果未知时崩溃：下一次正常启动先严格读取并以相同内容重新完整持久化，再开放服务。
- fault injection 只能验证状态机，不宣称证明真实断电、硬件或文件系统故障下的持久性。

## 9. 目录服务端行为

### 9.1 TLS 与会话

- 独立进程不调用进程全局 `break_session_set_auth`，因此不会产生 AUTH CHALLENGE。
- `CONNECTION_OPENED` 只绑定 NEW 会话。
- 首条有效应用消息证明 TLS 握手已经完成；服务使用带 `MTLS` 来源的 external-auth 接口，不设置 AUTH v2 `key_id_valid`。
- 不伪造设备身份，不复用 core_app“认证后必有 AUTH key_id”的假设。
- 目录客户端证书由专用 CA 验证；无证书、错误 CA 或无效证书均 fail-closed。
- 目录客户端显式设置 TLS 1.2 最低版本。
- 服务端沿用 pinned Snowflake，不修改外部依赖；目录专用 cipher 配置只开放 TLS 1.2 的 `ECDHE+AESGCM` 与 TLS 1.3 默认套件。现有 `BreakNetTlsConfig` 可增加可选 cipher 字段，零值保持旧行为。低版本拒绝必须由真实握手测试证明，不能只凭 cipher 名称推断。
- 第一期验收直接由受信 CA 签发的叶子证书；不宣称在线 CRL/OCSP、热轮换或任意中间链部署已经覆盖。信任轮换通过受控重启完成。

### 9.2 传输连接代次与 key 复用防护

`connection_epoch` 是 reactor 本地元数据，不进入目录 payload，也不依赖 `break_session_set_auth` 或 AUTH server nonce：

- 每次 accept 在产生 OPENED 前分配一个非零 u64 epoch，在同一 reactor 生命周期内严格递增且不复用；溢出时拒绝继续 accept，不能回绕。销毁 reactor 后不存在仍可处理的旧事件，因此新 reactor 可重新计数。
- epoch 同时保存在 transport identity、每个 OPENED/MESSAGE/CLOSED 事件、事件通知和 Session 条目中。目录路径只接受非零且与 Session 一致的 epoch。
- external-auth 前必须比较事件 epoch、Session epoch 和当前 live transport identity。旧连接留下的延迟消息不能认证复用同一 key 的后继连接。
- 目录 reactor 固定使用 STEP 模式，事件校验、业务处理和存储提交在同一所有者线程串行执行，校验后的处理期间不会发生 Snow key 回收。每次业务处理前再次校验 epoch；不匹配按 `STALE` 丢弃，不得登记目录、改变快照、回复或关闭后继连接。
- 后继 OPENED 回收旧 Session 时使用旧条目保存的 epoch 判账，不依赖 AUTH nonce，也不能关闭新 epoch 的 transport。
- 响应使用 `send_if_epoch`；需要回复后关闭的语义错误使用 `send_and_close_if_epoch`。epoch 比较、enqueue 和可选 close 在同一个 identity 锁内完成，不匹配返回 `STALE`，不得发送或关闭当前新连接。
- CLOSED 只清理相同 epoch 的 Session 和 outstanding；旧 CLOSE 不得释放后继状态。
- 普通旧发送 API 保持不变。目录服务必须使用上述带代次入口，不能以普通 `send_correlated` 代替。

### 9.3 容量与背压

- 默认最多 64 个客户端连接；每次逻辑步最多处理 64 个事件。
- 启用全局和 per-IP accept 限额、TLS 空连接超时、每连接消息/字节限额和公平出站准入。
- 每连接消息基线为 32/s、burst 64，请求字节基线为 4096/s、burst 8192；测试覆盖边界而不是把这些值当成防恶意写者的安全证明。
- 每连接最多一个 outstanding；FORCE_FULL 成功响应后至少间隔 1 秒才允许下一次全量拉取，超出返回 `RETRY_LATER`。
- 出站满或连接已关闭时，不向客户端伪装成功。经 `connection_epoch` 校验后关闭对应连接，客户端在新 generation 上以新 correlation 幂等重试；不在旧 correlation 上生成另一份内容。
- durable commit 后响应发送失败不回滚记录，判账依赖重试读取已存在记录。
- adapter 报告任何事件 `queued=false` 都是服务显式故障：停止新写入和准入，关闭客户端并非零退出，不能让 CLOSE/REQUEST 静默丢失后永久等待。
- 快照最大约 12 KiB，一个 outstanding 和 64 个连接限制响应数量；Snow 内部缓冲另有现成上限，不把 outbound 队列的 256 项误写成全部网络字节的严格上限。
- 存储 fsync 在目录服务所有者线程同步执行，可能阻塞该服务的其他响应。core_app 运行期客户端保持非阻塞，但不因此承诺目录磁盘 I/O 延迟上限。

## 10. core_app 客户端与 transport 接线

### 10.1 冷启动

远程模式在 `net_start` 中按以下顺序执行：

1. 创建所需 World/Session 生命周期对象和远程客户端，但不创建 core acceptor、不绑定监听、不写 port file。
2. 以总期限 5000 ms 驱动目录 TCP、TLS、证书验证和初始 FULL。
3. 初始 FULL 通过全部规范、epoch、revision 和 hash 校验后，才安装设备 AUTH、创建并启动 core reactor。
4. 初始同步或后续 listener 启动失败时，`net_start` 返回失败并清理所有部分状态，不开放设备端口。
5. `stop_admission`、drain 和 destroy 支持只有目录客户端、没有 acceptor/reactor 的部分启动状态。

只有这段冷启动允许有界等待。CoreAppThread 进入正常 tick 后不再使用阻塞等待。

### 10.2 运行期状态机

客户端状态包括 `CONNECTING`、`TLS_HANDSHAKE`、`READY`、`BACKOFF` 和内容冲突/停止状态：

- socket、SSL、解析器和请求缓冲只由 CoreAppThread 使用。
- 数字 IP 使用 `X509_VERIFY_PARAM_set1_ip_asc`；DNS 名使用 SNI、主机验证和禁止部分通配符。
- 握手后要求 `SSL_get_verify_result == X509_V_OK`，加载客户端 cert/key 并验证匹配；加密私钥和交互口令不在本期支持。
- `SSL_write` 返回 WANT 时保留同一请求缓冲直到完成，不更换指针或提前释放。
- 每个连接、TLS 握手和请求都有 checked monotonic deadline。时钟读取失败取消当前尝试并保留缓存，初始同步不得转成成功。
- 运行期连接和单次请求期限均为 2000 ms；重连退避从 250 ms 指数增长到 5000 ms，加有界 jitter，测试注入时钟和随机源。
- 每 tick 使用零等待 poll，实际 socket/TLS 进度有界，不能因网络故障卡住模拟。
- 断线使当前 outstanding 保持未确认；重连后以相同业务参数重试，不复用旧连接解析状态。

### 10.3 请求队列与槽绑定

- 线上最多一个 outstanding；本地最多 8 个身份 RESOLVE 和 1 个 SNAPSHOT 待处理。
- 同 key 的待登记合并，保留第一次认证时的候选槽，不能在重试时换成当前新槽。
- 新身份 RESOLVE 优先于周期 SNAPSHOT；已有缓存偏好的身份无需重复网络登记。连续发送最多 8 个 RESOLVE 后必须先发送一个已到期的 SNAPSHOT，防止持续登记让刷新永久饥饿。
- 到期快照按 60 tick 调度，但完成时间受连接、超时和退避影响，不宣称固定实时周期。
- outstanding 保存 key_id、request id、连接 generation 和设备 session id 的副本，不借用可复用槽内指针。
- 已验证目录记录可以在原设备断开后合并到全局缓存；只有 key_id 和 session id 仍匹配时，才能清理该槽 pending 或触发迁移。
- 迁移仍通过 `net_slot_reusable` 和现有 `net_slot_move`，不能直接写目标槽。
- 目录不可用不绕过设备 TLS/AUTH，不改变设备认证结果。

### 10.4 终态与降级

- `CAPACITY_FULL` 只对该新身份形成 `capacity_terminal`，连接留在本地槽，不反复发起登记。
- 普通目录服务重启、快照刷新和退避不能清除该终态。显式运维重新初始化新 epoch 并重启 core_app 后才重新尝试。
- 已有身份在目录满时仍可 RESOLVE 和 SNAPSHOT。
- `RETRY_LATER`、BUSY、TIMEOUT 和断线是瞬态，使用有界退避。
- 内容冲突不是瞬态断线；客户端保留旧缓存并停止新目录请求，不自动清空或接受分叉。

## 11. 安全与隐私边界

### 11.1 完全受信写者

本项目采用用户已确认的“受信 core_app 证明者”模型：

- core_app 只能在本地设备 AUTH v2 成功后发送该设备的 RESOLVE。
- 目录专用 CA 证明调用者是受信 core_app，不证明它有权代表某个特定设备。
- 任一有效 core_app 客户端证书都可读取完整目录和登记任意非零 key_id。
- 被攻陷或配置错误的 core_app 可以永久投毒首次偏好、读取身份标识或耗尽 1024 条容量。mTLS 不能消除该风险。
- 部署必须使用专用 CA、严格控制发证和私钥、隔离目录端口，并通过受控重启轮换信任。该风险不能写成 per-device 授权。

### 11.2 与设备认证的关系

- key_id 只是 8 字节标识，不是 PSK。
- 目录协议不传输设备 PSK，目录服务不需要设备 keyring。
- 读取或伪造偏好本身不能绕过另一 core_app 的设备 TLS、CHALLENGE/AUTH v2 或 HMAC。
- 设备不能直接使用自己的 AUTH 凭据访问目录；目录只接受受信服务证书。

### 11.3 重放、相关和隐私

- TLS 保护传输；RESOLVE 的不可变 first-commit-wins 使安全重试幂等。
- correlation 不是认证字段，也不是持久去重或 fencing token。
- 快照 hash 不是签名；本地存储和运维主体仍属于信任边界。
- trace 不记录 key_id、PSK、私钥、证书文件内容、keyring 或环境变量值。
- 只记录结果、阶段、revision、计数和必要的脱敏地址。`saved/loaded/unchanged` 只描述确认状态。

## 12. 诊断与可观测性

core_app 新增远程目录专用事件和停止统计，至少区分：

- `bootstrap_started`、`synced`、`listener_deferred` 和启动失败阶段。
- `connecting`、`ready`、`degraded`、`recovered`、`reconnect`。
- `resolve_ok`、`snapshot_ok`、`unchanged`、`pending`。
- `timeout`、`stale_response_dropped`、`generation_dropped`。
- `capacity_terminal`、`content_conflict`。
- `tls_failed`、`protocol_failed`、`clock_failed`、`overloaded`。

目录服务另记录初始化、锁、读取、提交、recovery、响应发送和停止阶段。相同持续错误按状态变化限流，但计数不丢失。

诊断不得把“已入队”写成“对端已收到”，也不得把 rename 后未知写成 durable。

## 13. TDD 与验证

所有新行为先观察目标测试在旧实现上失败，再实现并恢复变异验证。测试接口只进入测试库，不出现在正式导出符号中。

### 13.1 协议与缓存

- 四种消息规范往返、精确字节、大小端 Golden 和最大快照。
- 截断、额外字节、非法标志/reserved/status、零 key、槽 8、重复/乱序记录、count 溢出和错误 hash。
- 默认 registry 字节与未知消息行为不变；目录 registry 只接受四个消息。
- base/overlay 的 FULL 与 RESOLVE 交错、并发新增、重复响应、延迟响应和重连模型测试。
- `known_revision > current` 不得 UNCHANGED；同 revision 不同 hash 不得覆盖。
- FULL 保留更新 overlay，只清除已覆盖项；任何失败保持旧缓存。
- 对解码和缓存准入建立 fuzz 与固定 corpus，比较参考模型并验证拒绝时输出不变。

### 13.2 持久化与服务端

- 显式初始化、正常重启、第二服务锁忙、sidecar 缺失/替换、数据删除/损坏。
- 已有身份满容量仍成功，1024/1025 边界，新增才推进 revision。
- rename 前失败、rename 后未知、相同内容重新持久化、第三种内容冲突。
- durable commit 后响应前杀死进程，重试不重复登记。
- 锁先于 reactor 停止释放、只重读即恢复、未知仍返回 OK 等变异必须判红。
- 只有 OPENED 后握手失败从未认证；无证书、错误 CA、低版本 TLS 均被拒绝。
- 确定性构造 A 的延迟事件后由 B 复用同一 Snow key：A 不能认证 B、写目录、让 B 收到 A 的响应或导致 B 被关闭；A/B 使用相同 correlation 也不能改变结论。旧 CLOSE 和后继 OPENED 的 Session 回收同样按 epoch 隔离。
- 删除 external-auth 前、业务提交前或 send/close 时的 epoch 检查，上述测试必须分别判红。
- 第二个 outstanding、事件队列丢弃、outbound 满、连续 FORCE_FULL 和慢读者均有确定结果。
- 停止超时不释放 sidecar 锁；各 pending 阶段 destroy 无泄漏和迟到回调。

### 13.3 core_app 接入

- 初始 FULL 延迟或失败时实际连接 core 端口失败，且无 port file。
- 初始 FULL 后 listener 启动失败能完整回滚。
- 运行期目录断开时设备连接、输入和本地模拟继续；恢复后缓存收敛。
- 两个 core_app 对同一身份使用不同候选并发登记，最终采用同一偏好。
- 偏好槽占用时不抢占，异步关闭完成后才迁移。
- 响应到达前设备断开并复用槽，旧响应不能清理新 session pending 或触发迁移。
- 容量终态在普通目录服务重启后不清零，大量 tick 不产生新登记请求。
- 默认关闭和两个本地目录模式的配置、trace、文件和真实网络场景全部回归。

### 13.4 真实跨机器与平台矩阵

- Fedora：独立目录服务、至少两个 core_app、真实目录 mTLS与设备 TLS + AUTH v2。
- Fedora 与 macOS：至少一个跨机器目录和核心服务场景，证书只存在于测试临时目录，不提交凭据。
- Windows：原生构建和目录客户端连接 POSIX 服务；记录实际执行步骤。不能连接时保留明确待执行计划，不写成通过。
- POSIX 强持久化故障矩阵只在支持该 PAL 语义的平台验收；Windows 不执行或声称 rename-after-unknown 等价语义。
- 不以 loopback、同进程对象、交叉编译或源码合同替代真实跨机器和原生运行证据。

### 13.5 交付门槛

- 新 focused 测试及相关既有网络、会话、transport、World 测试全部通过。
- 普通、ASan+UBSan、TSan 定向测试通过；真实 core_app/Lua 的既有 TSan 限制单独记录。
- 显式 sanitizer fuzz 运行、固定 corpus、命名/目标/默认关闭/发布符号合同通过。
- 全量构建和 CTest 通过，条件 skip 单独列出。
- 完成独立代码评审并修复阻断问题，`git diff --check` 通过。
- 按日期追加 `docs/Implementation_Status.md`、`docs/design/core_app_integration.md`、`docs/design/security_threat_model.md`、`docs/cross_engine/missing_capabilities.md` 和跨平台测试文档，不改写历史。
- 同步远端、处理冲突后直接提交并推送 `origin/master`，检查新提交的主 CI、Windows 和适用兼容工作流；不使用旧提交结果替代。

## 14. 完成定义与后续项目

第一期完成的准确含义是：多个跨机器 core_app 实例能通过一个 mTLS 单写者服务协调不可变偏好，cold start 先取得完整快照，运行故障按缓存降级，POSIX 提交与恢复判账经真实进程和故障测试验证，且默认路径无回归。

它不代表高可用目录、连接租约、全局所有权、历史回收或跨实例状态交接完成。

后续独立顺序建议：

1. 活跃连接租约、实例世代和 fencing，以及对应的 consumer 语义。
2. 服务发现、多副本和故障转移。
3. 历史身份回收和授权粒度收窄。
4. 客户端双 World 的聚合状态与 tick 映射，然后再评估物理角色预测。
5. Windows 强持久化服务端的 PAL 与原生故障矩阵。


## 15. 实现记录（2026-12-03）

本节仅为按日期追加的实现记录，不改写前述已批准设计，也不把设计目标自动扩展为其他引擎能力。实际交付以这里的文件、提交和验证边界为准。

### 15.1 Tasks 1–10 的实际提交、公开接口组与关键文件

1. **Task 1，显式消息 registry（`fac39c5f`）**：新增三个 `break_net_envelope_*_with_registry` 编解码入口及 CREATED-only `break_net_reactor_set_registry`；旧入口继续委托默认 registry。关键文件为 `engine/src/network/break_net_envelope.{h,c}`、`break_net_adapter.{h,c}` 和 `engine/tests/test_break_net_registry.c`。
2. **Task 2，连接代次、external auth 与原子发送（`9f2190f9`、`16e2986a`）**：`BreakNetEvent`/event info 追加 `connection_epoch`，新增 `BreakSessionAuthMethod`、`break_session_manager_bind_with_epoch`、`break_session_manager_auth_succeeded_external`、epoch 查询，以及 `break_net_reactor_{connection_matches_epoch,send_if_epoch,send_and_close_if_epoch}`；旧 CLOSE/延迟回调不能作用于后继 identity。关键文件为 `break_net_events.h`、`break_net_adapter.{h,c}`、`break_session.{h,c}`。
3. **Task 3，四消息线协议与 hash（`a2f22c2d`）**：公开 RESOLVE/RESULT、SNAPSHOT/RESULT 的类型、严格编解码、四消息 registry 和 `break_identity_directory_compute_hash`，固定 1024 条、16B epoch、32B hash、12B 记录和 12352B 最大快照。关键文件为 `engine/src/network/break_identity_directory_wire.{h,c}`、对应 wire 测试与 `fuzz_break_identity_directory_wire.c`。
4. **Task 4，POSIX 单写者存储（`0187c25d`、`20e0e274`）**：公开 Store config/outcome/result/stage、create/resolve/snapshot/recover/needs_recovery/destroy；实现 sidecar 锁、严格规范文本、原子提交、confirmed/pending 与恢复判账。关键文件为 `engine/apps/core_app/core_app_identity_directory_store.{h,c}`、`test_core_app_identity_directory_store.c` 和独立进程测试。
5. **Task 5，mTLS 服务与 standalone（`36feee6a`、`4932b14a`）**：公开 Server config/stats/create/start/step/request_stop/stats/destroy，`BreakNetTlsConfig` 末尾追加可选 `ciphers`；交付独立 `core_app_identity_directory`、直接叶子证书生成器和真实握手/背压测试。关键文件为 `core_app_identity_directory_server.{h,c}`、`core_app_identity_directory_main.c`、`test_core_app_identity_directory_server.c`、`make_identity_directory_certs.cmake`。后续 `49fe5488` 只修正独立 wire fuzz 参考模型对 INVALID 零 key 的一致性。
6. **Task 6，主动非阻塞客户端与 checked clock（`4636c1b0`、`d006a5f1`）**：公开 Client config/event/result/stats、bootstrap/step/send_resolve/send_snapshot/poll_event/stats/destroy，新增 `time_microseconds_checked` 而保留旧 clock API；连接 generation 内有界 correlation 不复用。关键文件为 `break_identity_directory_client.{h,c}`、`break_identity_directory_socket.h`、`break_identity_directory_socket_{posix,win32}.c`、`engine/src/platform/time.{h,c}`。
7. **Task 7，base+overlay 与 Remote 调度（`6285f213`、`95f6825a`）**：公开 Cache bootstrap/apply_resolve/apply_snapshot/make_snapshot_request/lookup/overlay_count，以及 Remote create/bootstrap/step/resolve/cancel/lookup/stats/destroy；修正当前 wrong-key 响应未完成操作的问题。关键文件为 `engine/src/network/break_identity_directory_cache.{h,c}`、`engine/apps/core_app/core_app_identity_remote.{h,c}` 及两者测试。
8. **Task 8，core_app 配置与生命周期（`a6364b09`、`657a1794`）**：`CoreAppNetTransportConfig` 末尾追加 address/CA/cert/key/server-name/port，六个 CLI 选项接入 bootstrap、运行期调度、迁移/cancel/session 和停止统计；运行期 TLS failure 采用兼容追加计数。关键文件为 `core_app_net_transport.{h,c}`、`engine/apps/core_app/main.c`、`test_core_app_net_transport.c`。
9. **Task 9，真实进程与独立缓存 fuzz（`2a9ffcc9`、`eaebd8ed`）**：不新增产品协议；交付 remote/recovery CTest、缓存参考模型 fuzz、existing-key 诊断和测试编译域 request journal，证明同 key+candidate 重试与容量重启零新增线上请求。关键文件为 `engine/tests/test_core_app_identity_directory_remote.py`、`fuzz_break_identity_directory_cache.c`、`test_core_app_net_client.c`。
10. **Task 10，合并、终审与矩阵**：`43339753` 合并当时 `origin/master`（`0a2bc632`）；`94f81ce1`、`4e2d346a`、`64a89a4b` 分别承载四项 Important 修复、并发基线等待和失败启动计数，`5fb60ef1` 修复 shutdown cleanup-failure UAF。Server config/stats 以尾部追加方式增加诊断 callback/user 与七阶段累计统计，关键文件为 server/main、client、transport 及真实场景测试。`f10a53b1` 仅扩展 `.github/workflows/ci.yml` 的 macOS 覆盖。本文追加前的最终产品+CI HEAD 是 `f10a53b1`；不预写本次文档提交 SHA。

### 15.2 已实现的不变量与兼容边界

- **default-off 配置**：未提供远程字段时不创建目录 socket、SSL_CTX、Remote/cache 或新增 trace，默认 registry 与既有本地目录/设备路径不变。任一远程字段出现即要求 address、1..65535 port、CA、client cert/key 完整，server-name 可选；要求 network 和逐设备 keyring，拒绝共享 PSK，并与两个本地目录选项互斥。
- **协议与 hash**：消息 ID 为 `0x4010`/`0x4011`/`0x4012`/`0x4013`，采用固定小端、严格长度/标志/排序/容量校验。快照身份为 `SHA-256("BRIDIR1" || directory_epoch || LE64(revision) || LE32(record_count) || canonical_records)`；revision 等于记录数，hash 是分支检测而非 MAC。
- **代次与原子发送**：客户端 generation+correlation 只匹配当前 outstanding 和请求形状；服务端 accept 分配非零 connection epoch，并贯穿 OPENED/MESSAGE/CLOSED、Session 和事件通知。external-auth、业务准入及发送前均核对 epoch，`send_if_epoch`/`send_and_close_if_epoch` 在同一 identity 锁内完成比较、enqueue 和可选 close，旧事件不得影响后继连接。
- **TLS 与信任**：独立服务不安装进程全局设备 AUTH，使用目录专用 CA 和直接签发叶子证书；信任及 cert/key 轮换经受控重启。服务端只开放 TLS 1.2 `ECDHE+AESGCM` 与 TLS 1.3 默认套件，客户端最低 TLS 1.2，并验证 CA 和 DNS/IP SAN。core_app 是完全受信写者：有效客户端证书可读取全目录和登记任意 key_id，被攻陷后可投毒首次偏好或耗尽容量，不能解释为逐设备授权。
- **POSIX confirmed/pending 与恢复**：提交前失败保持 last_confirmed；rename-after-unknown 返回 RETRY_LATER，pending 不进入成功 RESOLVE 或 SNAPSHOT，并暂停新身份写入。运行中后续有效 RESOLVE 在 owner 线程至多触发一次恢复，只有可见内容与 pending 逐字节相同才执行 identical-byte durable recommit；旧/第三方内容冲突且不覆盖。port-file 原子提交为 `RENAMED_DURABILITY_UNKNOWN` 时绝不报告 ready。锁保持到 reactor/session 停止，stop timeout 保留对象、fd、锁和 port file。
- **base+overlay**：只有完整验证的 FULL 替换 base，RESOLVE 只合并对应 key 的 overlay。同 epoch revision 不得回退，同 revision 必须 hash/记录相同；更高 revision FULL 必须保留全部不可变 base，并包含所有不高于其 revision 的 overlay key/value，否则整份拒绝。接受 FULL 只清已覆盖 overlay，较新项保留且下次 FORCE_FULL；base 已有同值不制造 overlay。UNCHANGED 要求完整 base、无未合并 overlay、未 FORCE_FULL 且三元组完全一致；旧代次、错误、超时、容量满和断线均保持缓存，epoch/内容冲突停止新请求并保留旧缓存。
- **8/8/1/1024 有界调度**：8 个本地槽，最多 8 个身份 RESOLVE/overlay 和 1 个 SNAPSHOT 待处理，线上一个 outstanding；连续 8 个 RESOLVE 后优先发送已到期 SNAPSHOT，目录容量为 1024。容量终态只作用于新身份，普通刷新和目录重启不清除，也不反复发 RESOLVE。
- **core 启动与生命周期**：5000 ms 有界 bootstrap 共享 TCP/TLS/初始 FULL 总预算，不继承运行期 2000 ms 期限；只有有效初始 FULL 后才安装设备 AUTH、创建 listener 并写 port file。启动失败回滚部分状态，运行期目录故障不关闭设备或停止本地模拟。迁移必须经 `net_slot_reusable` 和 `net_slot_move`，close/release 按 key+session 精确 cancel；旧响应不能完成新 session、清 pending 或触发迁移。
- **诊断与隐私**：Remote/client 和 standalone 累计连接、重连、TLS/protocol/clock、恢复、提交、发送和停止等真实结果；initialization、lock、read、commit、recovery、response_send、stop 相同持续结果按变化限流但计数不丢。日志只含结果、阶段、revision 和计数，不含 key_id、PSK、keyring、证书/私钥内容、环境值或配置路径。create/start 失败保留因果计数，cleanup failure 后最终输出不再读取已 free server。

### 15.3 最终证据与未关闭范围

remote/recovery/concurrent 的精确进程拓扑、initial/final slot、progress/revision/candidate/journal、first-commit-wins、pending 不发布、容量跨重启零重试和非网络离线 trace 断言见 `docs/design/core_app_integration.md` 同日记录。它们全部是 Fedora 本机独立进程 loopback，不是物理跨机器证据。

最终普通 focused **16/16（22.04 s）**；全量 **568 registered、564 executed passed、0 failed、0 unexpected Not Run、4 个具名条件 skip（452.15 s）**。ASan+UBSan+leak **13/13（42.27 s）**，wire/cache seed 97 各 20,000 次及精确计数见矩阵，无 sanitizer/leak 诊断；TSan focused **10/10（10.84 s）** 无诊断。六条既有 Lua tmpnam/mkstemp 链接警告保留。Fedora GCC 16/glibc 2.44 全进程 core_app/Lua TSan 仍在 Lua longjmp CHECK exit 66，不记 skip/PASS。

独立终审的四项 Important 和残余 shutdown UAF 均已处理，无开放 Critical/Important；deferred Minors 经最终 adjudication 均非阻断。这只是代码/测试证据。后续 macOS 和 Windows SSH 均在命令前以 255/connection-closed 失败，物理 Fedora↔macOS、macOS/Windows 原生及 Windows→POSIX 均 NOT RUN。`f10a53b1` 的 **29 targets、24 focused+3 real-process gates、两个 20,000-iteration fuzz** 已通过独立源码评审，但未推送，实际 CI run ID/结果 **PENDING**。

本次只关闭“跨机器单写者不可变偏好目录”的实现切片。服务发现、多副本/failover、活跃连接 lease/fencing、历史回收、跨实例 World/物理/session 交接、客户端物理预测和 Windows 强持久化服务端仍为开放项或非目标；物理跨机器验证尚未执行。


## 16. 加固实现记录（2026-12-04）

本节仅追加远程身份目录后续加固的实现与证据，不改写 §1–15 或既有历史收据。最终加固实现 HEAD 为 `3456084a51fbb6a154a7b706068c950a5155974a`。

### 16.1 提交和独立评审

1. `e9b1568f`：加固计划。
2. `8a3104af`：SNAPSHOT 响应 epoch/status 准入；`5b938a6c` 修复共享 FULL validator，覆盖直接 cache bootstrap。
3. `cbd82562`：TLS read 错误分类与显式 port guard。
4. `2eb12132`：NULL registry 回退及 CA、异步关闭、default-off、core 接线、cache fuzz 评审债务；`97025450` 增加 core `reclaim_pending` 直接观察与 CONTENT_CONFLICT 专用变异证据。
5. `f316a1e4`：独立 wire fuzz 参考模型的零 epoch 响应校验和五状态确定性覆盖。
6. `3456084a`：并发真实场景基线客户端顺序与有界自然收尾修正。

agent-622 的最终整分支评审结论为 **no Critical/Important，Ready to merge: Yes**。唯一非阻断 Minor 是 wire fuzz model 未对齐零 epoch 响应且随机覆盖不足；`f316a1e4` 已修复，原 reviewer 复审 ADDRESSED/clean。并发夹具修正也经独立评审 clean。

### 16.2 加固后的实际不变量

- 所有 SNAPSHOT 响应均要求非零 epoch；只有全零 epoch 的初始 SNAPSHOT 请求继续合法。空/非空 cache 的直接 bootstrap 与 apply_snapshot 共用 FULL validator，拒绝时完整 cache 不变。
- SNAPSHOT 状态只有 RETRY_LATER 可重试；INVALID/CAPACITY_FULL 映射为 cache 错误/冲突并进入 Remote content conflict，无 in-flight、无后续新 SNAPSHOT。core CAPACITY_FULL/CONTENT_CONFLICT 清 `reclaim_pending`，临时 OVERLOAD 保留 pending，watch 容量释放后重试。
- READY 的 `SSL_ERROR_SSL` 通过唯一 `directory_fail` 路径映射 TLS_FAILED，每个 generation 只计一次；干净 EOF 与其他 socket 错误不变，测试注入口不进入正式符号。
- NULL reactor/registry 选择回退默认 registry。wrong-server-CA 负例只换 CA，wrong-client-cert 负例只换客户端 cert/key，二者均无目录写入。异步关闭完成前 source/target 状态不迁移；default-off 的默认 registry、schema 与完整 trace 保持兼容。
- cache fuzz 保证非空 base 后新键 RESOLVE 和同键 changed-preference CONFLICT 覆盖；独立 wire fuzz reference 对五种状态的零 epoch 响应均拒绝，`zero_epoch_coverage=5`，非零 epoch 正控制仍接受。

**lone-port 证据更正**：基线 `parse_frames` 已通过 `parsed == 0` 拒绝单独 port 0，不存在旧 lone-port bug。局部显式 guard 只为可读性保留，新测试是既有行为 characterization；删除局部 guard 是等价 mutation，不是产品验收失败，未为制造 RED 改动通用 parser。

**并发验证历史**：第一轮最终 ASan focused 14/15，concurrent 因 C/D 启动竞态实际得到 D=0/C=1 而失败，后续 explicit fuzz/TSan 未启动。最终修正先等 C ready=0 再启动 D=1，并只对 concurrent 使用 40000 帧以保留自然最终 trace/shutdown；两个同时存活 core、A candidate 1/2、revision 3→4、唯一 durable A 和 winner/progress 断言全部不变。最终矩阵 supersede 当前状态中的中间 RED，但不擦除历史。

### 16.3 最终验证与未执行边界

普通 focused **16/16（36.64 s）**；全量 **568 registered、564 executed passed、0 failed、0 unexpected Not Run、462.16 s**，四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。ASan+UBSan+leak **15/15（64.01 s）**，TSan **10/10（9.43 s）**，最终无 sanitizer/leak 诊断。

wire 为 `seed=97 iterations=20000 accepted=10405 rejected=9595 zero_epoch_coverage=5`；cache 为 `seed=97 iterations=20000 valid_full=63243 valid_resolve=69871 post_base_resolve=20000 changed_preference=20000 truncation=3334 wrong_epoch=6667 wrong_revision=3333 wrong_hash=3333 missing_record=3333 overlays_reduced=69871`。既有 Lua tmpnam/mkstemp 警告与 Fedora 全进程 core_app/Lua TSan exit-66 限制分别保留，不记 skip/PASS。

两台物理主机当前不可用，未继续 SSH retry loop；物理 Fedora↔macOS、macOS 原生 focused、Windows 原生客户端和 Windows→POSIX mTLS 均 NOT RUN，不构成 waiver/PASS。推送前此 hardening HEAD 的实际 CI **PENDING 且无 run ID**；后续收据只能追加新的实际结果。本次不扩展到服务发现、replicas、leases/fencing、历史 reclamation、跨实例状态 handoff、客户端物理预测或 Windows durable server。

## 17. 实现修正（2026-12-06）

- **bootstrap 重试节流**：`break_identity_directory_client.c` 的 bootstrap 循环在连接失败后原先立即重试，直到 `DIRECTORY_BOOTSTRAP_TIMEOUT_MS` 截止都在空转（对关闭端口每秒数万次 connect）。现在每次失败后 `time_sleep_us(DIRECTORY_BOOTSTRAP_RETRY_US)`（20 ms），结果仍为 `CONNECT_FAILED`、截止时间不变。回归 `client_bootstrap_against_a_closed_port_paces_its_retries` 用真实时钟连接 127.0.0.1:9，要求 `stats.connections` 在 1..1000；假时钟会让循环本身变慢而掩盖空转，所以这里不用。修复前和去掉 sleep 的变异都判红。
- **OpenSSL 错误队列隔离**：OpenSSL 错误队列按线程共享。同一线程上其他 TLS 连接（例如游戏 reactor 遇到端口扫描导致的握手失败）留下的条目，会让目录连接下一次空闲 `SSL_read` 从 `SSL_get_error` 得到 `SSL_ERROR_SSL` 而不是 `WANT_READ`，进而被计为 TLS 失败并断线重连。现在 `SSL_connect`、`SSL_read`、`SSL_write` 前都调用 `ERR_clear_error()`。回归 `client_ignores_a_foreign_openssl_error_queue_entry` 在 READY 后注入一个外来错误，要求 `step` 仍 OK、`tls_failures`/`reconnects` 不变；删除 `SSL_read` 前的清除即判红。
- **测试证书有效期**：目录测试证书原为 `-days 1`，复用的构建树在一天后全部 TLS 用例失败（CMake 只按时间戳判断，不会重新生成）。现为 30 天，并在每次构建时以 `CHECK_ONLY` 运行 `make_identity_directory_certs.cmake`：三个 pem 任一在 48 小时内过期就重新生成。全新构建（CI）不受影响。
