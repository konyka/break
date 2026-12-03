# Stage 5 威胁模型与安全契约

## 1. 目的、范围与状态语义

本文是 Stage 5（online update / crash reporting / security，roadmap `docs/design/roadmap_2026-10-22.md:109-126`）的威胁模型与安全契约**设计文档**，是 `docs/design/runtime_security.md` §3.3（`:60-62`）与 §10（`:249-258`）的 Stage 5 扩展，不是实现报告。它正式化四件事：客户端信任边界、服务端权威范围、更新信任链、以及崩溃数据/传输/重放/反篡改的契约范围声明。

状态词沿用 `runtime_security.md:11-16` 的严格口径：

- **当前已有**：源码和现有测试可以直接证明的行为；不等于正式产品集成。
- **focused/test-only**：源码存在且有专项测试，但仅由测试 target 编译或链接。
- **设计目标**：本文建议的接口、边界或验收标准，尚未实现。
- **未实现/风险**：明确不在当前交付范围，不能由本文推断为已有能力。

Phase A 的实施计划是 `docs/superpowers/plans/2026-10-24-stage5-security-foundations.md`；本文只立契约与模型，各库（`break_crypto`/`break_update`/写侧 PAL）的交付状态以 `docs/Implementation_Status.md` 与该计划台账为准——在本文首次提交时它们全部是**设计目标**；Phase A 收口（Task 5）时它们已交付为正式可选 target，本文 §4/§9/§12 已按收口状态更新；Phase B 收口时 §4/§9/§10/§12 已按 update client 交付同步；Phase C 收口（Task 4）时 §6 脱敏契约获得 crash 通路的客户端执行点（`break_crash`），§9/§10/§12 已同步；Phase D 收口（Task 5）时 §5 传输认证与 §7 重放/限速获得交付执行点（TLS 模式、CHALLENGE/AUTH-v2、admission 限速，`docs/design/transport_security.md`），§8 Snowflake 未钉版风险由 configure 期 pin 门关闭，§5/§7/§8/§9/§10/§11/§12 已同步。Stage 5 的执行顺序依据是 roadmap Execution Order 第 7 条（`roadmap_2026-10-22.md:146-155`）。

## 2. 客户端信任边界

**核心契约：客户端永非权威（client is NEVER authoritative）。** 客户端上报的一切——位置、伤害、库存、经济行为、匹配结果、版本号、崩溃上下文——都是不可信输入。任何安全决策不得以客户端自报状态为依据。

现有事实锚点（**当前已有/focused**，均不是认证机制）：

- fragment checksum 是 FNV-1a 完整性检查，只能发现传输损坏/错误重复，不能证明来源、抗篡改或保密（`runtime_security.md:115-119`；字段定义 `engine/src/network/break_replication_fragment.h:20-26`）；
- Session 不是 player authentication backend；默认 AUTH/PING registry 允许协议测试流转，不等于身份认证（`runtime_security.md:131`；Session ownership 见 `docs/design/session_protocol.md:21-37`）；
- Snowflake 源码树中 `snow_auth` 的 keyed-FNV-1a 同样是**非密码学**构造，Stage 5 **不复用**它做任何认证（计划 Global Constraints，`2026-10-24-stage5-security-foundations.md:13`）；
- VFS 的 16 mounts / 4096 entries / 128 MiB 单文件上限是资源防护，不是恶意 package 的真实性证明（`runtime_security.md:255`；`engine/src/asset/vfs.h:5-12`）。

**反篡改成本模型（anti-tamper raises attack cost only）。** 客户端侧完整性自检、调试器探测、混淆等手段的全部语义是**提高攻击成本**，永远不构成信任依据：拥有本地代码执行能力的攻击者最终可以绕过任何客户端检查。因此：

- 反篡改信号最多作为服务端风控/封禁决策的一个**输入特征**，从不能放行特权操作；
- 服务端不得因客户端"自称未被篡改"而放宽任何校验；
- 本阶段**不实现**任何反篡改代码（属子项目 5，见 §10）；本文只交付该成本模型的语义地位声明。

## 3. 服务端权威（设计目标枚举 + 参考引擎）

**2026-10-30 起库内有参考引擎 `break_authority`**（`docs/design/server_authority.md`）：意图进、服务端账本裁定、固定枚举裁决出；线上只有“买什么/买几个”和“打谁”，没有余额、价格、伤害或结果字段；会话身份来自认证传输而不是载荷；溢出、重放、间隔、限速都有检查，随机 10 万条意图的账本不变量测试通过。它不是应用服务器：仍然没有服务端产品、网络前端、持久化、权威模拟，匹配仍只是设计目标。以下枚举保持原样：本仓库不含服务端产品；以下为**设计目标**级枚举，用于钉住"权威在服务端"的边界，供后续 Phase 与服务器侧计划引用：

- **economy（经济）**：货币余额、交易、兑换比率只由服务端记账；客户端只能提交意图（intent），服务端按规则校验、限速、落账后下发结果；
- **inventory（库存）**：物品增减、装备、消耗以服务端台账为准；客户端展示的是服务端快照的只读视图；
- **damage（伤害/战斗结算）**：命中与伤害数值由服务端（或服务端指定的权威模拟）裁定；客户端至多做预测渲染，命中自报一律不采信；
- **matchmaking（匹配）**：匹配分、房间分配、段位变化由服务端计算；客户端不得自选对手池或自报战绩。

统一原则：客户端发送的是**请求/意图**，服务端返回的是**裁定/快照**；客户端预测只可影响表现层，不得提前落账。以上全部是**设计目标/未实现**——当前仓库没有服务端、没有权威模拟、没有结算代码。

## 4. 更新信任链（Phase A 离线验证 + Phase B 客户端离线机制当前已有）

信任链的形状与界限钉死如下，验收对应 roadmap acceptance 行；其**离线验证侧当前已有**（Phase A Tasks 2-4 交付为正式可选 target，证据见本节末与 §12），**客户端离线机制（分块下载/字节级续传/A-B activation/rollback/channel 策略经 compatible()）亦当前已有**（Phase B Tasks 1-4，`docs/design/update_client.md`）；真实传输接线、灰度客户端逻辑、服务端与签名后的在线流程仍**未实现**（§10）：

```text
离线 Ed25519 签名密钥（signing key 永不离开离线环境；客户端与构建产物只携带公钥）
        │  签名
        ▼
canonical manifest（break-manifest-v1 文本规范：UTF-8 ASCII 子集、LF、键序固定、
        │  chunk 行按名逐字节排序、签名覆盖 signature 行之前的全部字节；
        │  有界：总 ≤1 MiB、≤65536 chunk 条目、名单 ≤128B、字段值 ≤64B）
        ▼
content-addressed chunk store（文件名 = 内容 SHA-256 hex；写入经 tmp+fsync+rename
        原子提交；每次读出前重新哈希校验 verify-on-read；单 chunk ≤128 MiB）
```

