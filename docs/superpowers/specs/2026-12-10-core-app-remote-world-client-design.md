# Core App 生产远端 World 客户端设计

日期：2026-12-10
状态：Task 1–5 已按 TDD 交付，正式 `core_app --connect` 已在真实生产服务端间完成认证、World 重建、换代和关闭验收。Task 6 的独立复审已确认没有剩余 Critical/Important；全部 fuzz、适用 sanitizer 和完整本地回归已通过。647 项完整 CTest 在实现提交 `7394606b` 上为 0 失败（643 PASS + 4 个既有条件 SKIP）；最终文档 HEAD 合同按实际命令复核；远端 SHA、Actions 和 PR 只接受交付时的工具输出，空 run/PR 列表不写成 CI 通过，也不预写文档提交自身的远端收据。完整生产客户端、跨机/实体平台和 CryENGINE parity 不在该中间状态中。计划为 `docs/superpowers/plans/2026-12-10-core-app-remote-world-client.md`，证据见 `Implementation_Status.md`。

## 1. 目标与边界

长期目标仍是与 CryENGINE 行为一致。本切片只补一个现存生产缺口：`core_app` 目前只能做服务端，World 接收和角色预测只存在于 `test_core_app_net_client`。新增正式 `core_app_remote` 组件和 `core_app --connect` 入口，让发布二进制本身能通过固定 Snowflake、TLS、AUTH-v2、CSNP、BRFG/BRWD/BRWC 接收并重建服务端权威 World。

本切片交付的是**单连接、单线程、只读的远端 World 接收器**。它有自己的客户端 `World`，可用于后续渲染和预测接线；它不是完整游戏客户端。

明确不包含：

- 不启动本地权威关卡、AI、物理或战斗，不运行服务端 scenario。
- 不把收到的 World 合并进服务端权威 simulation，不授予客户端伤害裁决权。
- 不发送 BRPI，不接 BRCC/BRLC 角色预测；现有独立客户端预测测试继续保留。
- 不扩展服务端 `BreakNetReactor` 的 acceptor 模型，不修改 Snowflake。
- 不做自动重连、多服务器、WAN、公网、跨机或实体 Windows/macOS 验收。
- 不宣称完整 CryNetwork 或 CryENGINE parity。

## 2. 现状与不可重复实施的能力

源码核对结果：

- `core_app_net_transport.c:1831` 的 `net_world_advance_level()` 已在生产服务端自动提交并确认 World REBASELINE；`net_tick()` 在 `core_app_net_transport.c:4068` 起调用它。
- `test_core_app_net_transport.c:2961` 起已经覆盖换级 full、ACK 后 delta、低代际不回退、submit OVERLOAD 后重试及外部 drain 后的代际同步。
- 因此“生产关卡自动重建基线”不是本切片的新工作。`docs/cross_engine/missing_capabilities.md` 当前状态段若仍把它列为缺口，应在实施时修正；历史收据不改写。
- `engine/tests/test_core_app_net_client.c` 的 `NetClient` 只支持 POSIX loopback，默认构造未启用 CA 校验的 Snowflake TLS，并含测试报告、固定地址和静态接收缓冲。不能直接改名为生产模块。

Snowflake pin 固定为 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。直接使用其中的 `SnowSocket`、`SnowSocketResolve`、`SnowPoller`、`SnowNetworkBuffer` 和 `SnowSsl*`；不重新实现 socket、TLS 记录层或缓冲协议。

## 3. 方案比较

1. **采用：新增生产 `core_app_remote`。** 组件独占客户端连接、TLS、envelope 和 World Session；`main.c` 只负责参数与运行入口。优点是不污染服务端 reactor、可独立单测并复用正式 World Session。代价是需要完整实现客户端 I/O 与生命周期，不能只包装测试函数。
2. **给 `BreakNetReactor` 增加主动连接。** 长期可统一客户端和服务端事件模型，但当前实现、TLS 配置、身份 epoch、close 和测试都围绕 accepted connection。改动面远大于只读 World 接收，不在本切片。
3. **把 `test_core_app_net_client` 编入生产。** 代码量最少，但会带入 POSIX、无 CA 验证、全局测试状态和报告后门，拒绝采用。