契约要点：

- **客户端只验签（client verifies only）**：签名动作只发生在离线 tooling；客户端代码路径上不存在签名能力；
- **release 无未签名路径**：roadmap 验收行 "No default remote debug or unsigned update path in release configuration"（`roadmap_2026-10-22.md:126`）——验签失败、manifest 结构异常、哈希不匹配一律 fail-closed，不存在"跳过校验"的 release 配置；
- **密码学原语只用维护中的平台/库实现**：系统 OpenSSL 3 libcrypto EVP（SHA-256 / HMAC-SHA256 / Ed25519 verify / CSPRNG），roadmap 验收行 "Cryptographic tests use maintained platform/library primitives; no home-grown authentication"（`roadmap_2026-10-22.md:123`）；禁止自造 hash/MAC/签名，`snow_auth` keyed-FNV-1a 与 fragment FNV-1a 均不复用（§2）；
- **版本与兼容性**：manifest 的 `version`/`min-version` 三元组与产品身份 `BREAK_VERSION_MAJOR/MINOR/PATCH`（当前 0.1.0，`engine/src/core/break_version.h`，CMake 注入 `BREAK_BUILD_ID` 短哈希、回退 `"unknown"`，`engine/CMakeLists.txt:409-423,531`）比较；兼容策略 = platform 相等 AND channel 相等 AND 当前版本 ≥ min-version；
- **解析失败无 oracle**：verify API 对任何校验失败只返回 false；parse API 失败只返回 NULL + 内部原因枚举，不向攻击者控制的输入泄漏细节化解析错误（文档化决策，见计划 Global Constraints）；
- **OpenSSL OOM 路径不可被本仓库测试钩子拦截**：文档化声明，不声称该路径的注入覆盖。
- **本地 state 与槽内标记为解析校验、非认证（Phase B 记录）**：update client 的 `state` 文件与槽内 `update-version` 标记只受 canonical 解析校验与跨字段不变量保护，**无 MAC/签名**；对 update root 有本地写权限的攻击者可重写它们（翻转 current、压低 min-rollback 地板、伪造 confirmed=yes）并被接受。这不扩大既有边界：**本地写盘权限已等价完全篡改**（可直接整体替换槽内容，known-good 论证同样失效）——签名保护的是传输与来源，不是本地盘。记录的纵深防御观察（非边界关闭）：树删除 `upc_remove_tree_at` 的顶层 `opendir` 跟随符号链接（条目侧 lstat 不跟随），若 `slots/<slot>/files` 被换为符号链接则删除会穿透到链接目标；后续加固方向为顶层 lstat + nofollow。详见 `docs/design/update_client.md` §3/§10。

**当前已有（Phase A Tasks 1-4 交付）**：产品版本/构建身份（`break_version_string()` 返回 `"0.1.0[+buildid]"`，静态存储、永非 NULL；`engine/src/core/break_version.h/.c`，测试 `engine/tests/test_break_version.c` 7/7）；`break_crypto`（`engine/src/crypto/break_crypto.h/.c`，SHA-256/HMAC-SHA256/Ed25519 verify/CSPRNG 全走 OpenSSL EVP，测试 20/20）；`break_update`（`engine/src/update/break_update.h/.c`，canonical manifest parse/verify + CAS chunk store，测试 19/19）；原子写 PAL（`engine/src/platform/platform_fs.h/.c` 的 `PlatformAtomicWriter`（fsync file → rename → fsync dir）+ `platform_mkdir`/`platform_file_size`，测试 10/10）。四者均为正式 target/引擎 TU，由契约 ctest 钉住不泄入 `engine`/`engine_demo`/`dxx_break`/`editor`（§12）。

**当前已有（Phase B Tasks 1-4 交付，2026-10-24，branch `sdd/stage5-update-client`，提交范围 `bb4a1a2e..HEAD`）**：update client 状态机 + A/B 槽（canonical state 文件 ≤64 KiB、write-ahead 持久化、fail-closed 解析）+ 分块下载器（chunk 粒度、`.part` 字节级续传、CAS 去重、流式 SHA-256 全量校验后入库）+ stage/activate/confirm/unstage/rollback 管线（**签名与策略先于一切传输**——VERIFY/POLICY 失败零 fetch 调用零磁盘写零状态变，三层钉死；min-rollback 地板 + staged 互斥 + unstage 语义），测试 `engine/tests/test_break_update_client.c` 43/43 三树绿。全部经调用方 `BreakUpdateFetchFn` 回调注入传输——**无任何 socket/HTTP/TLS/curl 代码**（grep 门核验）。签名后真实在线流程、灰度客户端逻辑、服务端仍**未实现**（§10）。契约文档 `docs/design/update_client.md`（含 A/B 槽窗口与崩溃代价的诚实边界）。

## 5. 传输认证与密钥/会话生命周期（Phase D 交付为库接缝）

属 Stage 5 子项目 4。**Phase D（2026-10-24，branch `sdd/stage5-transport-security`，Tasks 1-4）起交付为库级接缝（当前已有，loopback 证据）**，契约全文见 `docs/design/transport_security.md`：

- **TLS 传输模式（当前已有）**：`break_net` adapter 服务端 TLS 接受模式（`BreakNetTlsConfig` + `break_net_reactor_set_tls`）——TLS 为强制前置，handshake 失败 fail-closed 关闭；`verify_peer` 支持 mTLS；`snow` TLS 能力经钉版 Snowflake（`d5d4a928`，configure 期 fail-closed pin 门）采用，OpenSSL-stub 构建在 CRYPTO=ON 时 configure 期 FATAL 拒绝。限制如实记录：无 TLS shutdown API（close_notify 与 TCP FIN 不可区分）、无会话恢复（transport_security.md §8）。
- **CHALLENGE/AUTH-v2 会话认证（当前已有，CRYPTO=ON 门控）**：16B 新鲜 server_nonce + 56B AUTH v2（`key_id || client_nonce || HMAC-SHA256(psk,"BRKAUTH2"||server_nonce||client_nonce)`），认证原语只经 `break_crypto_hmac_sha256`/`break_crypto_random`（§4 密码学纪律延伸，零自造）；全部失败路径 fail-closed 进 CLOSING；CRYPTO=OFF 树该面缺席（无 plaintext AUTH-v2 旁路）。
- **密钥生命周期（仅接缝当前已有）**：`BreakNetAuthKeyFn` 回调按 8B key_id 解析 PSK——provisioning/存储/轮换/吊销全部留在 app 侧回调内；引擎不持有密钥材料。**每设备 provisioning tooling、轮换/吊销编排未交付**（§10），在其落地前认证接缝不是可部署的凭证体系。2026-11-28 起已有逐设备密钥环 `break_keyring` 与按 key_id 关闭会话的入口，剩余边界见 §10 第 3 条。
- **会话生命周期（当前已有）**：认证会话绑定 connection 生命周期（不可跨重连恢复）+ 可选 `max_age` 过期（单调时钟、有界扫描）+ 出站单调序号。
- **声明不变**：fragment/envelope 完整性检查仍不是安全边界（§2）；认证握手只证明 PSK 持有，不证明客户端未被篡改（§2 成本模型）；**不存在"安全部署"声明**——无服务端产品、自签 fixture 仅供测试、生产 PKI 要求见 transport_security.md §7。
- **一次性设备在线注册（2026-11-29，当前已有）**：core_app 可在强制 TLS 上接受 16 字节随机注册码并返回新 key_id/PSK。每次猜中一个有效码的概率约为 `codes / 2^128`；库不设置可被单个来源耗尽的全局尝试上限，而在 core_app 启用注册时强制使用 reactor per-IP 滑窗，默认 60 次/IP/分钟（可用 `--enroll-per-ip-per-minute` 调整），拒绝发生在连接对象分配之前。成功 key 在成功回复入队前经 O_APPEND 单次 write 与 fsync/_commit 持久化，core_app 与 `break_keygen` 在 Windows 另共用 `_get_osfhandle` + `LockFileEx` 独占锁，写入前同时检查内存和当前磁盘容量。`FAILED_ROLLED_BACK` 包括 open/load/capacity/collision 等尚未写入的安全失败，以及写入后 truncate 与第二次 sync 均成功的已验证恢复；此时才删除内存 key、保持 code 未用并允许重试。恢复结果不确定时客户端仍被拒绝，但 code 与 issued key 保持 redeemed，后续注册被禁用，必须运维检查/修复后重启，不能谎称三方不变或允许同 code 再发。cancel 先确认 issued key 存在，rollback 失败同样进入不确定状态。单次 append+fsync 只缩小崩溃窗口，不是完整崩溃原子事务。已用码只在进程内保留，重启不会记住它们，运维必须在重启前从 codes 文件删除已用码；keyring 文件中的已签发 key 在重启后仍可认证。该机制不证明硬件、不建立新的证书信任根，也不提供跨进程共享的已用码状态。
- **World 预测槽公开设备 key_id（2026-11-30，当前已有）**：`core_app` 同时启用 `--world-replication` 与 `--prediction` 时，每个占用的预测槽实体在组件 10 中携带该连接认证所用的 AUTH v2 `key_id`，并随 World full/delta 发给所有已认证连接。`key_id` 不是密钥：它只用于选择 PSK，AUTH v2 用 HMAC 证明持有对应 PSK，只知道 `key_id` 无法认证。公开它暴露的是「哪台已登记设备在线、占用哪个槽」，这正是该功能的目的（让各连接互相识别）。组合模式下已认证对端可见彼此的设备 `key_id`；需要匿名性的部署不应同时启用这两个选项，目前也没有隐藏 `key_id` 的选项。World 包只发给已认证且已收到 welcome 的连接，未认证连接看不到。`--psk-env` 模式下所有设备共享 `key_id` `coreapp1`，组件 10 不区分设备，也不泄露设备信息；逐设备 `key_id` 只在 `--keyring-file` 模式下出现。

## 6. 崩溃数据隐私与脱敏契约（Phase C 起具客户端执行点）

属子项目 3。**脱敏契约先于上传实现存在；Phase C（2026-10-24，branch `sdd/stage5-crash-reporting`）起本契约在 crash 通路上有客户端执行点（当前已有，`break_crash`）**：① 捕获侧 privacy-by-omission——cmdline/env/用户名/peer 地址从不进入记录，栈窗口经 argv/env zone_lo 钳制（第 3 条的捕获侧执行点；`docs/design/crash_reporting.md` §1-2）；② 上传前纯函数 redact pass——模块名 basename（'/' 与 '\\' 双分隔符，幂等）、空 basename 占位符、context-blob 直通（第 1/3 条的上传侧执行点；blob 直通以 **app 预脱敏义务**为前提，crash_reporting.md §7）；③ 有界本地 spool 与恢复/重试/丢弃语义（第 5 条执行点，crash_reporting.md §4-5）。服务端符号化/聚类与真实上传传输仍**未实现**（§10）。契约条款（设计义务；crash 通路的客户端执行点如上）：

1. **路径脱敏**：导出的任何文件路径只保留仓库相对/规范化形式；宿主机绝对路径、用户家目录片段一律移除或替换为占位符；
2. **peer 脱敏**：IP 地址、端口、连接 identity、会话标识不原文落盘/上报；需要关联时用不可逆截断哈希；
3. **用户数据脱敏**：命令行参数、环境变量、Lua/脚本 payload、聊天/昵称等用户生成内容默认不收集；确需记录时走白名单字段；
4. **密钥/令牌零记录**：secrets、tokens、完整网络 payload 永不写入诊断产物（沿用 profiler 元数据 redaction 设计目标，`runtime_security.md:171`；泄漏风险已登记 `runtime_security.md:256`）；
5. **本地 spool 同样有界**：spool 目录大小、文件数、单文件尺寸全部有上限；恢复语义（重启后重传/丢弃）已由 Phase C 定义并交付（`crash_reporting.md` §4-5：inbox→pending 恢复 at-least-once、attempts ≤5 失败后丢弃、retention 16/16/16）；
6. 上传实现存在之前，任何诊断导出（含 profiler Chrome trace/provenance sidecar）即适用第 1-4 条。

## 7. 重放保护与限速（Phase D 交付握手级重放论证 + 准入限速执行点）

属子项目 5。**Phase D（2026-10-24）起两项获执行点（当前已有）**，其余仍是模型声明：