## 4. 架构与公共接口

新增 `engine/apps/core_app/core_app_remote.{h,c}`，正式静态库目标只在网络构建中生成并链入 `core_app`。无网络构建不链接 Snowflake，也不增加相关符号。

```c
typedef struct CoreAppRemoteClient CoreAppRemoteClient;

typedef struct CoreAppRemoteConfig {
    const char *host;
    u16 port;
    const char *ca_file;
    const char *cert_file; /* 可选客户端证书；与 key_file 成对 */
    const char *key_file;
    u8 key_id[8];
    u8 psk[32];
    u32 io_timeout_ms;     /* 连接、读写及握手等待；不含同步 DNS 解析 */
} CoreAppRemoteConfig;

typedef struct CoreAppRemoteStats {
    u64 session_id;
    u64 level_generation;
    u64 snapshot_id;
    u64 snapshot_tick;
    u64 welcomes;
    u64 core_snapshots;
    u64 applied_packets;
    u64 level_rebaselines;
    u64 acks_sent;
    u64 need_full_sent;
    u64 protocol_errors;
    usize entity_count;
    usize tls_mirror_bytes; /* Snowflake 内部明文镜像的当前占用 */
    usize plaintext_bytes;  /* 尚未组成完整 envelope 的明文 */
} CoreAppRemoteStats;

CoreAppRemoteClient *core_app_remote_create(const CoreAppRemoteConfig *config);
BreakRuntimeError core_app_remote_connect(CoreAppRemoteClient *client);
BreakRuntimeError core_app_remote_step(CoreAppRemoteClient *client);
BreakRuntimeError core_app_remote_run(CoreAppRemoteClient *client,
                                      u64 target_packets, FILE *trace);
const World *core_app_remote_world(const CoreAppRemoteClient *client);
void core_app_remote_stats(const CoreAppRemoteClient *client,
                           CoreAppRemoteStats *out);
void core_app_remote_destroy(CoreAppRemoteClient *client);
```

约束：

- `create` 只复制配置并分配对象，不进行网络 I/O。host/CA/证书路径由组件复制，PSK 和 key id 按值复制。
- `connect` 完成地址解析、有限等待的非阻塞连接、TLS、CHALLENGE、AUTH-v2 和唯一 SESW welcome；失败返回非 OK 且可由 `destroy` 完整回收。不是只发 AUTH 就报告已连接。当前 pin 的 `SnowSocketResolve()` 内部调用同步 `getaddrinfo()`，`io_timeout_ms` **不限制 DNS 解析本身**；共同 deadline 只覆盖解析返回后的连接与协议 I/O。
- `step`、`run`、World 读取和 `destroy` 同属调用线程；组件不创建 worker，不导出可变 World。`core_app_remote_world()` 返回的借用指针在下次 `step/run/destroy` 前有效。
- `step` 做一次最长 10 ms 且不超过 `io_timeout_ms` 的 readiness 等待，再处理零个或多个已到达的 envelope；本次空读返回 OK，不是协议错误。connect 所必需的握手/消息和单帧写超时才返回 TIMEOUT；对端关闭返回 CLOSED，畸形输入返回 INVALID/REJECTED。CLOSED 不增加 World 应用计数。
- `run(target_packets>0)` 只在成功 drain 的 World 包达到该数量后正常结束，提前关闭返回 CLOSED；`0` 表示持续到对端关闭，此时至少成功应用一个包后的正常关闭返回 OK，否则返回 CLOSED。raw EOF/HUP/ERROR 时若仍有不完整 envelope，返回 INVALID 并计一次协议错误，不按正常关闭处理。客户端一旦失败，后续 `run()` 即使目标计数已满足也返回 FAILED，不重复计协议错误。CLI 将非 OK 映射为非零退出。
- 配置要求非空 host、非零 port、非空 CA、非零 `io_timeout_ms`。证书和私钥必须同时提供或同时为空。PSK 全零、非法路径或半成品配置 fail-closed。
- Snowflake 的 `verify_peer=true` 与显式 CA 始终开启。当前 pin 没有客户端 SNI/hostname 钩子，本切片只承诺“由指定私有 CA 认证对端”，不冒充 hostname/WAN 身份验证。可选客户端证书只用于 mTLS，不替代 AUTH-v2。

## 5. I/O 与协议数据流

### 5.1 连接与收发

1. `SnowSocketResolve` 同时允许 IPv4/IPv6；逐个地址建立非阻塞 `SnowSocket`，用 `SnowPoller` 和共同 deadline 等待连接结果，再以 `SnowSocketConnectCheck()` 确认。
2. TLS 使用 `SnowSslCtxNew`，设置 `ca_file`、`verify_peer=true` 和可选 cert/key；`SnowSslInit(..., false)` 后通过 `SnowSslDoHandshake` 完成握手。握手刚完成的同一读取可能已把 CHALLENGE 密文留在 OpenSSL rbio，因此返回前必须用零长度 `SnowSslRead()` 排空，而不是直接等待下一次 socket readiness。禁止复制测试客户端的零配置 TLS。
3. 密文读写使用 `SnowSocketRecv/Send`，plaintext/ciphertext 使用 `SnowNetworkBuffer`。读写分别由 `SnowPoller` 的 read/write readiness 驱动，EAGAIN 不是错误；EINTR 和平台差异留给 Snowflake。当前 Snowflake `SnowSslRead()` 同时写调用方 plain 和内部 `recv_buf`；本组件只消费前者，所以每次成功读取后清空后者，`tls_mirror_bytes` 必须保持 0。
4. 每个 envelope 发送都经过现有 `break_net_envelope_encode()` 与默认 registry，sequence 从 1 单调增加。TLS write 后完整冲刷本次密文；部分写必须保留偏移继续，超时报错并关闭，不把部分帧当作已发送。
5. 单帧上限为 `BREAK_NET_ENVELOPE_MAX_SIZE`；接收先验证 header 声明长度再等待完整帧。envelope 使用带上下文的 decoder，重复 sequence、非法 flags、未知 id、过大 payload 均拒绝。payload 仅在当次同步处理期间借用组件帧缓冲。

### 5.2 认证与应用消息

- 只接受 v1 CHALLENGE 的 16 字节 nonce，AUTH 使用现有 `BRKAUTH2` 上下文和 `break_crypto_hmac_sha256()`。客户端 nonce 由 `break_crypto_random()` 生成，不使用测试常量。
- AUTH 后、任何 CSNP/BRWD 应用前必须收到恰好一个合法 SESW。重复 welcome、welcome 前应用消息、空 session id 都计协议错误并失败。
- CSNP 使用现有严格 `core_app_snapshot_decode()`，用于发现当前 level 和诊断实体数；它不直接写入 World。
- 服务端 clock request 用现有 `core_app_clock_probe_answer/encode()` 回应，接收时间取实际读取时刻。clock 是诊断回复：若发送时已取得对端终态，可丢弃该回复并继续到读取路径，由后续 raw EOF/HUP/ERROR 证明关闭；非终态发送错误仍 FAILED。这个有限例外不适用于 AUTH 或 World ACK/NEED_FULL。其他与本切片无关的已注册消息不改变 World。
- 本切片不处理 BRPS/BRCC，不因收到它们创建预测器或修改本地表现。

### 5.3 World 重建与控制

客户端只使用当前基本 World schema（组件 1..6，类型和 flags 与服务端一致）。本地 `BreakWorldSession` 只有一个内部逻辑连接 key；该 key 不是网络上的 Snowflake connection key。