- **重放保护（握手级已交付并有论证；一般消息级仍未交付）**：认证握手满足 nonce 新鲜性论证——每连接 128-bit CSPRNG `server_nonce` + 客户端 `client_nonce` 双双进入 HMAC tag，跨连接逐字节重放必败（测试钉住），同连接由 REJECT 重复策略 + 严格递增入站 sequence + 一次性 AUTH 迁移闭合；出站方向每连接单调 `outbound_sequence`（1 起、饱和不回绕）。**边界如实记录**：post-auth 应用消息无独立 replay window（仅有每连接顺序性），重连后入站序号随 identity 复用归零——反重放保证范围 = 认证握手 + 每连接排序，不延伸到跨重连的应用消息（transport_security.md §3）。`runtime_security.md:254` 要求的滑动 replay window（跨重连、应用消息级）仍**未实现**。
- **限速（admission 级已交付执行点；消息/字节级仍未交付）**：Snowflake admission hook 上的全局 token bucket + 每 IP 滑窗（表 1024 项；窗口内已无接入记录的 IP 槽位会被新 IP 复用，只有满表且各 IP 窗口内仍有接入时才 fail-closed 拒新 IP，2026-11-28），拒绝先于任何连接对象分配，`_Atomic uint64_t` 拒绝计数经 `break_net_reactor_admission_denied` 可导出（observable-overload 总则的执行点）；admit 后建链失败不退还 token（保守方向，已记录）。每连接的消息速率与字节速率已于 2026-10-30 在 `break_session` 接入（`break_session_manager_set_message_rate`，默认关闭，超限消息丢弃并计入 `stats.rate_limited`，连接保持；见 `transport_security.md`）。按身份（跨连接）的限速已于 2026-11-28 交付并接入 `break_session`（`break_identity_rate` 固定容量、满表拒新身份不驱逐活跃身份；会话保存 AUTH v2 的 `key_id`，`break_session_manager_set_identity_rate` 默认关闭）。注意内置 CHALLENGE 助手默认使用全零 `key_id`（可经 `break_session_manager_set_client_key_id` 设为逐设备的 key_id，2026-11-28），逐设备密钥下发前所有客户端共享一个身份。并发 assembly 已有上限：复制分片的 `BreakReplicationReassemblyPool` 每连接最多 `stream_capacity`（≤64）条并发 stream，payload 与元数据各有 1..16 MiB 预算，超限拒绝新数据而不影响已有 stream，空闲 stream 按计划淘汰，连接关闭时销毁（2026-11-23/24，`break_replication_session`）。

## 8. 依赖与供应链风险记录

- **Snowflake 已钉版（Phase D Task 1 关闭本项风险）**：`break_net` 依赖的 Snowflake 源码树经 `SNOWFLAKE_SOURCE_DIR` 路径引用接入，自 2026-10-24 起由 configure 期 fail-closed pin 门钉在 `d5d4a9287d81468506a3f1962dead16f72a3b5c1`（`engine/CMakeLists.txt:295-383`：`git rev-parse HEAD` 不等即 `FATAL_ERROR` 并给出 pinned/found/update-procedure；非 git 树同样 FATAL）——且 Snowflake **已入** `engine/external/locked_dependencies.json`（snowflake 条目，verify 字段描述同一 pin 门，含 CRYPTO=ON 时对 OpenSSL wrapper 的双重断言）。移动 pin 要求同提交更新三处（CMakeLists/locked_dependencies/`docs/design/snowflake_c11_adapter.md`）；pin 移动曾两次按该程序执行（`7d40d19c→4f1d99b3→d5d4a928`，台账在案）；此后又多次移动，当前 pin 以 `docs/design/snowflake_c11_adapter.md` 为准（2026-11-30 为 `c72c6285`）。钉的是 commit 身份而非 worktree 洁净度（记录在案的固有限制）；
- **OpenSSL（新增唯一外部依赖）**：系统 OpenSSL 3 libcrypto（EVP），维护中的原语来源；已落地为 `BREAK_ENABLE_CRYPTO` 选项（默认 ON）+ `find_package(OpenSSL REQUIRED)` fail-closed 查找——ON 且缺失即 `FATAL_ERROR`，OFF 则 `break_crypto`/`break_update` 两 target 缺席（`engine/CMakeLists.txt:44,313-339`，镜像 `BREAK_ENABLE_SNOWFLAKE` 惯例）；本 lane 实测系统库 3.5.9（`pkg-config --modversion openssl`）；系统库版本漂移风险由 locked_dependencies 流程后续登记；
- **构建身份**：`BREAK_BUILD_ID` 注入 `git rev-parse --short=12 HEAD`，非 git 检出（如 clean-room 导出）回退 `"unknown"`（`engine/CMakeLists.txt:409-423`）——回退路径下产物不可追溯 commit，发布流程须以 git 检出构建为准。注意：该值在 CMake **configure 时刻**捕获，之后新提交上的增量重建**不刷新**它——stale until reconfigure（`engine/src/core/break_version.h` 头注释同述）；

## 9. 本文交付物与状态小结

| 项 | 状态 |
| --- | --- |
| 客户端信任边界 / 反篡改成本模型语义 | 本文交付（契约声明） |
| 服务端权威枚举 | 设计目标；**参考引擎已交付**（`break_authority`，2026-10-30，库 + 测试，未接线任何服务端） |
| 客户端反篡改 | 成本模型语义；**信号库已交付**（`break_integrity`，2026-10-30：文件哈希、调试器、模块白名单；只报告、不决策，Linux 为主，未接入任何可执行文件） |
| 更新信任链离线验证侧（签名 manifest 格式 + CAS chunk store + 密码学原语 + 原子写 PAL） | **当前已有**（Phase A Tasks 2-4） |
| 更新客户端离线机制（分块下载/字节级续传/A-B activation/rollback/channel 策略） | **当前已有**（Phase B Tasks 1-4；真实传输/灰度客户端逻辑/服务端未实现） |
| 版本/构建身份 `break_version` 0.1.0+buildid | **当前已有**（`engine/src/core/break_version.h/.c`，测试 `engine/tests/test_break_version.c`） |
| 传输认证 / 密钥与会话生命周期 | **当前已有（库接缝，Phase D）**：TLS 模式 + CHALLENGE/AUTH-v2 + key_id 解析回调 + max_age；provisioning tooling/轮换编排未实现。**2026-11-28 更新**：逐设备密钥环库 `break_keyring`（文件加载、全有或全无的差异重载、吊销回调）、`break_session_manager_close_key_id`（吊销时关闭该 key_id 的已认证会话）、`break_keygen --max-keys N`（1..4096）已交付，单进程内可按文件重载轮换与吊销；设备注册协议、密钥托管/HSM、跨进程/分布式吊销、Windows 文件权限保证仍未实现 |
| 一次性设备在线注册 | **当前已有（2026-11-29）**：TLS ENROLL + 128-bit 随机码 + core_app 单次 append 持久化 + 默认 60 次/IP/分钟接入限速；已验证回滚的失败不消费 code，状态未知则保留签发并禁用后续注册。已用码不跨重启持久化，运维须清理 codes 文件；硬件证明、跨进程已用码状态仍未实现 |
| 崩溃数据脱敏契约 | 本文交付（契约）；**crash 通路客户端执行点当前已有**（Phase C `break_crash`：捕获侧 privacy-by-omission + 上传前 redact pass + 有界 spool/恢复语义）；服务端符号化与真实上传传输未实现 |
| 重放/限速 | **握手级重放论证 + admission 限速执行点当前已有**（Phase D）；消息/字节级限速已在 break_session 接入（2026-10-30，默认关闭，`break_session_manager_set_message_rate`，见 transport_security.md）；应用消息级 replay window 已有库（`break_replay_window`），按决策不接入当前流式传输（触发条件：引入乱序或可丢包传输） |