1. 首个 CSNP 确定 level 后创建 schema registry、空 `World` 和有界 World Session。Session 先以 initial level 0 open 本地逻辑连接一次，再 rebaseline 到首个 level，使控制与生产服务端一样携带 level；这次初始化不计入后续换代。容量沿用现有 World loopback 的单连接预算，不允许报文声明驱动无界分配。
2. BRFG 通过真实 `break_replication_session_handle_message()` 进入 `break_world_session_bridge()`。收包/重组本身不得改变 World。
3. 组件分别持有 `presentation_world` 和每次 completion 使用的 `staging_world`。后者先深拷贝 presentation，再作为唯一参数传给显式 `break_world_session_drain()`；收包/重组不触碰任一 World。drain 后用 `break_world_session_baseline()` 和对 staging 的 `break_world_snapshot_build()` 核对 target id/tick/schema。全部成功后用现有内部事务 `world_replace_contents()` 原子替换 presentation，再更新 stats/trace。提交前的校验、clone 或替换失败不替换 presentation、不发 ACK。trace 写失败是 **post-commit fatal**：保留刚验证并提交的 presentation/stats，不发送对应 ACK，本次运行 FAILED 且后续 run 仍 FAILED；不伪装回滚已经发生的可见提交。`core_app_remote_world()` 只借用 presentation。
4. 每次 drain 后用 `break_world_session_poll_control()` 取本地 ACK/NEED_FULL。新增纯编码函数 `usize break_world_session_encode_control(const BreakWorldSession *, const BreakWorldSessionControl *, u8 *out, usize capacity)`，从同一 Session 的既有控制编码实现提取，供无 reactor 的客户端复用。首代仍按现有规则使用 BRWC v1/32 字节；换代后用 v2/40 字节并携带当前 level，消息均为 `0x400B`。容量、kind、level 或字段非法返回 0 且不修改输出。原服务端发送路径改用这个 helper，既有 golden 与线上字节不变。
5. ACK 只在对应 target 已成功 drain 后发送。base mismatch 或需要恢复时发 NEED_FULL，旧 World 保持到最后一个合法 full 成功。控制发送失败使运行失败，不能继续假装已确认。
6. 每个成功应用写一条稳定 trace：`event=network_client_world level=... tick=... snapshot=... entities=...`；结束时输出包含上述 stats 的单行 `event=network_client_stats`。默认离线/服务端 trace 不增加这些行。

## 6. 关卡换代与失败原子性

组件分别保存 `accepted_level`（已接收的最高 CSNP 代际）和可见 World 的 `presented_level`。`CoreAppRemoteStats.level_generation` 只报告 `presented_level`，不能在网络刚换代但尚未应用新 full 时提前变化。

CSNP 的 level 与 `accepted_level` 比较，只允许保持或严格增加：

- 同级只更新诊断计数，不重置 World Session。
- 更低 level 计 stale/协议错误，不改变当前 World 或 Session。
- 更高 level 调用真实 `break_world_session_rebaseline(new_level)`，更新 `accepted_level` 和 Session stream epoch；随后只接受新 level 的合法 full。现有本地连接在 rebaseline 后仍保持 open 并保留 key，只清接收状态；不得重复 `open` 导致失败。只有初次创建 Session 时 open 一次。
- rebaseline 只清网络接收基线/history/completion，**不直接清空或替换调用方可见 World**。可见 World 保持上一已验证 target，直到新 level 的 full 在 drain 中成功提交；现有 `break_world_delta_apply()` 的 staging 语义用于保持该失败原子性。
- 旧 level 的 BRWD、CSNP、控制或迟来 completion 均不得进入新代。协议、校验和提交前失败路径不推进 `presented_level`、`CoreAppRemoteStats.snapshot_id/tick`，也不增加 applied count；5.3 所述 trace post-commit fatal 是唯一明确的已提交后失败，不回滚可见 World。