## 10. 明确 NOT delivered 清单

以下各项**明确不在本阶段交付**，不得由本文任何设计目标推断为已有能力：

1. Stage 5 子项目 2 的**在线半侧**（**2026-10-30 起库内有 HTTP/TLS/range 传输 `break_http`、参考服务端 `break_update_server` 和端到端测试，见 `update_transport.md`；仍无生产更新服务，没有任何随发布二进制链接 `break_http`，Windows/macOS 未实现**）：真实传输接线（HTTP/TLS/range 映射）、灰度（gray rollout）客户端逻辑、服务端与签名后的在线流程——客户端离线机制（chunked download、byte-level resume、A/B activation、rollback、channel policy 经 `compatible()`）已由 Phase B 交付（`docs/design/update_client.md`），但传输只经调用方 `BreakUpdateFetchFn` 回调注入，仓库内无任何 socket/HTTP/TLS/curl 代码；
2. Stage 5 子项目 3 的**服务端半侧与真实传输**（**2026-10-30 起库内有参考实现：ELF 符号化与帧指针展开、签名聚类与回归统计、`break_crash_upload_http`、参考收集服务 `break_crash_server`、运维工具和端到端测试，见 `crash_symbolization.md`；仍无生产服务（无上传者认证、无按客户端限速、不保存记录、无保留策略），没有任何发布二进制链接上传适配器，Windows/macOS 未实现，展开不用 DWARF CFI**）：生产级 crash 符号化服务、端点配置与上传者认证、GPU/RHI/网络/输入摘要捕获（app 经 context-blob 接缝的后续集成）、minidump/PE 格式、Windows SEH/VEH（`_WIN32` 为编译期 stub）——客户端半侧（capture/local spool/redaction 实现/upload seam/符号化契约）已由 Phase C 交付（`docs/design/crash_reporting.md`）；
3. Stage 5 子项目 4 的**凭证体系半侧**：per-device key provisioning tooling、轮换/吊销编排、密钥托管——TLS 模式、CHALLENGE/AUTH-v2、key_id 解析接缝、max_age 已由 Phase D 交付（`docs/design/transport_security.md`），但在 app 侧 provisioning 落地前认证接缝不可投入真实凭证部署。**2026-11-28 更新**：逐设备签发与按文件重载的轮换/吊销已有库级实现（`break_keyring`、`break_session_manager_close_key_id`、`break_keygen --max-keys`，见 `transport_security.md` §4）；仍未交付的是设备注册协议（设备文件仍需手工拷到设备上）、密钥托管/HSM、跨进程或分布式吊销（每个进程读自己的密钥环文件，吊销在该进程重载后才生效）、Windows 上的文件权限保证（`break_keygen` 的权限、符号链接与 `flock` 检查仅 POSIX）；仍无服务端产品接入该密钥环；

  **2026-11-29 状态纠正**：一次性设备注册协议与 core_app 的 keyring 消费、持久化已交付（§5 新增条目），不再属于本项未交付范围；密钥托管/HSM、跨进程或分布式吊销、Windows 权限保证和生产级服务部署仍未交付。
4. Stage 5 子项目 5 的**剩余半侧**：server authority 的**产品化**（参考引擎 `break_authority` 与 client 信号库 `break_integrity` 已于 2026-10-30 交付，见 `server_authority.md`、`client_integrity.md`；仍无服务端产品、网络前端、持久化、权威模拟、匹配，两个库都没有接入任何可执行文件；integrity 在 Windows/macOS 上未实现）；应用消息级 replay window 按 2026-10-30 决策不接入当前流式传输（跨连接重放已被绑定 `server_nonce` 的 AUTH v2 阻断，连接内由严格递增序号拒绝，开 TLS 时记录层自带防重放；`break_replay_window` 留给将来的数据报或逐消息 AEAD 通道，见 `transport_security.md`），这是有意的边界而非缺口；消息/字节级限速已在 `break_session` 按连接接入（默认关闭），按身份的跨连接限速已接入（默认关闭，需逐设备密钥才有意义）；
7. 任何服务端实现与 remote debug 通道（roadmap `:126`：release 无默认 remote debug 路径）；
8. **运维用环境开关 `BREAK_RHI_FAIL_VULKAN` 仍在发布产物中**：它与 `BREAK_RHI_BACKEND`/`BREAK_RHI_NO_FALLBACK` 同属回滚 runbook 记录的运行时开关（强制走 OpenGL 降级路径），只能由本地环境设置，不构成远程入口。发布产物中的 `*_for_test` 测试钩子已于 2026-10-28 全部移出（`test_release_config_contract` 白名单为空）；
9. **update client 本地 state 与槽内 `update-version` 标记的认证（MAC/签名）未交付**——它们只受 canonical 解析校验与跨字段不变量保护，**是解析校验、非认证**（§4 契约要点末节）；对 update root 的本地写权限已等价完全篡改，故这不构成新边界，但任何"本地状态可信"的推断都不成立。

## 11. 未决风险

- Snowflake pin 钉 commit 身份而非 worktree 洁净度（§8；pin 门本身已关闭"未钉版"风险，此为其固有限制记录）；
- OpenSSL 系统库版本漂移：EVP 行为由宿主机库决定，尚未入 `locked_dependencies.json`；
- OpenSSL OOM 路径不可注入测试：内存耗尽下的 EVP 失败路径无覆盖率声明（文档化，不假称覆盖）；
- 密钥管理未定义：离线签名密钥与 AUTH PSK 的生成、保管、轮换、吊销流程未交付（Phase D 交付的是 key_id→PSK 解析接缝），在其落地前签名体系与 AUTH 认证均不可投入真实发布；
- Phase D 已知限制按文档记录在案（transport_security.md §8：无 TLS shutdown/ZERO_RETURN 区分、无会话恢复、零 key_id helper 约定（2026-11-28 起可设定）、token 不退还、满 1024 表拒绝新 IP（2026-11-28 起空闲槽位可复用）、进程级 auth 域；PSK 擦除经 volatile 写入，不会被优化掉（2026-11-28 核对）；clock_gettime 失败已改为 fail-closed，到期检查读不到时钟或会话没有认证时间时关闭会话（2026-11-28））；
- 本文所有"设计目标"条目均无实现证据；交付状态唯一事实来源是 `docs/Implementation_Status.md` 与各阶段台账（focused/test-only 不等于正式集成，`docs/Implementation_Status.md:215,223` 口径）。

## 12. 证据索引

- `docs/design/roadmap_2026-10-22.md:109-126`：Stage 5 范围与验收行（`:123` 无自造密码学；`:126` release 无未签名/remote debug 路径）；`:146-155` Execution Order 第 7 条。
- `docs/design/runtime_security.md:11-16`：状态词定义；`:60-62`（§3.3）与 `:249-258`（§10）：本文的扩展基点；`:115-131` fragment/Session 非认证事实；`:171` profiler 脱敏设计目标；`:182` observable-overload 总则；`:254-256` Stage 5 待定义项与泄漏风险。
- `docs/superpowers/plans/2026-10-24-stage5-security-foundations.md`：Phase A 计划；Global Constraints（`:13` snow_auth 不复用；`:15` OpenSSL fail-closed；`:16-17` 界限与无 oracle；`:21` 诚实范围）与 Tasks 2-4 接口（`:70-178`）。
- `engine/src/update/break_update_client.h/.c`、`engine/tests/test_break_update_client.c`：update client 状态机 + 分块下载/字节级续传 + stage/activate/unstage/rollback 管线（**当前已有**，Phase B；43/43 三树绿；契约 nm 钉住 libbreak_update.a 恰 28 个导出 = 15 manifest/store + 13 client）；`docs/design/update_client.md`：状态机/盘上布局/续传/write-ahead/回滚策略/传输接缝契约与 A/B 槽窗口、崩溃代价、解析校验非认证的诚实边界。
- `docs/superpowers/plans/2026-10-24-stage5-update-client.md`：Phase B 计划；台账 `.superpowers/sdd/2026-10-24-stage5-update-client/progress.md`。
- `engine/src/crash/break_crash.h/.c`、`engine/tests/test_break_crash.c`、`engine/tests/test_break_crash_target_contract.cmake`：async-signal-safe crash capture + canonical 记录 + 有界 spool + 纯函数 redact + 上传 seam（**当前已有**，Phase C；36/36 三树绿；契约 nm 钉住 libbreak_crash.a 恰 36 个导出；engine/engine_demo/dxx_break/editor 禁链）；`docs/design/crash_reporting.md`：捕获清单/privacy-by-omission 表/handler 白名单/inbox→pending 恢复序列/retention+backoff/上传接缝契约/符号化契约与 NOT-delivered 清单（§6 契约的客户端执行点）。
- `docs/superpowers/plans/2026-10-24-stage5-crash-reporting.md`：Phase C 计划；台账 `.superpowers/sdd/2026-10-24-stage5-crash-reporting/progress.md`。
- `docs/design/transport_security.md`、`engine/src/network/break_net_adapter.{h,c}`、`engine/src/network/break_session.{h,c}`、`engine/src/network/break_net_message_registry.{h,c}`、`engine/tests/test_break_net_tls.c`（10）、`engine/tests/test_break_net_adapter.c`（38）、`engine/tests/test_break_session.c`（34）：TLS 传输模式 + CHALLENGE/AUTH-v2 + 出站单调序号 + admission 限速（**当前已有**，Phase D；三树全绿、连跑零 sanitizer 报告、全套件 203=202+1skip；libbreak_net.a nm 恰 63 导出）；`docs/design/snowflake_c11_adapter.md`：pin 政策。
- `docs/superpowers/plans/2026-10-24-stage5-transport-security.md`：Phase D 计划；台账 `.superpowers/sdd/2026-10-24-stage5-transport-security/progress.md`。
- `engine/src/core/break_version.h`、`engine/src/core/break_version.c`：版本/构建身份接口与实现（**当前已有**）。
- `engine/tests/test_break_version.c`、`engine/CMakeLists.txt:409-423,435,531,3910-3915`：构建身份注入（git 短哈希 / `"unknown"` 回退，configure 时刻捕获、增量重建不刷新）、`engine` target 编入与测试注册证据。
- `engine/CMakeLists.txt:44,313-339`：`BREAK_ENABLE_CRYPTO` 选项（默认 ON）与 `break_crypto`/`break_update` 正式可选 target 块（`find_package(OpenSSL REQUIRED)` fail-closed；OFF ⇒ 两 target 缺席；契约脚本按首 `endif()` 抽取该块，块内禁嵌套 if）。
- `engine/src/crypto/break_crypto.h/.c`、`engine/tests/test_break_crypto.c`、`engine/tests/test_break_crypto_target_contract.cmake`：break_crypto 接口、20/20 测试与契约（**当前已有（本 Phase）**；nm 钉住恰 8 个 `break_crypto_*` 导出、零 OpenSSL 重导出；engine/engine_demo/dxx_break/editor 禁链）。
- `engine/src/update/break_update.h/.c`、`engine/tests/test_break_update.c`、`engine/tests/test_break_update_target_contract.cmake`：签名 manifest + CAS store、19/19 测试与契约（**当前已有**（Phase A）；该部分恰 15 个导出——Phase B 起归档合计 28 = 15 manifest/store + 13 client；unsigned-path 钉用真实测试公钥——OpenSSL 零公钥接受的消息相关性见库头注释块）。
- `engine/src/platform/platform_fs.h/.c`（`PlatformAtomicWriter`/`platform_mkdir`/`platform_file_size`，编入 `engine` target `engine/CMakeLists.txt:446`）、`engine/tests/test_platform_fs_write.c`：原子写 PAL，10/10 测试（**当前已有（本 Phase）**；fsync file → rename → fsync dir；Win32 分支 compile-only）。
- `engine/CMakeLists.txt:293-311,388-407`：Snowflake 路径引用 fail-closed 与 `break_net` 正式可选 target 证据（后者独立于 `ENGINE_BUILD_TESTS`，仅门控 `BREAK_ENABLE_SNOWFLAKE`）。
- `engine/external/locked_dependencies.json`：锁定依赖清单；Snowflake 自 Phase D Task 1 起在其中（当时 pin `d5d4a928`，当前 pin 见 `docs/design/snowflake_c11_adapter.md`）。
- `engine/src/network/break_replication_fragment.h:20-26`：FNV-1a checksum 字段（完整性检查，非认证）。
- `engine/src/asset/vfs.h:5-12`：VFS 资源上限（16 mounts / 4096 entries / 128 MiB）。
- `docs/design/session_protocol.md:21-37`：Session LogicThread ownership 与队列语义。
- `docs/Implementation_Status.md:200,220,222,230`：房屋口径锚点——fuzz 未构建写 `Not Run`（`:200`/`:220`）、focused/test-only 不等于正式集成（`:222` "因果边界"/`:230` "正式集成边界"；`:230` 另含已修正的 `break_net` 门控表述）。