实际生产路径允许换代 full 先于对应 CSNP 到达。组件为此只暂存一份未知 epoch/delta 的分片集，固定最多 64 片、每片最多 64 字节 fragment，校验片数/索引、相同 delta/epoch 与重复内容，并保存到达顺序；更高 CSNP 到达并 rebaseline 后才经真实 handler 回放。错误 epoch、混入另一 delta、重复内容变化或回放失败均 fail-closed，不改变 presentation。该有界等待不能扩展成通用乱序缓存。

poller 的 HUP/ERROR 终态必须保留到读取结果分类；raw EOF 也是对端关闭证据。读取只有取得这些证据才返回 CLOSED，其他 I/O/TLS 错误仍 FAILED。发送边界把对端关闭导致的 CLOSED 归为 FAILED，避免 `run(0)` 把 ACK/控制写入失败当成正常读取结束；仅 5.2 的 clock 诊断回复可在已知终态丢弃，并仍须经后续读取取得关闭证据。`run(0)` 只有在至少一个 World 包已合法应用时才把这样的正常对端结束映射为 OK。当前 pin 把 `SSL_ERROR_ZERO_RETURN` 转成 `SnowSslRead()` 成功，未暴露独立 close-notify 状态；因此只收到 close-notify 而 TCP 仍开放时，本组件不能宣称已经观察到关闭，仍等待后续明文、raw EOF 或明确终态。

这复用现有服务端自动换代，而不是新增另一套换级策略。跨连接共享仍只是服务端 immutable publication；客户端 World 是本进程独立副本，不是共享 live `World *`。

## 7. CLI 与生产生命周期

新增：

```text
core_app --network --connect HOST:PORT --world-replication \
  --client-ca PATH --psk-env NAME [--client-cert PATH --client-key PATH] \
  [--client-key-id-hex 16_HEX_DIGITS] [--frames N] --trace PATH
```

- `--connect` 与 `--network --world-replication` 同时使用，并要求显式 `--trace PATH`；缺任何必需项在打开 socket 前退出 2。
- `--client-key-id-hex` 精确表示 8 字节；缺省为现有 PSK 身份 `coreapp1`。这不是逐设备 keyring 管理，只决定 AUTH-v2 key id。
- `--frames N` 在客户端模式表示成功应用 N 个 World 包后主动结束；省略或配置默认 0 时持续到连接关闭。它与服务端 scenario 的帧预算语义分别写入帮助和文档。
- `--connect` 与 `--bind`、`--port-file`、keyring/enroll/identity-directory、combat、prediction/level-users 等服务端专用组合冲突；不得静默退化成服务端。`--net-poll-ms` 也是 server-only，显式 0 与非零值都在读取 PSK、创建 trace 或打开 socket 前拒绝；非零 `net.poll_ms` CVar 同样冲突。
- `--psk-env` 仍通过现有 `core_app_net_take_secret_env()` 读取并移除环境变量。失败不会启动本地关卡作为回退。
- 远程模式走独立接收循环，不创建 `CoreAppNetTransport`，不调用 `core_app_run()`，不初始化本地音频/GPU/物理。共享 console、日志和 trace 初始化保持现有行为。
- 所有创建/连接/运行失败都进入唯一 destroy 路径；socket、poller、TLS 对象、World Session、schema 和 World 的释放顺序明确，重复清理不发生。

## 8. TDD 与验收

每个行为先取得真实 RED，再写最小实现：