## 13. 共享身份目录的本地信任边界（2026-12-01）

本节记录 `--identity-directory-shared-file` 的实际安全边界，不把文件锁、严格解析或原子 rename 解释为认证机制。

- **`key_id` 不是 PSK。** 共享文件中的 16 位 hex 只是 AUTH v2 用于选择设备密钥的 8 字节标识；对应 PSK 仍只由 keyring/认证路径持有。读取、公开或伪造一条 `key_id → preferred_slot` 记录不会给出 PSK，也不能绕过 TLS、CHALLENGE/AUTH v2 或 HMAC 校验。共享目录必须配逐设备 keyring，不允许用共享 PSK 冒充不同设备。
- **sidecar 与数据文件只处于本地协作写者信任域。** `.lock` 在 POSIX 上以 0600 owner-only 模式创建并使用 no-follow/普通文件检查（Win32 只做 no-follow 与 `FILE_TYPE_DISK`/reparse/device 检查，ACL 继承父目录，不是 owner-only），数据文件在 POSIX 上以非阻塞方式打开并要求普通文件，并以非阻塞 OS 锁和原子写协调遵守协议的本地进程；数据文件没有 MAC 或签名，文件锁本身也不是身份认证。能修改这些本地文件或目录的主体可以注入偏好、损坏内容、删除记录或长期持锁，造成错误槽偏好、冲突、拒绝同步或拒绝服务；这些影响不被描述成不可信网络输入，也不能直接推导出 AUTH 绕过。部署必须用本地账户和目录权限限制该信任域。
- **记录不是连接租约或占用证明。** 文件只保存长期偏好，不证明设备仍在线，不表示某实例拥有该槽，也不提供 fencing token、实例世代、跨实例连接所有权或全局槽独占。不同身份可以共享偏好，不同实例的总连接数可以超过 8；目标槽是否可迁移仍由各实例本地 `net_slot_reusable` 决定。
- **没有跨机器保证。** 当前证据只覆盖本地共享文件系统上的协作实例。网络文件系统的锁、rename、缓存一致性和故障语义未验收；跨机器 TLS 目录服务、服务发现、租约、重连防护和跨实例 World/物理/会话状态交接仍是独立项目。历史身份只新增不回收，达到 1024 条会 OVERLOAD，这不是吊销或连接清理机制。
- **诊断不携带凭据。** `identity_directory_shared` 与 stop-time stats 只写结果、阶段、操作和计数，不写 key_id、PSK、keyring 内容或环境变量值。持续错误限流不改变实际 API 计数。
- **Windows 证据限制。** 当前 Windows 分支证据是共享实现与源码级合同；Linux 上通过的真实进程、fault 和状态机测试不能替代 Windows 运行。Windows 多写者+rename、驱动级 `LockFileEx`/`UnlockFileEx` 故障及两个真实 TLS 服务端实例均未执行，不得写成通过；具体补验方法见 `docs/testing/cross_platform_matrix.md` 2026-12-01 计划。


### 13.1 终审 sidecar 实现补正（2026-12-01）

§13 的 no-follow/普通文件声明确认为以下实际检查，而不是仅凭 sidecar 路径推断：create、refresh、resolve 都经同一 `shared_open_sidecar`，且在任何数据读取或写入及锁获取之前完成验证。POSIX 以 `O_NOFOLLOW|O_CLOEXEC` 和 0600 创建，随后 `fstat` 要求普通文件；Win32 以 `_O_NOINHERIT` 打开，在 `_get_osfhandle` 的同一 handle 上要求 `FILE_TYPE_DISK`，并以 `GetFileInformationByHandleEx(FileAttributeTagInfo)` 拒绝目录、reparse point 和 device。POSIX 符号链接和目录 sidecar 的 create/refresh/resolve 均实测 `FAILED/OPEN`，数据文件和符号链接目标字节不变。Win32 分支没有 Windows 运行验证，本节不把 Linux 证据扩展为 Windows 安全验收。


### 13.2 Win32 sidecar open-time no-follow 补正（2026-12-01）

§13.1 所述 Win32 CRT `_open` 后经 `_get_osfhandle` 检查属性的实现由本节取代。已确认 CRT `_open` 可跟随指向普通 target 的符号链接，因此即使 post-open 得到 `FILE_TYPE_DISK` 且 target 没有 reparse/device 属性，也不能证明 sidecar 本身不是 reparse point。

现实现把 no-follow 决策前移到打开时：严格 UTF-8→UTF-16 转换后，`CreateFileW` 使用 `FILE_FLAG_OPEN_REPARSE_POINT`，随后才在同一 HANDLE 上检查 disk 类型与 `FileAttributeTagInfo`，拒绝目录、reparse point 和 device。验证后的 HANDLE 经 `_open_osfhandle` 转交 CRT fd 所有权，再使用同一非阻塞锁协议；失败路径不进入数据读写。POSIX no-follow/普通文件语义不变。

这只加强本地协作写者信任域内的 sidecar 完整性检查，不把文件锁、严格解析或原子 rename 变成认证机制，也不改变 §13 的本地写权限、拒绝服务和无跨机器保证边界。新源码合同及 Zig/MinGW 实际源编译已通过；Windows 原生 reparse/symlink、多写者、驱动级锁故障与真实 TLS 仍未运行，不能宣称这些 Windows 攻击路径已获运行时验收。


### 13.3 远程目录服务诊断的隐私边界（2026-12-03）

独立目录服务的 initialization、lock、read、commit、recovery、response_send、stop 诊断只携带阶段、结果、revision 和累计计数；同阶段相同持续结果只在变化时打印，计数不因限流丢失。standalone 的最终计数与事件均不写 key_id、PSK/凭据、证书或私钥内容，也不写 storage、CA、cert/key、port-file 等配置路径。回调在 owner 调用线程同步执行，不创建日志线程。

正式 CLI 没有为这波修复增加故障开关；测试继续复用既有编译域注入。正式二进制的 release/symbol 合同及 CLI 对既有测试选项的拒绝已在本机复验。上述隐私结论来自事件内容断言与 standalone 日志扫描，不构成外部平台或 CI 安全验收。


### 13.4 远程单写者目录的信任与密码学边界（2026-12-03）

远程目录实现沿用并落实远程目录设计 §11 的受信写者模型，不改变设备认证语义：

- **独立 mTLS 单写者服务。** `core_app_identity_directory` 是独立进程，以目录专用 CA 验证受信 core_app 客户端证书，测试及第一期部署模型均为 CA 直接签发叶子证书。服务与目录客户端均不调用进程全局 `break_session_set_auth`，不生成设备 AUTH CHALLENGE，也不伪造 AUTH v2 `key_id`；core 的设备 TLS+AUTH v2 仍在自己的 listener 上按原合同执行。证书、私钥、CA 信任的轮换通过受控重启完成，不宣称热轮换、在线 CRL/OCSP 或任意中间链已交付。
- **TLS 版本与身份验证。** 服务端目录专用配置只开放 TLS 1.2 的 `ECDHE+AESGCM` 和 TLS 1.3 默认套件；客户端显式设置 TLS 1.2 最低版本，加载独立 client cert/key 并检查匹配。客户端始终验证 CA；设置 server-name 时使用 SNI 和 DNS 验证，否则对数字连接地址执行 IP SAN 验证，不以 CN 代替。无证书、错误 CA、低版本或身份验证失败均 fail-closed，`CONNECTION_OPENED` 本身不等于 mTLS 已认证。
- **完全受信 core_app 写者风险仍在。** 专用 CA 证明调用者是受信 core_app，不证明其有权代表某个特定设备。任一有效目录客户端证书都可读取完整目录并登记任意非零 key_id；被攻陷或配置错误的 core_app 可以永久投毒首次偏好、读取身份标识或耗尽 1024 条容量。mTLS、不可变记录和 first-commit-wins 都不能消除此风险，部署必须隔离目录端口、限制发证和私钥访问。
- **hash、epoch 与原子发送不是授权。** 快照 SHA-256 只检测内容分支和误关联，不是 MAC/签名；correlation 不是认证、持久去重或 fencing token。客户端 generation/correlation 与服务端 transport connection epoch 分别阻止旧响应和 Snow key 复用；服务端在 external-auth、业务处理及 `send_if_epoch`/`send_and_close_if_epoch` 前校验 epoch，比较、enqueue 与可选 close 在同一 identity 锁内完成，旧事件不得写目录、回复或关闭后继连接。
- **存储与恢复的信任域。** POSIX sidecar 锁和原子写只协调受控本地目录中的配合进程，不能约束不配合写者，也不是跨机器 fencing。last_confirmed 与 pending 分离，rename 后持久性未知绝不作为 OK/ready；只有可见内容与 pending 逐字节一致时才允许相同内容的 durable recommit，旧内容或第三种内容按冲突处理。故障注入证明状态机和服务接线，不证明真实断电、硬件或所有文件系统持久性。
- **累计诊断保持隐私。** core/standalone 只记录结果、阶段、revision 与计数；initialization、lock、read、commit、recovery、response_send、stop 的同阶段持续结果按变化限流，但累计计数不丢失。事件和最终计数不写 key_id、PSK、keyring、证书/私钥内容、环境变量值或 storage/CA/cert/key/port-file 配置路径。create/start 失败也保留因果计数；cleanup failure 后不再解引用已销毁 server，最终输出只读事先保存的诊断快照。
- **未关闭的安全能力。** 本切片不提供动态服务发现、多副本/选主/故障转移、活跃连接租约、全局槽独占、实例 fencing、历史回收或吊销联动，也不交接跨实例 World/物理/session 状态。Windows 强持久化目录服务端仍未交付；Windows 原生客户端到 POSIX 服务尚为 NOT RUN，不能从 Fedora loopback 推断其安全验收。

上述结论来自源码、定向测试、故障注入和本机独立进程证据。最终独立评审无开放 Critical/Important，deferred Minors 均明确非阻断；这不构成外部平台、物理跨机器或 CI 已执行的安全声明。


### 13.5 快照状态与 TLS 读取加固边界（2026-12-04）

- **快照 epoch 与失败准入。** 所有状态的 SNAPSHOT 响应，包括 OK、UNCHANGED、INVALID、CAPACITY_FULL、RETRY_LATER，都必须使用非零 epoch；只有客户端初始 SNAPSHOT 请求允许全零 epoch。共享 FULL validator 同时覆盖直接 bootstrap 和 apply_snapshot，空 cache 与已有 base 遇到零 epoch 都拒绝且原缓存逐字节不变。该例外只用于请求首次同步，不削弱响应身份检查。
- **错误状态不重试成分叉。** INVALID 与 CAPACITY_FULL 响应分别经 cache INVALID/CONFLICT 汇入 Remote content conflict，保留旧 cache、清当前 in-flight 并停止后续 SNAPSHOT；只有 RETRY_LATER 可沿既有 backoff 重试。core 的 CAPACITY_FULL/CONTENT_CONFLICT 终态清 `reclaim_pending`，临时 OVERLOAD 则保留 pending，容量解除后才重试。
- **TLS record read 错误明确归类。** READY 读路径的 `SSL_ERROR_SSL` 进入既有 TLS_FAILED 故障路径，每个 connection generation 只增加一次 `tls_failures` 并发出对应事件，不再误记为 CONNECT_FAILED。`SSL_ERROR_ZERO_RETURN`、干净 EOF 和其他 syscall/socket 错误保持原分类；测试注入口只在 `BREAK_NET_TESTING`，不进入正式导出。
- **CA 负例隔离。** wrong-server-CA 测试只替换客户端信任 CA，client cert/key 保持服务端信任；独立 wrong-client-cert 测试使用正确 CA、只替换客户端 cert/key。两者均须 TLS_FAILED 且服务 revision/resolve_ok 为零，避免双变量夹具掩盖具体验证失败。
- **默认 registry 与兼容边界。** NULL reactor 或 NULL 可选 registry 的选择回退既有默认 registry，不再 NULL 解引用；默认关闭时目录四消息仍不进入默认 registry，既有 CORE/WORLD schema 与完整 trace 不变。该修正不扩大远程模式的默认攻击面。

独立整分支评审无 Critical/Important，唯一 fuzz reference Minor 已修复并复审 clean。上述结论来自源码、故障注入、真实 mTLS 和本机测试；两台物理主机当前不可用且未继续 SSH 重试，外部平台仍 NOT RUN，新 hardening HEAD 的 CI 在推送前 PENDING。服务发现、多副本、lease/fencing、历史回收、跨实例状态交接、客户端物理预测和 Windows durable server 均未因此交付。