1. **配置与控制编码**：非法配置、cert/key 半对、全零 PSK、应用内部 C11 头自包含与既有公共 C++20 回归；BRWC 首代 v1 与换代 v2 的 ACK/NEED_FULL 独立 golden、容量和非法字段。提取前后现有 Session 发送字节完全一致。
2. **真实连接**：使用生产 `core_app --network` 服务端与正式 `core_app_remote`，验证 CA、TLS、随机 AUTH nonce、唯一 welcome 和非法序列拒绝。错误 CA、错误 PSK、无 welcome 和超时均失败且不创建有效 World。可控 TLS 对端另用 OpenSSL 标准配置限定 TLS 1.2，确定性覆盖 Finished+CHALLENGE 合并；非 SESW/非法 SESW 均计一次协议错误，截断帧在 raw EOF 上失败且重跑不恢复。以只读 `FILE*` 制造真实 trace 写失败，断言 post-commit fatal 下 presentation/stats 已推进、ACK 未发送、两次运行均 FAILED。另一个末尾 stats 用例先正常应用/ACK，再在目标已满足时写坏 stats，要求 `OK→FAILED→FAILED`，且 World、ACK 和协议计数不重复变化。测试库专用接缝在 full 后的真实 ACK 发送点同步对端 RST，另在 `remote_try_address()` 的 poller 切换注入非 NOTFOUND 错误；后者必须在任何 TLS 字节前失败，对端只看到空关闭且协议计数为 0。生产目标不编译这些接缝。
3. **真实 World**：接收完整分片，drain 前 World 不变，drain 后 id/tick/schema/实体匹配，再发精确 ACK。测试驱动自建组件 1..6 registry，逐次 target 调用 `run()`，从实际 presentation 独立重建 snapshot 并核对 id/tick/schema/实体数；reload 在最终 `run(0)` 后再核对 level 2 presentation，不能只比较客户端自己的统计。覆盖 delta、重复/乱序片段和 NEED_FULL 恢复；畸形 envelope/BRWD 不修改已验证 World。
4. **生产换级**：同一 TLS/AUTH 连接从 level 1 收到 full、同级 delta，再到 level 2 的 full；可见 World 在新 full 前保持旧 target，旧 level 包不能改写新代。不得另开连接或重置进程取得通过。
5. **CLI 与构建**：缺参数/冲突/坏 key id/不可用构建均 fail-closed；无网络目标不包含 Snowflake；真实发布 `core_app --connect` 进程达到目标包数并以 0 退出。
6. **回归与交付**：相关普通测试、现有 World/预测/战斗回路、全部 fuzz、适用 ASan+UBSan/LSan 与 TSan、完整普通 CTest、no-tests 构建及最终 HEAD archive 合同。真实 Lua/core_app 进程若未纳入 TSan，继续明确写 NOT RUN。

新增真实 CTest `test_core_app_network_remote_auth` 与 `test_core_app_network_remote_world`，分别保留生产组件认证和发布可执行文件 World/换代回路，不用后一个覆盖前一个有意的负向断言。macOS Snowflake 选择式同步由 **27** 增至 **29**，但只以实际 `ctest -N` 和远端收据为准。空 Actions 列表不能写成 CI PASS。

## 9. 文档与完成标准

实施同步更新 `client_prediction.md`、`core_app_integration.md`、`online_session_network.md`、`runtime_network.md`、`missing_capabilities.md` 和 `Implementation_Status.md`。历史段落保持原貌，当前状态段修正已交付的自动 rebaseline，新增“只读生产接收器”与“完整生产客户端”之间的区别。

本切片完成必须同时有：正式目标链接、真实生产客户端到生产服务端的 TLS/AUTH/World/换级证据、严格失败与回归证据、文档、最终 HEAD archive 和实际远端状态。即使全部通过，也只关闭这个接收器切片，不关闭完整 CryENGINE 行为一致目标。

## 10. 规格自审记录

- 占位与范围扫描无未完成设计项；本规格只覆盖一个只读 World 接收器，没有把完整生产客户端、预测、战斗或权威合并混入完成条件。
- 修正了初稿两处与源码不符的要求：`break_world_session_rebaseline()` 保留已打开连接，不能再次 open；首代 BRWC 仍须兼容既有 v1，不能统一写成 v2。
- `accepted_level` 与 `presented_level` 分离，避免新 full 尚未提交时提前更新可见代际；`run(0)`、空 step、提前关闭和控制编码失败的行为均已明确。
- 已核对 `break_world_delta_apply()` 使用 staging，支持本规格要求的失败原子性。Snowflake socket 自带 Winsock 初始化和 SIGPIPE 抑制，不新增 POSIX 专用网络实现。
