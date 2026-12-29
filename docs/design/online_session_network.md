# Online Logic Network 当前实现事实

日期：2026-11-03

## 1. 目标与边界

**当前增量（2026-12-11）：** 正式 `core_app --connect` 已接收并应用 canonical BRCE 到固定 User/Chaser 的只读战斗镜像，也已通过独立 receiver 接收当前 combat 8-schema 的 BRFG/BRA1，并维护只读健康/flags 投影及 BRCE/Aspect 有序收敛。证据分为直接库/receiver、canonical test peer→生产客户端的全部 kind/分片/重放/换代，以及真实 core_app 生产服务端→生产客户端的三进程回路。最新独立 LETHAL 条目只新增同一生产拓扑的 16 发、15 次伤害、唯一 DEATH、死亡后无新伤害和 15 个实际收敛边沿证据；旧条目不升级，canonical REVIVE 仍不是生产 REVIVE。LETHAL 的 whole-branch/scoped 评审零开放发现且 fresh 本地门禁已通过；Step 5 已完成且首轮已普通 fast-forward 至 `526a5b04dc74c4b912501edb50eaedfb9097b533`；本地最终状态 HEAD 须 fresh 合同并由 controller 最终 fast-forward，Step 6 在此之前 PENDING，CI NOT RUN、PR=`[]`；该 LETHAL 记录时点不包括生产 BRCF、通用 Aspect/身份、真实远端 Actor 表现或动态 Cry。详见文末对应记录。

**后续增量（2026-12-12）：** 正式 `core_app --connect --scenario ... --input-bindings ...` 现可从真实 scenario 输入边沿**发送** canonical BRCF 开火请求；World/BRCE/Aspect/BRPJ 的接收与镜像仍然只读，客户端不创建权威 kernel、不本地扣血。证据为 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`，见文末 2026-12-12 记录；Task 6 fresh 门禁已通过并首轮推送，CI NOT RUN。

P8 的正式可选静态库是 `break_online`，源码位于 `engine/src/network/break_online_*`。它不链入 `engine`、`engine_demo`、`dxx_break`；`break_net` 与 `core_app` 显式链接它，编辑器在 Snowflake 构建中经 `break_net` 间接获得。库 PUBLIC 依赖 `Threads::Threads` 与既有 `break_replication_core`；UDP 的 `net_*` 符号继续由既有 `network.c` 在最终消费链接中提供，没有第二套 socket、可靠传输、认证、安全分片或 AOI 实现。

可变大厅、NAT 协议、语音播放和 aspect 状态均由创建线程（接入时为 LogicThread）拥有，错误线程返回 `BREAK_RUNTIME_REJECTED`。所有容器在 create 时分配并固定容量；运行路径没有 `malloc/calloc/realloc`。外部身份使用 `{index,generation}` 句柄，失效句柄返回 `STALE`，容量耗尽返回 `OVERLOAD`，非法输入返回 `INVALID`。用户认证回调只在 LogicThread 执行，网络接收路径只验证数据报界限、复制并入有界队列。

## 2. 认证大厅、房间目录与匹配

`break_online_lobby.{h,c}` 实现房间和成员生命周期：

- 默认最多 64 个房间、每房间 16 个成员；硬上限分别为 1024 和 256。名称长度为 1..63 字节。
- `BreakLobbyAuth` 只含不透明 session key 和 `BreakOnlineAuthSource`。调用方不能直接提交 player id；只有认证回调返回非零 `session_id/player_id` 后才可创建或加入。`break_online_session.h` 将真实 `BreakSessionManager` 的 `AUTHENTICATED` 状态映射为 session 域身份，NEW/AUTHENTICATING/CLOSING 均拒绝。该内置映射的 player id 与 session id 相同，不是跨重连账号 id。
- 创建、加入、离开、目录、匹配、断连清理都检查 generation。房间空时销毁；成员或房间槽复用不会复活旧句柄。
- 主机离开时由剩余成员中加入序号最小者继任，`host_epoch` 递增。`break_lobby_disconnect` 移除同一 session 在全部房间中的成员并执行同样的迁移，重复清理是幂等的。
- 目录只列出 `listed` 房间，可按 region/mode 过滤，使用显式 offset/page capacity/`next_offset` 分页，不静默截断。
- 服务端匹配只选择符合过滤条件且未满的 listed 房间，优先成员数较多者，平局按 generation/index 键排序；匹配成功与加入是同一个 LogicThread 操作，没有匹配房间返回 `FAILED`。

直接测试 10/10；真实 `BreakSessionManager` 适配包含在 Session 38/38 中，覆盖认证前拒绝、认证后创建和断连清理。

## 3. 有界收件队列与 UDP NAT 协调

`break_online_inbox.{h,c}` 是 MPSC 有界 FIFO。单项最大 1280 字节，容量为 1..256；生产者不等待、不执行回调，满时整包拒绝并累计 overload/invalid/closed/high-water 统计。只有创建线程可 poll。双生产者并发测试在 TSan 下通过。

`break_online_nat.{h,c}` 使用既有非阻塞 `NetSocket`，所有整数显式 little-endian，消息以 `BRN1` 开始：

| 类型 | 完整字节数 | 行为 |
|---|---:|---|
| DISCOVER | 16 | endpoint 请求公开 registration challenge |
| CHALLENGE | 32 | 来源绑定的 nonce、coordinator 绝对期限，由本地 challenge key 派生 |
| HELLO | 72 | session、nonce、期限、序号和 32 字节 HMAC |
| WELCOME | 56 | 带 MAC 的 generation peer handle |
| PUNCH | 106 | recipient peer/session、pair、nonce、相对 TTL、序号、对端地址和 MAC |
| PING | 24 | 两端向 observed address 发送打洞包 |
| ACK / CLOSE | 72 / 72 | 带 recipient 和 MAC 的确认或 pair 关闭 |

控制面使用 `break_crypto_hmac_sha256`（既有 OpenSSL EVP 包装）和每 session 的 32 字节密钥。NAT 配置必须同时提供认证回调、`session_key` 和 coordinator 本地 `challenge_key`；应用负责密钥 provision/rotation。challenge 是 stateless 的：coordinator 不为未认证 DISCOVER 分配每 session 状态，伪造 session 刷量不能占满槽位。nonce 由 session、来源和到期窗口计算，endpoint 只转发不透明的 challenge expiry，coordinator 在自己的时钟上验证期限。HELLO 的 challenge 绑定请求来源，认证后才登记 observed address，64 项 replay window 和精确 duplicate 记录保证幂等且不接受重放。WELCOME/PUNCH/ACK/CLOSE 都验证 recipient、registered 状态和 MAC；PUNCH 还必须匹配 peer/session。完全相同的 PUNCH 是幂等的，冲突 nonce/TTL/地址/序号或篡改 MAC 不会覆盖 connected。

coordinator 硬上限为 64 个 peer 和 32 个未关闭 pair；每个 endpoint 同时只跟踪一个 pair。peer 容量是 coordinator 生命周期内的固定表容量，当前没有 peer 回收 API；pair 可关闭或使未确认 pair 过期。PUNCH 只携带相对 TTL，coordinator 用自己的时钟计算期限，endpoint 用各自本地时钟计算 deadline，不比较不同 epoch。显式关闭和过期都会发送认证 CLOSE。endpoint 保存持久 control high-water，inactive 时序号不高于 high-water 的 PUNCH/CLOSE 都拒绝；只有 active pair 的完全相同 PUNCH 或完全相同 CLOSE 可幂等。较旧 CLOSE 不能回退 high-water，合法更大 generation/sequence 的 re-pair 仍可接受。

PING 必须匹配 armed pair、generation、nonce 和期望源地址，否则不会把 endpoint 标为 connected。PUNCH 先发失败时本地不发布半创建 pair；已经交给 OS 的报文无法召回。所有新容器仍 create 时固定分配，网络接收只校验界限并入队。`BREAK_ENABLE_CRYPTO=OFF` 时完整 HMAC 测试不构建，独立 `test_break_online_nat_nocrypto` 只验证 coordinator/endpoint create 返回 REJECTED 且输出为空，成功路径不运行。

测试 23/23 使用真实 UDP socket 完成注册、双向 PUNCH/PING、ACK/CLOSE 和 observed-address 验证；另含有效 HMAC captured HELLO 跨 socket 重放、伪造 DISCOVER 刷槽、本地 TTL 后重放、连续 CLOSE 后最早 PUNCH、旧 CLOSE 乱序、未注册 PUNCH、重复/冲突 PUNCH、篡改 MAC、未知 pair/nonce、四 endpoint pair 容量、close-before/after-connect、re-pair 和跨时钟 epoch。**该证据只证明本机 IPv4 loopback 的协调、认证和打洞行为，不证明任意 NAT、防火墙、公网部署、对称/限制锥 NAT 或可靠送达。**

## 4. 有界 PCM 语音与抖动播放

`break_online_voice.{h,c}` 的 `BRV1` 帧头固定为 16 字节：`sequence:u32`、`sample_rate:u32`、`channels:u16`、`sample_count:u16`，随后是 `sample_count` 个 little-endian 交织 `i16` 样本。每帧最多 480 个样本，完整数据报最多 976 字节。

流配置固定采样率（1..192000）、单/双声道、每帧样本数、jitter delay、jitter/queue 容量。样本数必须被声道数整除，且帧时长至少 1ms；jitter 容量为 1..64，delay 为 0..10000ms。创建后这些参数不变。

- 网络入口只检查数据报大小并复制入队；LogicThread 的 pump 才检查 magic、流格式和精确长度、解码 PCM 并维护序号。
- 首帧到达后经过配置的 jitter delay 才开始播放。播放前可按无符号序号关系重排，覆盖 `UINT32_MAX -> 0` 回绕；重复帧和播放后的迟到帧分别计数并拒绝。
- 期望帧缺失但已存在更晚帧时，按固定节奏输出一个同序号、同长度、全零且 `concealed=true` 的帧，然后前进一个序号。迟到的缺失帧不能覆盖后续 PCM。没有更晚帧时不无限制造静音。
- pop 只向调用方返回 PCM，不混音、不调用音频设备，也不在网络线程执行应用逻辑。

测试 8/8 覆盖逐字节线序、立体声样本、非法/尾随数据、jitter 重排、丢帧隐藏、重复/回绕、队列满和真实 UDP loopback 样本一致性。**未做听感测试，未证明网络丢包下的主观音质。**

## 5. Aspect schema 与带宽友好编码

`break_online_aspect.{h,c}` 支持最多 64 个 aspect id、1024 个对象、每值 256 字节和每包 65536 字节。创建 store 时同时分配对象/值存储、单对象 staging 和包 scratch。首个对象成功创建/采用后 schema 冻结。

每个 schema 包含 aspect id、version、类型和值容量。规范 hash 按 aspect id 顺序计算，包含这些字段，与注册顺序无关。对象句柄的 generation 编入对象 id；槽复用递增 generation，adopt 只拒绝早于已退休 generation 的身份，因此 destroy 后的合法下一代 gen2 可以重建，更旧身份仍返回 STALE。

`BRA1` 包格式为：

```text
magic[4] || schema_hash:u64le || object_id:u64le ||
revision:varuint || kind:u8 || aspect_mask:varuint || values...
```

kind 为 BASELINE、DIRTY、DESTROY 或 DORMANT。baseline 携带当前全部 active aspect，dirty 只携带 mask 指定的变化 aspect；控制记录的 mask 必须为 0。wire 中沿用历史名称的 `revision:varuint` 字段实际承载 record epoch，不是公共 value revision。值按 aspect id 升序编码：U32 使用 LEB128，I32 使用 zigzag LEB128，F32 使用 4 字节 little-endian 并拒绝非有限值，BYTES 使用 varint 长度和精确字节。仅变化字段进入包，因此小整数和稀疏变化不会发送整个对象。

兼容 `break_aspect_encode` 不再从 value revision 推导顺序，而是为每对象独立保存 encoder epoch/hash。首次成功自动编码使用 epoch 1，之后每次成功加一；只有完整输出成功后才提交这份 encoder 状态，INVALID、STALE、输出容量或内部包容量 OVERLOAD 都不消耗 epoch，也不改输出、对象值、value revision 或 apply record 状态。因此 baseline→DORMANT→DESTROY 使用 1/2/3，DORMANT 后同值 baseline 使用下一 epoch。传输失败后若要重发同一 attempt，调用方必须复用原字节；再次调用自动 API 会创建更高 epoch 的新 attempt。encoder 状态只存在于当前 store 的对象生命周期，新 create/adopt 从零开始，不是跨进程持久序号。

`break_aspect_encode_with_epoch` 对 record 和 encoder 状态都只读；epoch 小于任一 high-water，或等于任一 high-water 但 packet hash 不同，均返回 STALE，相同字节可重复编码。**同一对象必须明确 epoch owner：** 自动转显式时，从大于最后自动 epoch 的值开始并继续使用显式 API；显式较大 epoch 不推进自动 high-water，之后不能切回自动包装器。scheduler 始终使用自己的显式 per-attempt high-water。自动 encoder 或 apply record epoch 达到 `UINT64_MAX` 后，自动编码返回 OVERLOAD 且保持输出和状态不变；跨进程恢复或需要自行持久排序的调用方必须全程使用显式 epoch。

apply 要求相同 schema hash、live generation 和递增的每对象 record epoch，成功时只更新 record epoch/hash，不把 record epoch 写回公共 value revision；公共 value revision 只表示本地值变更，不再兼任控制顺序。全部 mask、varint、类型、长度及精确包结束先验证，再在 staging 暂存，最后一次性提交。DORMANT/DESTROY 都只是去激活并清 active mask，后续更高 epoch 的 baseline 可用同一 handle 唤醒；永久销毁仍由显式 `break_aspect_object_destroy` 退休 generation。相同包的重复 apply 可幂等，旧 control 或同 epoch 不同 hash 返回 STALE。任何失败都保留原对象值、value revision 和 record epoch；相同值 setter 不增加 value revision，value revision 或 record epoch 达到 `UINT64_MAX` 后 setter 返回 OVERLOAD 且值不变。测试 12/12 包含手工 `health=300` 的字节证据、直接兼容 API 连续控制/同值唤醒、短输出预算重试、自动/显式冲突、epoch 耗尽、baseline/dirty 往返、gen2 重建、负值/浮点/字节、stale handle、较小 epoch 及 malformed 无部分提交。

2026-12-11 新增只读 `break_aspect_object_record_epoch()`，直接暴露当前已应用 BRA1 的 record epoch，绝不以本地 `break_aspect_object_revision()` 代替。直接覆盖初始 0、epoch 1 幂等、epoch 2、stale/conflict 不变、epoch 3 dormant、NULL/unknown/retired 为 0，以及与本地 revision 的分离；`b7fe43812181f6bca0ae60ad797724b4335a5222` 又以真实 `PlatformThread` 证明非 owner worker 读到 0，join 后 owner epoch=1、revision=0、值=93 不变。该新增覆盖直接 PASS，agent-793 复审关闭原 deferred Minor；当前直接套件保持 **13/13 PASS**。

## 6. AOI 驱动复制与复用边界

`break_online_aspect_replication.{h,c}` 的硬上限为 64 个连接、1024 个 Real 对象和 2048 个片段/单记录。create 分配 Real/Connection/Ghost、包和片段元数据；同步路径不分配。Real 注册复用既有 `BreakSpatialIndex`，同步直接消费既有 `BreakAoIResult` 的优先级/ID 顺序：

- enter：发送当前全部 active aspect 的 baseline；重复 enter 不重复 baseline。
- stay：每连接独立 dirty mask，只发送该连接未确认的 aspect；相同值和无变化 stay 不发送。
- leave：按对象 flags 发送 DESTROY 或 DORMANT，并保存 pending_leave/kind；即使下一轮 AOI 为空也优先重试，只有全部片段成功后才清理 ghost。
- disconnect：清理该连接全部 ghost；重连必须重新 baseline。

每个包经 `break_replication_fragment_payload_into` 使用调用方固定元数据切片；分配式与固定存储 API 共用同一 planner/fill，避免 wire 漂移。编码、分片和片段字节预算均在首个 datagram 前预检，预算不足不推进 record epoch，并保留 dirty 供后续重试。预检通过后、首个 datagram 前，publish 把 Real 的 record epoch 推进到本次实际发送尝试的 epoch；即使完整包已交付后 callback 才返回失败，也保留这个 attempt high-water 和 dirty。后续尝试使用新的 record epoch 与 delta id，因此接收端不会把修改后的值误判为同 epoch 冲突。只有全部片段经 `BreakAspectSendFn` 成功交付后才清 dirty/更新 ghost。reassembler 保存持久 delta high-water，完成后更旧 delta 也返回 CONFLICT；新流元数据、首片和结果分配全部成功后才淘汰旧流，OVER_LIMIT/OOM 不改变旧流。显式 reset 才开启新 epoch。已发出的片段无法召回，但接收方可利用 duplicate/conflict/checksum 检查。

`BreakAspectSendFn` 是接入现有认证 Session/`BreakNetReactor` 或其他安全传输的明确边界；本模块不直接把 connection id 当作认证证明。**FNV 校验和只是完整性检查，不是认证；本切片没有新增可靠传输、客户端预测、回滚或 authority handoff。**

调度测试 9/9 使用真实 AOI、两个独立接收端、预算优先级、零预算不推进 epoch、完整包交付后 callback 失败并修改值的重试、第二片失败后的持久重组、空 AOI pending leave、普通 leave 重入、DORMANT 唤醒、旧 control 乱序和断连。固定分片测试 12/12 另覆盖 4/4/2 切片、短容量不发布部分元数据、完成后旧 delta 拒绝以及失败淘汰保留旧流。

## 7. 验证与限制

最终源码上，Linux/GCC 16.2.1 的 crypto ON 无 Snowflake normal focused 为 11/11；使用仓库钉住的 Snowflake `0fceed6d885bb8578743d82cc4a5d7ab2f6b0620` 时，normal、ASan+UBSan、TSan 的网络/复制/Session 标签均为 13/13，基础网络补充均为 5/5。no-crypto normal/ASan+UBSan/TSan 的独立 fail-closed focused 也均为 11/11；无 sanitizer 报告。每个 crypto-enabled lane 均运行 NAT 和语音真实 UDP loopback。no-crypto lane 只运行独立 fail-closed 合约，不执行 HMAC 成功路径。各项 RED/GREEN 和变异输出见 `.superpowers/sdd/online-session-network-report.md`。

这些结果是 focused 网络验证，不是全仓库、全平台或外部部署证明。Windows/macOS/移动原生 lane、任意 NAT、公网服务、主观听感、可靠传输、预测回滚和生产账号后端均未在本切片声称完成。

2026-11-10 Darwin 同步补充：`net_sendto()` 返回完整长度不代表对端非阻塞接收队列已经可读。NAT malformed、captured HELLO 和 voice UDP 测试现按原状态/计数/`ready` 条件做有界接收与 pump，不改变非阻塞 API，也不把 `NET_WOULD_BLOCK` 当成功。captured HELLO 必须先完成合法 peer 登记，跨 socket 重放必须实际被处理并使 invalid 计数增加 1，随后仍验证 observed address 不变。该修复没有改动生产 socket 地址、challenge、HMAC、nonce 或 replay 代码；Linux 故障注入精确复现并验证首次 `recvfrom=EAGAIN` 的行为，但 native macOS 仍须后续 CI 确认。

2026-11-12 close-before-punch 同步补充：主 CI run `43181031519` 的 macOS Cocoa + MoltenVK job `131056765414` 中，`nat_close_before_punch_blocks_late_punch` 在 late PUNCH 后重新 arm A（22/23）。`break_nat_coordinator_pair_close` 只负责向双端发送 CLOSE 并 retire pair；`endpoint_close` 必须实际处理后才会清除 active 并记录 closed pair/sequence，随后 `endpoint_punch` 才按同 generation/sequence 拒绝重放。原测试固定 8 次 pump 不能保证该状态已发布，初始两个 disarmed 断言通过后再次 arm 与这一时序一致，并不证明生产协议错误。测试现以既有五秒 `nat_pump_until_closed` 等待双端 disconnected 且 disarmed，再发送真实 late PUNCH；初始/最终断言、receive/poll、首错传播与认证 high-water 语义全部保留，未增加 sleep、skip、生产 hook 或协议改动。controller 旧逻辑本地 200 次未复现，因此不宣称稳定本地 RED 或生产 bug；修正后的单核 200/200 与 TSan focused 通过，fresh full CI/D3D12 仍待 controller 验收。

第三轮 MSVC 补充：voice UDP 测试的 `BreakVoicePlayback playback` 在声明时以 `{0}` 零初始化，消除有界循环路径上的 C4701 静态诊断。该初始化不改变播放语义；`ready==true`、sequence 77 和真实 PCM `-123/456` 断言继续执行，native MSVC 仍待后续 CI。

2026-11-12 fresh CI 验收：合并提交 `a9c25224` 的主 CI run `43186135276` 全部可执行 job 成功，macOS Cocoa job `131073643195` 的 `test_break_online_nat` 实际通过，覆盖此前失败的 close-before-punch 场景；clean-room job `131073947704` 为 352 selected、0 FAIL，三个缺库合同按预期 SKIP，dangling 合同通过。D3D12 run `43186135119` 的 headless、WARP runtime 1/1、push-constant、Agility 和七个 D3D12-labelled 测试均成功。主工作树合并结果的非图形为 358 selected、354 PASS、4 个文档化 SKIP、0 FAIL。上述 fresh native 结果与旧逻辑本机 200 次未复现的限制同时成立；不把本地重复或单次通过解释为生产环境已消除所有 UDP 重排，也不把 WARP 当作独立显卡证明。

## 补充（2026-11-16）：语音接入混音器

`pop` 本身仍不调用音频设备。新增 `audio_pcm_stream_*`（`audio/audio_extended.h`）：应用在 LogicThread 把 `break_voice_receiver_pop` 得到的 PCM 写入一个流，混音器在音频回调里按顺序播放，空了就输出静音并计入 underrun。（2026-11-16 更新：`audio_pcm_stream_open_rate` 接受 8000..192000 Hz 的流，混音器以线性插值转换到 48 kHz，因此 8/16/24 kHz 语音可直接写入；降采样不做低通滤波。2026-11-16 再补充：`audio_pcm_stream_set_spatial` / `set_position` 让流按与空间事件相同的距离衰减与遮挡模型随监听者和声源位置变化增益，只调增益，没有声像或 HRTF。）没有麦克风采集。`test_voice_playback` 把乱序到达的 `BRV1` 帧经真实接收器写入流，验证混音输出与发送顺序一致。设计与验证见 `docs/superpowers/plans/2026-11-16-audio-pcm-stream.md`。

## 补充（2026-11-16）：BRV2 压缩语音帧

新增 `BRV2` 帧格式与 `break_voice_encode_adpcm`：在 `BRV1` 的 16 字节头之后，每个声道一个 4 字节起始状态（该声道首个样本作为预测值 i16 le、步长索引 u8 0..88、保留字节 0），之后每个后续样本一个 4 位 IMA ADPCM 码，两码一字节、低半字节在前，按声道交错。帧大小为 `16 + 4 × 声道数 + ceil((样本数 − 声道数) / 2)`，约为 `BRV1` 的四分之一。每帧自带起始状态，丢帧不影响后续帧。接收器对配置格式同时接受 `BRV1` 与 `BRV2`；步长索引超过 88、保留字节非零或长度不符的 `BRV2` 计入 `invalid`。16 kHz、−6 dBFS、440 Hz 正弦的往返信噪比超过 30 dB。没有感知编码器（如 Opus）。设计与验证见 `docs/superpowers/plans/2026-11-16-voice-adpcm.md`。

## 补充（2026-11-16）：语音接收器 fuzz

`fuzz_break_online_voice`（`engine/tests/fuzz_break_online_voice.c`）对 `BRV1`/`BRV2` 帧做字节变异（随机写、位翻转、头部边界值、magic 互换、ADPCM 步长索引 88/89/255、保留字节、截断、多一字节、只错样本数的完整帧），再推入同一个接收器。harness 自带独立的 PCM 与 IMA ADPCM 解码器（标准 16 项索引表）和影子抖动缓冲：每个数据报必须恰好使 accepted/invalid/duplicate/stale/overload 之一加一，且与模型一致；播放序号、样本（等于被接受数据报的参考解码）和补偿帧（静音）都按模型检查。接收器每 64 次重建，格式在 8–48 kHz、单/双声道间轮换。冒烟测试 `fuzz_break_online_voice_smoke`（2000 次，seed 43，`fuzz` 标签）进入三条 CI fuzz 构建列表。设计与验证见 `docs/superpowers/plans/2026-11-16-voice-fuzz.md`。


## 补充（2026-11-24）：复制分片 wire codec 的 session 边界

`break_replication_wire.{h,c}` 现在为 `BreakReplicationFragment` 提供 BRFG/v1 canonical 编码，属于 `break_replication_core`，没有新增消息 ID，也没有接入 `break_online`、Session 或 reactor。后续独立 bridge 才能注册预留的 `0x4009` 并把 decode 后的 borrowed data 在同一输入生命周期内交给重组池；网络接收队列若要复用或释放缓冲，必须先完成这次复制。

aspect 接入仍有一个明确发送侧缺口：现有 fragmenter 的通用片长上限是 65536，而 BRFG 数据片必须收窄到 65496，才能给 40 字节头留出空间。bridge 还必须另设完成队列、每连接和全 manager 预算，不能把 count 的绝对上限 1048576 当成生产准入配置。decode 不验 FNV-1a 是有意分层，重组池继续负责 checksum/base/high-water；FNV 仍不是认证。

focused 证据为新 wire **7/7**、旧 fragment/scheduler **28/28**，ASan+UBSan/TSan 亦通过相同两组测试。真实 session 收发、消息注册、aspect 发送上限调整、可靠传输、认证和 World delta 协议均不在本切片，不以 codec 往返测试冒充真实网络验收。


### 复制分片 wire codec 最终验证补充（2026-11-24）

最终代码与测试对象为 `2f1c28d08ab9444f119fdf24bdc5d1c4fac16a26`。控制器在该 SHA 实际取得 Vulkan **100%（463/463）**：459 通过、4 条件 skip、0 失败，以及 OpenGL **100%（454/454）**：450 通过、4 条件 skip、0 失败。skip 为 `test_d3d12_dependency_gate` 和 `test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计为执行通过。

fix 后 normal、ASan+UBSan/LSan、TSan focused 均为 wire **9/9**、旧 fragment/scheduler **28/28**，累计 **14 项变异均判红并恢复**。上一段的 **7/7** 与首轮八项变异是 fix 前历史记录，最终为 **9/9、14 项**。

这些结果不改变本文件的接入边界：完整 sanitizer suite、Session 收发、消息注册、aspect bridge、真实网络及远端验收仍未完成，不以 codec/CTest 证据代替，也不预写推送或 CI 结果。


## 补充（2026-11-24）：BRFG/v1 接入认证 Session

`0x4009` 现为 `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT`，定义是 BRFG/v1、payload 上限 64 KiB、`AUTHENTICATED + IDEMPOTENT`；默认 registry 在 crypto 开启/关闭时分别为 **30/29** 项。`BreakReplicationSessionBridge` 的 create/destroy、open/close、send、tick、handler、poll/release 与 stats API 已接入 `break_net`，但尚未接入 online aspect scheduler。

每次 open 为 connection key 创建独立重组池并固定 expected base；每连接 pending 预算的乘积在 create 时受总预算约束。完成 queue 另受条数、单包与总字节限制，按 FIFO 交付 connection、delta id 和 owned bytes。只有 `poll_completed` 执行 ownership-at-poll 转移，`completion_release` 负责释放；close 清理该连接的池和未取项，同 key 重开从新高水位开始。stats 暴露连接/pending/completion 快照及 rejected、duplicate、completed、dropped、expired 计数。handler 不执行 aspect apply 或 World 变更，不新增线程或锁。

两个真实 socket 用例覆盖 AUTH 后乱序交织两个 delta、相同 BRFG bytes 的重复片、错误 base 拒绝、完成 FIFO/connection/payload、poll 前 consumer 计数为 0，以及 close 后同 key 真实重连完成较低 delta。`test_break_replication_session` 现为 **19/19**； companion Session/wire/fragment 分别为 **43/43、9/9、28/28**。完整 Vulkan 为 **464 通过 + 4 条件 skip/468，0 失败**，OpenGL 为 **455 通过 + 4 条件 skip/459，0 失败**；skip 是 `test_d3d12_dependency_gate` 与三个 `test_core_app_nm_*`，不计执行通过。ASan+UBSan（显式 leak 检测）和 TSan focused 均 **4/4**，直接 case 计数同样为 **19/19、43/43、9/9、28/28**，无诊断。

剩余边界明确保留：**生产 core_app/editor 接线、aspect drain、World delta、可靠恢复和完整资产链均未完成**。aspect 发送侧 fragment size 收窄、completion drain 中校验 `BRA1.schema_hash == expected_base` 后再 apply，仍属于后续独立工作。


## 补充（2026-11-24）：AOI aspect 发送与 Session drain 对接

`BreakAspectSession` 将现有 `BreakAspectReplication` 的 BRA1 发送端与认证 Session 的 completion queue 连接起来。接收连接 open 时 expected base 固定来自远端 `break_aspect_schema_hash(store)`；发送侧 `fragment_size` 上限收窄为 **65496**，因此每片都可由 BRFG/v1 的 40 字节头封装。接收 handler 不调用 aspect store，owner 必须显式调用 `break_aspect_session_drain` 才 apply；每个 completion 无论成功或拒绝都会 release，拒绝只累计 `rejected_packets`，不关闭连接。stats 同时包含 applied/rejected/drained 与完整 bridge stats。

`break_net`/`break_net_test` 通过 PUBLIC `break_online` 链接依赖满足上述实现；独立 link-only 测试 **1/1**，防止消费方必须显式追加 `break_online` 的隐性契约。发送适配仍固定 0x4009/v1，不包含可靠恢复语义。

真实 socket 验收使用 AUTH 后的既有 AOI enter/stay sync，而不是直接构造 completion。首个 baseline 到达后、drain 前，预 adopt 占位 handle 没有 active aspect、record revision 或可读字段；drain 后 U32/I32 为 42/-17。schema-mismatch dirty 包计 rejected 且两值不变；同 key close/reopen 后较低 delta 1 在旧 delta 40/41 之后被接受，最终为 84/-34。实际发送回调/BRA1 分片/completion 各 3，consumer 从 0 到 3，最终 applied/rejected/drained 为 2/1/3。registry 负对照为 **11/12**，恢复为 **12/12**。

normal、ASan+UBSan（显式 leak 检测）和 TSan focused 均为 **6/6、112/112**：aspect session **12/12**、link **1/1**、bridge **19/19**、Session **43/43**、wire **9/9**、fragment **28/28**。完整 Vulkan 注册 **463** 项，**459 执行通过、4 条件 skip、0 失败**；OpenGL 注册 **461** 项，**457 执行通过、4 条件 skip、0 失败**。四项为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。

**生产 core_app/editor 接线、World delta、可靠恢复和完整资产链保持未完成**。本证据不表示已有可靠传输、自动重连恢复或资产依赖解析。


## 补充（2026-11-24）：core_app 使用 AOI aspect 与 Session drain

`BreakAspectSession` 现已接入生产 `core_app` 的可选网络 transport。默认关闭 `--aspect-replication` 时没有 aspect 状态或新增 trace；开启后两个同 schema store 使用固定 handle 1/2，authoritative 只从现有两个 snapshot POD 实体复制 index、generation、x/y/z、flags。AOI enter/stay 产生 BRA1，经 BRFG/v1 和认证后的 0x4009 发送；接收端 owner-thread drain 才 apply 到 diagnostic inbound store。连接回滚、断开、AOI scope 清理和 shutdown drain 都在同一线程完成，未新增锁。

真实 loopback 在 AUTH/welcome 后验证两个句柄的全部值，再反序发送 3 个有效片，在完成前重复第 2 片以命中服务端重复抑制，最后发送 3 个 schema-mismatch 片。服务端 `network_aspect_stats` 精确要求 applied=1、rejected=1、drained=2、queue_depth=0、dropped=0、duplicates=1、pending_bytes=0，发送分片至少 2；重复片被服务端计数且没有产生第二次 apply，也没有留下 pending stream。移除 0x4009 handler 的负对照为 **0/1**（0/0/0），恢复为 **1/1**。core_app network **12/12**、lifecycle **12/12**、ASan+UBSan focused **9/9**；TSan library/transport **7/7**，TSan 客户端 loopback **1/1**。core_app 自身在 TSan 下的两个场景受既有 Lua longjmp 环境限制，未掩饰为成功。

本项不定义新消息或 World delta，也不把 inbound 数据合并进 simulation。level 切换 rebaseline、可靠恢复、远端和其他平台验收保持未做。


## 补充（2026-11-24）：World delta 的认证 session 与恢复控制

`0x400A` 现在承载 BRWD/v1 的 BRFG 分片，`0x400B` 承载 BRWC/v1 控制；两者均为 `AUTHENTICATED + IDEMPOTENT`、64 KiB 上限。控制载荷固定 32 字节，NEED_FULL 报告接收方 last-good target id/tick，ACK 以 `(delta_id,target_id,tick)` 精确确认。外层 stream epoch 不随 ACK 基线变化，避免恢复时重建分片池。

接收侧 owner drain 成功后才推进 confirmed baseline 并合并 ACK，拒绝路径不变更 World。每连接 NEED_FULL 按 N tick 限流。发送侧在 ACK 前发 full，ACK 后允许从最新未确认 target 发 delta；精确 ACK 裁剪历史。历史 entry/byte 与 packet 上限、NEED_FULL 和未知 baseline 都会退化到 fresh-id full。所有片段未成功交付前，full 不丢弃旧历史；OVERLOAD 只恢复同一 immutable attempt 的未发片段，close/reopen 重置历史、confirmed baseline、控制限速和 delta id。

真实 socket 验收先 AUTH，再以不同 envelope sequence 反序发送并重复 BRWD 分片；接收 World 只在 drain 后与 target snapshot id 一致。注入内部 base mismatch 后产生 NEED_FULL，后续 full 使 World 达到恢复 target id。独立负对照从 manager registry 删除 0x400A，真实消息被分类 invalid 且 completion/World 都为零；恢复定义后新 socket 用例通过。新增 recovery **6/6**、loopback **2/2**，连同 world session/bridge/aspect/Session/wire/fragment/ECS/delta 直接计数共 **189/189**；normal focused **11/11**，ASan+UBSan（detect_leaks=1）和 TSan focused 均 **9/9**。

完整 Vulkan 注册 **467**，**463 通过、4 条件 skip、0 失败**；OpenGL 注册 **465**，**461 通过、4 条件 skip、0 失败**。四项 skip 不计通过。**core_app 启用、生产 level rebaseline、跨连接共享 World、预测回滚及远端验收仍未完成**；本特性只承诺 at-least-once 和最终一致。上述各项的现状见本文件 2026-12-14 缺口清单。


## 补充（2026-11-24）：core_app 的 BRWD/BRWC 双向恢复验收

`test_core_app_net_client world` 复用现有 TLS/AUTH、BRFG wire、真实 `BreakWorldSession` 接收桥和 32 字节 BRWC 控制，而不是用 handler 直调替代网络。服务端先发布 full，收到精确 ACK 后由既有 tick 发布 delta；客户端反序重组并重复分片，验证两个 target snapshot id。随后客户端发送带重复片的 full、base mismatch delta 和恢复 full，服务端依次返回 ACK、NEED_FULL、ACK，覆盖 last-good baseline 和 full 恢复。

普通 focused 中 core_app network/offline 为 **13/13**、lifecycle 为 **12/12**，相关 transport/session/ECS 套件为 **13/13**。ASan+UBSan 且显式 `detect_leaks=1` 为 **14/14**；TSan 相关库为 **12/12**，正常服务端 + TSan 客户端的真实 world loopback 为 **1/1**。TSan 的 core_app target/离线 record 仍在既有 Lua protected-error 路径以 `can't find longjmp buf` 退出 66，未记为通过；混合 loopback 不覆盖 TSan 服务端 socket 进程。

移除 0x400A 注册的真实负对照为 **0/1**，恢复后为 **1/1**，transport 无残留 diff。本项仍是 at-least-once/final-consistency 的诊断切片，不包含完整资产链、生产 level rebaseline 或权威合并。


### 最终 HEAD 验证补充（2026-11-24）

代码与测试提交 `13d74092e52b084e8036c9d0324abd99079f584c` 的完整 CTest 实际结果：OpenGL 注册 **477**，**473 执行通过、4 条件 skip、0 失败**（310.06 s）；Vulkan 注册 **479**，**475 执行通过、4 条件 skip、0 失败**（297.11 s）。两项 skip 均为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。World loopback、clean-room 与两个 core_app archive 契约在两套后端均实际通过。后续仅追加验证文档，最终文档 HEAD 的 naming 门禁为 **2/2**；不重跑已完整通过的套件，不预写远端结果。


## 补充（2026-11-24）：BRWC 双版本与同连接显式再基线

World session 可在不关闭认证传输的情况下显式提升 level generation；新值必须非零且严格递增，不支持并行或混合 active level。重组 pool 与 Session bridge 在已分配存储内切换到新 stream epoch，清 pending/high-water/completion 并保留 key、容量和 expiry；World session 对每连接清接收 baseline、发送 confirmed/history/attempt 与控制纪元。换代本身不分配、不加锁，full/ACK 门控和 confirmed/history 仍为逐连接状态。

初始代发送保持 32 字节 BRWC/v1、outer/payload v1，旧常量与 BRWD/v1 不变；v1 接收仅限 current==initial。0x400B 的 v2 载荷为 40 字节：0..3 `BRWC`、4..5 version=2、6..7 kind、8..15 delta id、16..23 target snapshot id、24..31 target tick、32..39 level generation，整数为 little-endian。v2 接收的版本、长度和代际门槛为 outer/payload v2、40 字节且 level==current；初始代同样可接收满足条件的 v2，包括 current=0 时的 level=0。换代后 v1 拒绝；v2 的旧、零或未来 level 均按 current 等值校验，不匹配的迟到控制不能确认新 history 或强制恢复。

新增真实 socket/AUTH 验收从 level 7 的 full、精确 ACK 和 delta 开始，在同一 TCP 连接换到 8。旧 epoch 反序/重复片与四种旧 v1/v2 ACK/NEED_FULL 均经真实 Session handler；World/baseline/history 不变，新代 delta 先触发 NEED_FULL，full drain 命中新 target，当前 v2 ACK 后才接受 delta。临时移除 v2 level 校验会使旧 ACK 碰撞并让该用例失败，恢复后通过；未使用 completion 直注。

这里只交付显式库级换代，不做自动换级、资产加载/迁移、混合 level、跨连接共享 live World、Runtime Core 映射、权威 simulation 合并或完整资产链。既有在线与集成复验收据原样保留，不预写本节的推送、CI、Windows 或 Proton 结论。


## 补充（2026-11-25）：认证 Session 共享只读 target 的恢复隔离

`BreakWorldSnapshotPublication` 用短锁同步只读 acquire 与 owner 的 replace/close，锁内仅做状态检查、retain 和指针/元数据变更；snapshot 构建、diff、编码、发送和回调保持在锁外。publish/close 同属一个 owner，destroy 前必须 close 并停止并发 API。lease 自己持有 snapshot 引用，旧 lease 在 replace、close 和 publication destroy 后仍可读，最后独立 release。schema/tick/level/closed/epoch 准入失败不改变 current；同代 tick 递增，更高代允许 tick 回退。

认证 Session 的新发送入口复用 borrowed immutable target，不为每个连接重建 World snapshot。每个连接的 attempt/history 各自 retain，ACK/NEED_FULL、confirmed/history、full/delta、背压续发和 rebaseline 不共享。publisher 已前进不会迫使连接跳过自己的 base：newest-unacknowledged target 优先于 confirmed，因此未 ACK 的 S2 是后续 S3 delta 的 base；NEED_FULL 只影响收到该控制的连接。0x400A/0x400B、BRFG/BRWD/BRWC 格式和认证 phase 均未扩展。

新增两个真实 raw TCP/AUTH 连接交错接收同一 S1/S2/S3 的分片。A 先因真实 outbound queue 饱和进入 OVERLOAD，B 仍能发布；A 延迟 ACK 并发送 NEED_FULL 后只有 A 收到 full，B 正常收到 S1→S2 delta。B 不 ACK S2 时，S3 明确以 S2 为 base；独立 inbound completion 在 drain 前不改变两个 World。level 7→8 后旧 S1 lease 可读且发布被拒，新代两连接都 full。临时删除 target level 校验使该真实用例降为 3/4，恢复后为 4/4且生产源码无残留 diff。

普通与 ASan+UBSan（`detect_leaks=1`）的 library/core_app focused 各为 13/13、26/26；TSan library 13/13。core_app 进程组仍有既有 Lua longjmp 环境失败，normal server + TSan client 的混合 loopback 不覆盖 TSan server。共享 live World、权威 simulation 合并、Runtime Core 映射和完整资产链仍未交付，本追加不预写远端或其他平台验收。


## 补充（2026-11-25）：认证连接公平发送保持 opt-in

认证 Session 的默认 outbound 语义保持原样：任何 key 都可使用全局 256 项直到满员。只有调用方在 `BreakNetReactorConfig` 显式设置 `fair_outbound_admission=true`，才启用 `share=max(1,256/max(1,active_count))` 的每 key 配额。active 包含所有 `valid && key!=0 && !retired` 身份，closing 未退休不释放份额；unknown key 不算 active，但仍按自身 queued 计数。key 达份额和全局满分别独立触发 OVERLOAD。

late join 不驱逐超出新份额的旧消息，global full 等 drain；退休后才恢复份额。FIFO、消息 ownership 和认证 phase 均未改变。真实双连接 World fixture 显式开启该选项，A 饱和时 B 仍可发布；adapter 默认/fair 边界测试覆盖 late join、closing/retire、unknown 和 global full，其他现有配置保持默认 false。

World 发布兼容也明确分层：legacy `break_world_session_publish` 在首 full 未 ACK 或 NEED_FULL 后允许同 tick fresh full，delta 仍拒绝非递增 tick；borrowed `break_world_session_publish_snapshot` 对 full 同样执行严格非递增拒绝。新增 recovery 覆盖两种 full 和两种 strict 路径，未增加公共 admission 模式。publication 公共头现明确 owner/acquire/destroy/lease 契约。本追加不预写最终全量或远端结果。
## 补充（2026-11-24）：Session 元数据预算与 CI 覆盖

bridge 创建配置现在必须同时提供 payload 与动态分片元数据的每连接/总预算：`max_metadata_bytes_per_connection`、`max_total_metadata_bytes`。open 将前者传给重组池；连接乘积不能超过对应总预算。stats 的 `pending_metadata_bytes` 报告三个动态重组数组的实际字节，close/expire/reset 会释放。原 payload-only 统计不能代表总内存，两个预算需分别配置；上述 core_app transport 也设置这两个字段。

此前主 CI 和默认 macOS 配置均关闭 `BREAK_ENABLE_SNOWFLAKE`，新增 session/aspect socket 测试不在这些“全量”计数内。主 CI 新增 `macOS Snowflake replication (Clang)`，显式检出固定 Snowflake，运行 bridge、aspect、World Session、core_app transport 和真实 aspect/World loopback 等十四项测试。私有仓库凭据缺失时记录 **UNAVAILABLE**，不将未运行记为通过。



## 补充（2026-11-25）：生产 core_app 的 correlated World 控制验收

`test_core_app_network_world` 继续走真实 TLS、AUTH-v2、认证 Session 和 BRFG 分片，不以 handler 直调替代网络。客户端首个 uncorrelated BRWC/v2 ACK 被服务端接受后，真实 tick 才从已确认 target 发布 delta；随后服务端对回传 full、base-mismatch delta 和恢复 full 分别给出 ACK、NEED_FULL、ACK。三个服务端控制均携带非零且不重复的 envelope correlation，BRWC/v2 的 level、delta/target/tick 与发送前一致，最终时钟 barrier 后没有重复控制。

客户端仍在每个 completion  drain 前核对 World、baseline 和 applied 计数不变，只在 drain 后接受匹配 target。联网与同场景离线运行的 user/sim/actors 及其余非 network trace 必须逐行一致；每连接 diagnostic World、BRWD publish 和权威 simulation/physics 的边界没有改为共享状态。

生产关闭顺序为 adapter→network→voice→audio→render→level，session/reactor 随 network 后于 adapter 回收，net_bus 最后关闭。CREATED/FAILED 回滚先 abandon、手动 drain 并销毁 adapter；`on_destroy` 成功后清指针，避免 network destroy TIMEOUT 后二次访问。

本验收不覆盖 snapshot/BRWD Runtime 数据面、自动后续换级、共享 live World、权威 simulation 合并或默认全局公平调度，也不预写推送、CI 或其他平台结果。

## 补充（2026-11-25）：Runtime snapshot notice 的 outbound-only 广播边界

本节记录 Runtime snapshot notice 数据面在真实双认证连接上的 loopback 验证边界，不改写既有段落，也不预写远端结果。

这是一次 outbound-only 的 handoff：权威侧 build snapshot、publication publish、direct notice，owner drain 把 current 快照按每连接的 ACK/baseline 状态发成 full 或 delta。它是**非可靠的每 epoch 广播**——中间 epoch 允许 coalesce，测试据此只用 sender `next_delta_id-1` 推算实际创建的 attempt 数、断言 target tick 严格递增且最后一个等于 final current，不假设固定包数。

handoff **不建立跨 World 的持久身份**：两个认证连接各自维护独立的 sender 状态与独立入站 remote World，一个连接 ACK 自己的 target 不裁剪另一个连接的 history。它也**不做权威合并**：入站 full/delta 只落到该连接自己的 remote World，权威 simulation 仍只在发布侧。显式公平发送 `fair_outbound_admission=true` 仍是 opt-in：测试用它覆盖「A 填满自身 share、B 仍推进」，默认仍为 false、保持全局 256 槽语义。wire（BRWC/BRWD/BRFG、56 字节控制、16 字节 notice）没有变化。


## 补充（2026-12-08）：战斗开火与事件 wire codec

`break_combat_wire.{h,c}` 提供不带 I/O 的严格小端编码。`BREAK_NET_MESSAGE_ID_COMBAT_FIRE=0x4020`，`BREAK_NET_MESSAGE_ID_COMBAT_EVENT=0x4021`；两者均为版本 1、`AUTHENTICATED`、`IDEMPOTENT`，payload 上限精确为 64/80 字节。默认 registry 在 crypto 开/关时分别为 38/35 项。

BRCF/v1 固定 64 字节：`magic[4] || version:u8 || reserved_zero[3] || sequence:u64le || level:u64le || view_tick:u64le || origin:f32le[3] || direction:f32le[3] || max_distance:f32le || prediction_handle:u32le`。序号和 level 必须非零，方向必须非零且有限，射程必须有限且非负。报文不含目标、伤害或发送者身份字段；后续 Session 从认证连接和权威状态取得这些事实。

BRCE/v1 固定 80 字节：`magic[4] || version:u8 || kind:u8 || flags:u16le || level:u64le || event_id:u64le || transaction:u64le || source:u64le || target:u64le || weapon:u32le || health:i32le || prediction_handle:u32le || hit_distance:f32le || hit_point:f32le[3] || reserved_zero:u32le`。kind 为 SHOT/DAMAGE/DEATH/REVIVE；当前唯一 flags 位是 `HIT=1`。level、event id 和 source 必须非零，非 SHOT 的 target 必须非零；命中距离和命中点必须有限，距离不得为负。

编码在全部字段和容量通过后才提交输出；短缓冲返回 FULL，不改变调用方字节。解码要求精确长度，所有截断、尾随、保留位、非法枚举和非有限字段均拒绝并清零输出。`test_break_combat_wire` 为 **5/5**，含两份逐字节 golden、全部截断、尾随、非法值和整缓冲失败原子性。codec/registry/Session 联合 CTest 为 **3/3**。删除解码清零和接受尾随字节的两个变异均分别判红，恢复后通过。

该证据仅覆盖 codec 和既有 TCP/TLS 认证回路所依赖的 registry；TCP 的有序可靠传输不冒充 Cry UDP 的 reliable-unordered 实现已完成。

## 补充（2026-12-08）：战斗 Session 的授权、去重与事件发送

`break_combat_session.{h,c}` 只在 `BREAK_ENABLE_SNOWFLAKE=ON` 时进入 `break_combat`；wire 仍可在无 Snowflake 的构建中独立使用。Session 不创建 socket，复用现有 `BreakSessionManager`、`BreakNetReactor` 和 pin 住的 Snowflake。配置借用 `BreakKernel`、命中提供者、`BreakNetEntityMap` 和 world key；world key 是持久身份映射的作用域，不与 level generation 混用。新增接口已纳入 `test_public_api_cpp20.cpp`。

- `attach` 只注册 BRCF handler，`open` 要求 manager 中对应连接已是 `AUTHENTICATED`、key 未占用、slot 有容量且 shooter 已绑定非零持久 id。同 key 重复 open 或容量满均拒绝。
- handler 检查认证、严格解码和 level，复制到每连接容量 8 的 FIFO；它不改弹药、生命或事件号。已完成序号和仍在队列的相同序号只计 duplicate，不重复入队。窗口内乱序按到达顺序执行；过老序号、错误 level、畸形报文和队列满拒绝。零序号由 codec 与 replay window 双重拒绝。
- `pump(budget=0)` 不执行。其余 pump 在 owner LogicThread 调用 `break_kernel_combat_fire()`，从连接绑定的 Actor 取得 shooter，不接受载荷自报身份。空弹匣、死亡 shooter 和失效身份不扣弹、不扣血、不推进事件号。命中提供者的目标在伤害事务前必须能解析为持久 id，否则保留已接受的开火但不产生伤害。
- 只有领域开火已被接受才标记应用序号并增加 `accepted`；射线失败但仍已接受的开火也属于 accepted。`emit` 的顺序是 SHOT、生命实际变化时的 DAMAGE、跨越死亡阈值时的一个 DEATH。SHOT 的 transaction 是开火序号，DAMAGE/DEATH 是生命事务号；事件 source/target 来自持久映射，prediction handle 来自请求，event id 在 Session 生命周期内不复用。emit 内重入 pump 返回 0。
- `publish` 只向当前 open 且属于当前 level 的接收方发送严格 BRCE。`publish_all` 按 slot 下标升序，返回成功入队数；任一接收方失败不中止其他接收方。`events_sent` 只计 reactor 成功入队，实际 reactor 返回的 OVERLOAD/CLOSED 等失败计 `send_failed`；本地无效参数不伪装成网络发送尝试。
- `close` 清 shooter、持久 id、窗口和全部待发请求；同 key 再次 open 重置窗口与队列。`rebaseline` 要求非空新 kernel 和非零 level，清所有授权、队列和旧 level 待发事件，更新借用 kernel/level，保留 event id 的单调性；上层须先把持久 id 重新绑定到新 World 的 Entity。handler 无 detach 后门，运行时必须停止并 drain transport，之后才销毁 Session/manager。

直接测试 `test_break_combat_session` 为 **14/14**，含 manager 认证、真实 reactor 入站事件队列、owner 前状态不变、重复/乱序/过老/零序号、队列满、空弹匣、死亡 shooter、死亡事件、未映射目标、close/key 复用、emit 重入、真实出站 codec、接收方顺序、OVERLOAD/CLOSED 和 rebaseline。codec/Session/既有 Session CTest 为 **3/3**；加入 registry、回放、预测、kernel combat、公共 C++20 头和命名门禁后为 **9/9**。无 Snowflake 的独立 `build-combat-no-network` 构建中，wire 与公共 C++20 头为 **2/2**。handler 直接执行伤害、禁用 pump、close 不清理、回放窗口接受重复序号均分别判红；同时放开 codec/window 的零序号检查时 wire 和 Session 都判红。恢复后通过。首次缺公共头的编译失败已保存于终端；夹具把 void 注册函数和 map 创建的 bool 返回值误当枚举的错误已修复，不计为产品 RED。publish/rebaseline 在旧桩上分别取得真实行为 RED。

通用战斗 Session、`core_app` 的可选 runtime/transport 绑定和 Aspect 写回均有直接测试；`test_core_app_network_combat` 已在生产服务端与独立客户端之间实际跑通 TLS/AUTH-v2、BRCF、BRCE 和 Aspect 闭环。实测为 accepted=16、duplicates=1、damage_events=15、death_events=1、health=-5、dead=1、events_sent=32，战斗错误计数为零。回放窗口接受已提交重复序号和跳过 Aspect 写回的变异分别判红，恢复后相关回归 8/8。完整 CryNetwork、完整生产客户端与 CryENGINE 行为一致性仍未完成；跨机和实体平台未运行。

真实换关卡使用同一认证连接：旧 level 请求无效果，新 level 请求在重开授权后 health=93，持久 id 不变，伤害事务按 level 从 1 开始。最终 accepted=17、rejected=1、duplicates=1、events_sent=34、phase_rejected=1，战斗错误计数为零。认证阶段放宽的变异和缺少 level 重开授权的变异均分别判红。

## 补充（2026-12-09）：BRCC 碰撞上下文的真实 Snowflake 闭环

`test_core_app_network_prediction_context` 使用真实 `core_app --network --world-replication --prediction --level-users`、固定 Snowflake pin、TLS/AUTH-v2 和独立 `test_core_app_net_client prediction-context`。场景仅使用正常 scenario 的按键与关卡命令，没有测试专用的服务端物理改写选项；通过既有载具进入/驾驶/退出路径产生真实 canonical 内容变化。

- 新消息是已注册的 `0x4022` BRCC/v1。统一 `client_recv()` 入口严格解码并追加到有界历史，所以等待 snapshot、prediction 或其他消息的循环都不会漏掉上下文；收包本身不应用 `PhysicsWorld`。
- 第一连接首先看到认证时已存在的地面、载具和真实墙。首个可用 revision 是 2（墙可在认证前加入），不是伪造一条 revision 1 网络记录。八个真实输入得到确认后，后续载具变化使用下一输入 tick；实测旧前驱为 tick 1/revision 2，新上下文为 tick 9/revision 3，载具位置确实改变。
- 客户端先显式选择旧 tick 并应用，再应用新 revision；逐刚体比较槽顺序、shape、generation、位置、过滤和其余解码字段，而非只比较指纹。旧 revision 再应用返回 STALE 且活动 world 不变。
- 第二连接获得不同 session，历史和活动上下文先复位，再接收并显式应用当前上下文。为单独验证 session 隔离，负向注入使用当前合法 BRCC 字节和旧 session 标识；即使 revision/content 本身可重复接受，旧 session 也必须拒绝，且消息数、历史和活动 world 均不变。

最终客户端报告为 `messages=3`、`applied=3`、`latest_revision=10`、`session_changes=1`、`protocol_errors=0`、`stale_rejected=2`。服务端报告 `published=49`、`sent=6`、`send_failed=0`、`rejected=0`、`pending=0`，两个认证连接均正常关闭，八个 level-user 输入进入真实模拟；联网 trace 与 `users.log` 的离线 replay 逐行一致，并与无 level-users 对照不同。

新场景与既有 prediction、world-level-users、combat、CI 执行语义为 **5/5 PASS**。macOS Snowflake 工作流把新场景加入同一选择式，本地 `ctest -N` 恰好 **26** 项；执行语义合同先因旧工作流缺少场景而 RED，修改后 GREEN。远端 macOS 是否运行仍取实际收据，本机注册不构成远端通过。

本项交付的是角色回放所需的碰撞上下文基础，不是完整生产客户端或真实角色预测/回滚。完整普通回归、fuzz、sanitizer、实体 Windows/macOS、跨机和全模块 CryENGINE parity 不由本项替代。

## 补充（2026-12-10）：真实角色预测校正与 pending 回放

新增 `test_core_app_network_character_prediction`：真实 `core_app` 继续使用生产网络组合，独立客户端以不同本地出生位置预测两个输入，再接受服务器真实 tick 0 BRLC 基线并回放未确认输入。实测 `inputs=2 corrections=18 replayed=36 protocol_errors=0 mispredicted=1 converged=1`，最终表现与最新服务器 BRLC 逐字节一致；没有服务器篡改后门或硬编码校正计数。

`world-level-users` 和 `prediction-context` 迁移到同一真实角色辅助层，旧 24 字节路径只服务普通 prediction。BRPS 在 slot、session、level、历史与指纹齐全后才 reconcile；初始 tick 0 只使用首个 effective-tick-1 出生上下文。输入步推动载具后，状态指纹由 `snapshot_tick+1` 的已收后验上下文验证，未到时保留 pending，不拿旧上下文强行校正。错误指纹在本地负向用例中于 reconcile 前拒绝。

新旧真实回路、普通 prediction、combat 和 CI 执行语义共 **6/6 PASS**；macOS Snowflake 同一选择式本地注册 **27** 项。删除回放、直接覆盖预测器、忽略指纹均实际判红后恢复。该结果是独立测试客户端证据，不等于完整生产客户端、共享 World、跨机或实体平台验收。

## 补充（2026-12-10）：评审后的时序与生命周期修正

独立评审发现五项 Important，均有先 RED 后修复：非法三轴输入不得入队/确认；level unbind 必须关闭旧预测连接并以新 session 从 tick 1 重建；BRCC effective tick 必须来自 committed+1；权威后验快照指纹不得阻止合法 pending 回放；成功校正后必须裁剪已确认历史。新增真实 Session 背压/重连、双输入只提交一个后的 effective tick、revision 2 快照回放，以及 70-tick 历史容量测试。

修复后的相关普通测试为 **14/14 PASS**，ASan+UBSan **13/13**、TSan **7/7**。原 reviewer 复审确认五项均为 Fixed，无剩余 Critical/Important。修复后的完整普通回归为 **645 项、0 失败（641 PASS + 4 个既有条件 SKIP）**。最终 HEAD archive 与远端结果另行记录，不用本段预写交付通过。

## 补充（2026-12-10）：生产 `core_app --connect` World 回路

新增正式 `core_app_remote`，直接复用 Snowflake socket/poller/TLS/buffer 和既有 envelope、AUTH-v2、World Session，不把 POSIX 测试客户端提升为生产实现。`core_app --network --connect HOST:PORT --world-replication --client-ca ... --psk-env ... --trace ...` 是单连接只读接收器；无本地权威模拟，无 BRPI、战斗授权或共享 live World。

接收顺序为 TLS/CHALLENGE/AUTH/唯一 SESW→CSNP→BRFG 重组→staging drain→target id/tick/schema 核对→presentation 原子提交→BRWC ACK。换代 full 可先于 CSNP，固定 64 片暂存后由更高 CSNP 驱动 rebalance 和回放。旧 presentation 在新 full 前不变，I/O 只有在终态/raw EOF 证据下才归为关闭。

生产服务端与生产客户端实际跑通 full/delta、level 1→2 和正常关闭，最终 `applied=46 rebased=1 acks=46 errors=0`。认证负例、CLI 合同、联合回归 11/11 和 no-tests 构建通过。macOS Snowflake 选择式新增 auth/world 两项，本地注册为 29；这只是注册证据，不是远端执行通过。跨机、公网、实体平台和完整 CryENGINE parity 保持未完成。

Task 6 评审后的可控对端回归新增 TLS 1.2 Finished+CHALLENGE 合并、非 SESW/非法 SESW、合法 full 后截断、full 应用后的 ACK 发送时真实 RST、失败后重跑与只读 `FILE*` trace 故障。当前合同是：握手完成先排空 OpenSSL 内部残留；Snowflake 明文内部镜像每次读取后清空；协议失败计数恰好一次；截断在 raw EOF 上返回 INVALID；失败后重跑返回 FAILED。发送边界把 CLOSED 归为 FAILED，RST 用例实测 `first=FAILED second=FAILED applied=1 acks=0`；仅 clock 诊断回复可在已知终态丢弃，随后仍须由读取路径证明关闭。trace 失败属于 post-commit fatal，保留最后验证的 presentation/stats、对应 ACK 不发送，不能解释为回滚。上述用例已纳入 `test_core_app_network_remote_auth`；完整回归与 sanitizer 不在本段预写。

World 验收驱动另建组件 1..6 schema registry，对 target 1/2/3 及最终 level 2 presentation 独立重建 snapshot，逐一核对 id/tick/schema/实体数；不再仅以最终统计数字作为重建证据。

当前 Snowflake pin 仍有明确边界：`SnowSocketResolve()` 的同步 DNS 不受 `io_timeout_ms` 限制；`SSL_ERROR_ZERO_RETURN` 被 Snowflake 当作读取成功，单独 close-notify 不能替代 raw EOF/HUP/ERROR 的关闭证据。这两项没有通过计时器或文档措辞伪装成已解决。


## 补充（2026-12-10）：匀速点弹丸的认证 Session 与真实回路

BRCF/BRCE v1 的字段、长度、认证 phase 和 registry 均未改变。`BreakCombatSession` 新增显式 `BreakCombatProjectileConfig`，只由服务端提供域对象、speed、speed_scale、lifetime 与可信 inherited-velocity provider；配置按值复制，域和场景仍为借用。旧配置不创建弹丸，原 `pump()` 的即时命中与事件计数不变；弹丸模式使用带 current tick/frame start 的 `pump_at()`，另以 owner-only advance 推进。

弹丸与通知上下文都在扣弹前预留容量。首发只产生 SHOT；命中后才按原顺序产生 DAMAGE/DEATH。通知按 projectile id 保存原 shooter 持久 id、原 prediction handle 和请求，不持有可在 close/reopen 后改写的 slot 指针。命中、普通遮挡、到期和 rebaseline 都释放通知槽；provider/伤害错误由 `TickResult.first_error` 返回，不能伪装为成功。网络发送失败不回滚已提交的开火或伤害。

新增 `test_core_app_network_combat_projectile` 走真实生产 `core_app --network --aspect-replication --combat --combat-projectile`、独立 `test_core_app_net_client combat-projectile`、固定 Snowflake socket/poller/TLS 和 AUTH-v2。瞄准来自真实 snapshot，不是硬编码关卡目标。

实测客户端为 `accepted=16 duplicates=1 damage_events=15 death_events=1 health=-5 dead=1 delayed_hits=15 quiet_frames=1 protocol_errors=0`。首枪收到 SHOT 后等待一个实际 snapshot 帧仍 health=100、DAMAGE=0，再收到对应 DAMAGE。服务端为 `accepted=16 rejected=0 duplicates=1 events_sent=32 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=16 projectile_impacts=16 projectile_blocked=0 projectile_expired=0 projectile_errors=0`。第 16 次物理命中发生在死亡目标上，因此不增加 DAMAGE，这是 impacts=16 而 damage=15 的明确语义。

新旧真实战斗、场景、codec、registry 和 CI 执行语义联合 CTest **6/6**，全部 fuzz **35/35**。即时命中变体使真实客户端得到 `quiet_frames=0`；放开重复序号造成额外伤害/协议错误；跳过 Aspect 写回使客户端无法收敛；清除真实 blocked 使场景测试 **16/18**。全部恢复后重跑通过。

驱动补强包括欢迎名允许连字符、显式新模式分类，以及区分 impacts 与生命变化。macOS Snowflake 选择式本地注册由 29 增至 **30** 项；这里只记录配置和执行合同，不声称远端 CI 已运行。真实墙体由 runtime 物理用例覆盖，当前网络协议不提供墙体位置观察面。跨机、公网、实体平台、完整生产客户端、弹丸实体/位置复制和客户端弹道预测仍未交付。

## 补充（2026-12-10）：首次碰撞距离衰减的 Session 一致性

可信 `BreakKernelWeaponDesc` 追加 `damage_drop_per_meter` 与 `damage_drop_min_distance`；BRCF/BRCE 字段、长度、认证 phase、registry 和 Snowflake pin 均未改变。Session 不增加第二套衰减配置，也不接受客户端提供参数。弹丸命中时，同一局部有效伤害同时进入 `BreakKernelCombatShot.fire.damage` 与权威 `BreakKernelDamage.damage`，随后沿用既有 SHOT→DAMAGE/DEATH 和 Aspect 写回顺序。

`test_break_kernel_projectile` 当前为 **33/33**，`test_break_combat_session` 为 **25/25**。Session 用例以 damage=20、drop=0.5、minimum=1、碰撞点 z=5 得到有效伤害 18：`pump_at` 后只有 SHOT 且 health=100，推进后 health=82、DAMAGE health=82，事件顺序正确，再次推进不重复伤害或通知。既有唯一 DEATH 用例保持通过。`test_core_app_net_transport` 当前为 **167/167**，覆盖两层配置校验和 net→combat→weapon 的真实物理传递。

既有 `test_core_app_network_combat` 与 `test_core_app_network_combat_projectile` 只验证默认零配置的协议和数值兼容；**衰减专用跨进程 loopback NOT RUN**。衰减 CLI、跨机、公网、实体平台、完整生产客户端、动态参考差分和完整 CryENGINE parity 均未由此交付。

## 补充（2026-12-10）：距离衰减的专用真实 Snowflake 回路

正式服务端新增 `--combat-projectile-damage-drop-per-meter` 与 `--combat-projectile-damage-drop-min-distance`，直接写入既有生产配置；客户端报文仍不含衰减参数，BRCF/BRCE、registry 和 Snowflake pin 未改变。

新增 `test_core_app_network_combat_projectile_drop`，服务端使用 drop=1000、minimum=0，使每个真实 capsule 命中都钳到最小伤害 5。共享场景函数保留旧 `combat-projectile` 的 damage=7/lethal=15；新 `combat-projectile-drop` 使用 damage=5/lethal=20，继续逐发等待而不是一次施加总伤害。

实测客户端为 `accepted=21 duplicates=1 damage_events=20 death_events=1 health=0 dead=1 delayed_hits=20 quiet_frames=1 protocol_errors=0`；首发 SHOT 后一个实际 snapshot quiet frame 不扣血，随后 health=95，第 20 发唯一死亡，第 21 发死亡后请求没有新 DAMAGE/DEATH。服务端精确为 `accepted=21 rejected=0 duplicates=1 events_sent=42`，且 `send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=21 projectile_impacts=21 projectile_blocked=0 projectile_expired=0 projectile_errors=0`。

drop 未写入的变异退回首发 93 并 RED；即时命中变体得到 quiet_frames=0 并 RED；minimum 平方校验删除使 CLI 的 1e30 输入被接受并 RED。全部恢复后，旧 combat、旧 projectile、新 drop、CI 执行语义、CLI、命名与源码编码联合 **7/7 PASS**。联网与离线非 network trace 逐行一致。

macOS Snowflake 选择式本地注册由 30 增至 **31**；这只是配置/合同证据，不是远端执行。本回路是生产服务端 + 独立测试客户端，不是完整生产客户端。跨机、公网、实体平台、动态参考差分、弹丸实体/位置复制和客户端弹道预测仍未完成。

## 补充（2026-12-10）：BRPJ 弹丸复制基础的未接入边界

新增 `BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA=0x4023` 在该基础库切片时点只作唯一 id 保留，**当时没有生产 handler、Session 注册或 core_app 调用**。BRPJ/v1 固定 88 字节，严格表达远端弹丸 SPAWN/RETIRE 的参考出生字段和退役原因；既有 BRCF/BRCE、AUTH phase、registry 已有条目和 Snowflake pin 未修改。后续 producer 与独立 receiver 分别见以下各节。

独立 `break_projectile_replica` 库提供严格 codec 与固定容量单 owner 只读存储，直接测试 **10/10**、全部 fuzz **36/36**。这只是 source-derived + unit/fuzz 证据，不是真实 Session/网络 loopback 证据。可靠 spawn/BRCE 排序、背压、连接关闭/换代清理、生产 World/表现映射和客户端预测均需后续独立交付。

完整 CryNetwork/CryENGINE、生产弹丸复制、跨机和实体平台仍未完成；不得以本条目推断已经接入在线回路。


## 补充（2026-12-10）：BRPJ Session producer 与显式 outbound publisher

上节“没有 Session 注册”是 focused 基础库的历史边界。当前默认 registry 已定义 `BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA=0x4023`：BRPJ/v1 的 minimum/maximum 均为 1，`payload_limit=BREAK_PROJECTILE_WIRE_BYTES=88`，phase 为 `AUTHENTICATED`，duplicate policy 为 `IDEMPOTENT`；crypto 开/关的默认定义数为 **40/37**。`payload_limit` 只是 envelope 上限：87 字节 envelope 可接受，89 字节或错误版本拒绝；精确 88 字节和 canonical 语义仍由既有 BRPJ decoder 负责，没有对全局 envelope 加特例。registry 定义本身不等于存在接收 handler；该 producer 切片当时没有内置 BRPJ receive handler，后续独立 `break_projectile_session` 已提供真实接收 handler，见下节。

`BreakCombatSession` 现在提供显式 `break_combat_session_publish_projectile` 与 `break_combat_session_publish_projectile_all`。单播先校验 Session/reactor/event、已打开 recipient 和 level，再用真实 canonical encoder 生成局部 88 字节缓冲，经既有 `break_net_reactor_send` 以 0x4023/v1 发送。广播按 slot 顺序遍历调用时仍打开的接收者，返回 `BREAK_NET_SEND_OK` 的数量；单连接 CLOSED/OVERLOAD 不阻止后续接收者。参数、代、接收者或 canonical 校验失败返回 INVALID，不进入发送统计。

统计尾部新增独立的 `projectile_events_sent` 与 `projectile_send_failed`：前者只计 reactor 成功接受，后者只计实际 reactor 发送失败；既有 BRCE `events_sent/send_failed` 不混算。**`BREAK_NET_SEND_OK` 只表示 Snowflake-backed outbound queue 接受并拥有消息副本，不表示 socket 已写、对端确认或远端 store 已应用。**

真实 `BreakNetReactor` 测试直接轮询 outbound queue，覆盖单播/广播 recipient、slot 顺序、message id、v1、88 字节 canonical payload、解码字段、关闭接收者、256 项队列 OVERLOAD 和失败隔离。Task 1 最终 focused CTest **5/5（7.11 秒）**；Task 2 Session **33/33**、focused **3/3（0.02 秒）**；Task 3 Session **35/35**、focused **4/4（0.02 秒）**。这些是实现报告的既有 focused 结果，不是本切片的全量或 sanitizer 结果。

该 producer 切片时点的 core_app 尚未配置 `emit_projectile`，不会自动产生或广播新 BRPJ 流量；`break_combat` 在 Snowflake 构建中对 `break_projectile_replica` 的生产链接也不等于当时的 core_app 已接线。该 producer 切片未交付 BRPJ 接收或客户端 store 生命周期；后续独立 receiver 已交付这两项库级能力，见下节。远端实体/表现、位置/物理状态复制、预测与远端 Launch 仍未交付。该 producer 切片当时没有 BRPJ socket loopback、动态 Cry、跨机、实体平台、native/CI 通过证据；当前真实 BRPJ 回路见文末 2026-12-11 记录，不回溯提升本节证据等级。Task 4 完整本地门禁已实测 **652 项 = 648 PASS + 4 SKIP + 0 FAIL**。首轮验证提交 `1d2bb0b9b518ca434eb3315d160ab09500f050eb` 的三项最终 HEAD 合同通过并已 fast-forward 推送；首轮 CI 为 NOT RUN、PR 为无，最终完整 SHA 由最终远端核对记录。


## 补充（2026-12-10）：BRPJ 单上游 Session receiver 的真实接收语义

`break_projectile_session` 现为独立的 Snowflake-gated 生产源码库，公共 API 位于 `network/break_projectile_session.h`。每个 `BreakProjectileSession` 拥有一个真实 `BreakProjectileReplicaStore`，通过 `attach` 在 borrowed `BreakSessionManager` 上注册 0x4023 handler；一个 receiver 只服务一个认证上游，不引入多连接共享 store 或额外 inbound 队列。该库存在不代表 core_app 已集成。

`open` 只在已 attach、connection 非零且 manager 状态为 AUTHENTICATED 时成功，并且对象终身只能成功一次。close 要求当前匹配 key，成功后仅停止接收：store、绑定 key、事件/projectile 高水位和统计均保留，同 key 或不同 key 都不能 reopen。错误 key、未 open 和 close 后的消息由 receiver 记 REJECTED/rejected 并返回 false，不能修改镜像。manager 必须先于 receiver 销毁，或调用方必须保证永不再次 dispatch；随后由原 owner destroy receiver。非 owner destroy 为 REJECTED，不释放对象或 store。

真实 handler 在 Session logic/owner 路径同步执行 canonical decode 和 store apply。结果映射为：OK SPAWN/RETIRE 分别 spawned++/retired++ 并返回 true；STALE 仅 stale++ 并返回 true，表示无新效果的幂等处理；OVERLOAD 仅 overloaded++ 并返回 false，不覆盖旧槽；其它错误 rejected++ 并返回 false。`last_result` 记录 handler/rebaseline 结果，stats 提供五项 `u64` 计数。`break_projectile_session_store` 只返回 const borrowed store，调用方以既有 `get`/`active_count` 只读查询。

接收与拒绝必须按层解释：

- **transport replay**：相同 adapter/transport sequence 的重发由真实 manager 的 IDEMPOTENT 路径吞掉，receiver handler 不运行，stale 不增加。
- **event STALE**：同一事件改用新 sequence 后会到达 handler/store；重复或较低 event、旧/错误 level、未知或重复 RETIRE、退役后同 id SPAWN 均为 STALE，不推进镜像或 spawned/retired。
- **handler decode rejection**：通过 registry/phase 的截断和非 canonical 内容由真实 decoder 拒绝，记 INVALID/rejected、handler false、manager HANDLER_FAILED；已认证连接保持 AUTHENTICATED。测试覆盖全部 0..87 字节截断和七种字段变异，共 95 次，store 始终不变。
- **registry/phase rejection**：89 字节 over-limit 和 envelope version 2 在 handler 前使 manager INVALID/CLOSING；NEW phase 输入为 PHASE_REJECTED。它们不改变 receiver last_result/stats，fresh fixture 的 last_result 因而仍为初始 OK，不能计成 handler decode rejection。

容量与换代沿用真实 store：满容量 OVERLOAD 不覆盖旧记录，RETIRE 释放槽后允许新 projectile id。显式 rebaseline 只接受非零且不同的新 level，清活跃槽并重置代内 projectile 高水位，保留 event 高水位；新代仍须使用递增 event，旧代更高 event 也无效。同代/零代 rebaseline 分别 REJECTED/INVALID 且原子失败；成功不改变上游绑定或统计。

本项也收紧证据措辞：publisher 的 `BREAK_NET_SEND_OK` 只表示 outbound queue 接受并拥有消息副本；receiver handler true 只表示 OK 新效果或 STALE 幂等处理；remote presentation 需要另外的 World/实体/表现提交，当前完全没有实现。三者不能互相替代，handler adapter-event 注入尤其不是 BRPJ socket loopback。

实现提交为 `67b2586b90d438d757f8967466671f73052062b2` 和 `636fad7125f59f0c0207d5a5241196f826bcfdfa`。最终任务报告记录 receiver **10/10**、既有 replica **10/10**、focused CTest **5/5（0.02 秒）**；接受错误连接、STALE 错计 SPAWN、满容量覆盖、换代清 event 高水位、非 owner 释放和 RETIRE 补 owner 六项变异均实际 RED，并在精确恢复后 GREEN。新契约为 `CRY-NETWORK-PROJECTILE-RECEIVE-001`，证据只含 **source-derived + unit + real Session/store handler**。

截至该 receiver 切片，core_app/core_app_remote 仍未创建或管理 receiver，core_app 也没有设置 `emit_projectile`，且尚无 BRPJ socket loopback；这些当时边界由文末 2026-12-11 的真实回路记录收窄，但本节 `CRY-NETWORK-PROJECTILE-RECEIVE-001` 仍只保留原证据等级。远端实体/表现、位置/物理状态复制、预测和远端 Launch 仍未交付。该 receiver 切片的 whole-branch 终审及 `c57ed542` 的 NULL stats 修复复审已完成，无开放发现。本 receiver 的 focused **11/11**、全部 fuzz **36/36**、库级 sanitizer 和 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 的完整本地回归已实测；首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同已通过并 fast-forward 推送；首轮 CI=NOT RUN、PR=[]，最终状态提交不预写自身 SHA。既有其它切片的 652 项结果没有转记成本 receiver 的门禁收据。


## 补充（2026-12-11）：BRPJ 真实 socket 接收回路

`a74da4b0a72ec5652987f12d3177037c1e056010` 在不修改 Snowflake、不新增 CTest 的前提下接通既有生产服务端与独立测试客户端。core_app 仅在 projectile 模式设置 `emit_projectile/emit_projectile_user`，typed 回调使用显式 `break_combat_session_publish_projectile_all`；hitscan/default-off 不产生 BRPJ，`projectile_events_sent/projectile_send_failed` 均为零。生产 `network_combat_stats` 尾部现追加这两个真实 Session 计数，原字段和顺序不变。

独立客户端仍使用实际 TLS/AUTH-v2 socket、初始快照/健康和真实 welcome。它在首发现场请求前，以 welcome 的非零 session id 绑定真实 `BreakSessionManager` 与 `BreakProjectileSession`，open receiver 后才期待 BRPJ。每个实际 `0x4023` socket envelope 被转换为借用 payload 的 `BreakNetEvent`，同步交给 `break_session_manager_apply_adapter_event`，由真实 handler decoder/store apply 更新镜像；测试客户端不直接调用 store apply。manager 的本地认证推进只是独立测试适配，不是生产客户端 Session transport。

SPAWN 校验 owner、host=0、weapon=1、snapshot level、非零 projectile/event id 和保存请求的原始位置/方向分量；RETIRE 校验同一 projectile id 与 IMPACT。BRPJ 与 BRCE 共用严格递增的观察高水位，SHOT 还须匹配最近 SPAWN 的 transaction 且其 event id 更大。完成条件要求精确 spawned/retired、零 stale/rejected/overloaded 和真实 store active=0；raw socket close 后按 manager→receiver 顺序销毁。本切片没有新增 receiver 换代场景。

实际最终报告为：

- `combat-projectile`：`accepted=16`、`projectile_spawned=16`、`projectile_retired=16`、`projectile_active=0`、`protocol_errors=0`；服务端 `projectile_events_sent=32 projectile_send_failed=0`。
- `combat-projectile-drop`：`accepted=21`、`projectile_spawned=21`、`projectile_retired=21`、`projectile_active=0`、`protocol_errors=0`；服务端 `projectile_events_sent=42 projectile_send_failed=0`。

两者 stale/rejected/overloaded 均为零，既有伤害、唯一死亡、delayed hits、quiet frames、重复请求和离线 non-network trace 对比均保留。两条回路实现后为 **2/2 PASS（23.24 秒）**；主实现 focused **9/9 PASS（23.22 秒）**，controller 独立复验 **9/9 PASS（22.89 秒）**。省略 core_app 回调使两条回路因缺 BRPJ 而 RED，跳过 RETIRE 使两者 retired=0、active=1 而 RED；精确恢复后分别 **2/2 PASS（23.23/23.08 秒）**。

新 parity 条目为 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，证据是 **source-derived + unit + real production-server/independent-client loopback**；旧 SPAWN/SESSION/RECEIVE 条目的证据不因此升级。whole-branch 终审发现 RETIRE 前置顺序与 hitscan 计数漏洞，`bd6ba271` 修复后 scoped 复审均 ADDRESSED，无开放发现。本切片实测 focused **12/12**、全部 fuzz **36/36**、真实回路 ASan+UBSan/LSan **8/8**，以及 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 的完整本地回归。首轮验证提交 `aafc1ba113495a783349663e978b49e0938c8c1e` 的三项最终 HEAD 合同已通过并 fast-forward 推送；首轮 CI=NOT RUN、PR=[]，最终状态提交不预写自身 SHA；前序 receiver 的 653 项没有转记为本切片证据。它仍不是完整生产客户端，不包含远端实体/表现、位置/物理复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机或实体平台验收。


## 补充（2026-12-11）：BRPJ receiver 的快照换代与真实重连

实现提交 `949f408f3870cfefa07ecad950f3bb9a846e5077` 与 `07057c8ae93d0c2247280784d46aaa2db5b50567` 在上一真实 socket 回路之上增加专用生命周期验收，计划为 `44de7936`。新 CTest `test_core_app_network_combat_projectile_lifecycle` 使用 `core_app_projectile_lifecycle.scenario` 和独立 `test_core_app_net_client combat-projectile-lifecycle`，仍走生产 core_app 服务端与真实 TLS/AUTH-v2；本地 manager 认证适配没有变成生产客户端 transport，更不是生产客户端 receiver 集成。

snapshot 只有 decode/shape 成功且 level 变化时，才在覆盖旧值前 rebaseline 当前 receiver；同 level 不调用。真实 store 清活跃槽、重置代内 projectile 高水位并保留 event 高水位，失败不采用新 snapshot。scenario 保留 `500 level` 和 `1500 quit`，在原序列完成、active=0 后才换级，随后等待 25 个 fixture frames。因此本项不是在飞弹丸取消测试。

实际重连顺序为：完成当前弹丸并保存旧 session/event 高水位；关闭实际 raw socket；`projectile_receiver_disconnect` 恰好一次累计旧 spawned/retired 到 base，先清 request/spawn 有效标志，再按 manager→receiver 销毁。随后清 snapshot/health 有效性，重新 open/auth 并等待 fresh snapshot/health 与新 welcome。只有新 session id 实际非零且不同于旧 id，才以其创建新 manager/receiver 并完成一次性 open；旧对象和旧 connection key 不复用。最终成功报告为 base+current，最终清理不重复累计，统计失败诊断不再包装。

请求去重 sequence 继续全局递增到 **17→18**；新 kernel 的 projectile id 与 BRCE SHOT transaction 因同源于 `shot.fire.sequence` 而在新代为 **1→2**。event id 高水位不因换级或重连清零，这三个编号域不能混写。

真实 Linux loopback 最终客户端为 accepted=18、duplicates=1、DAMAGE/DEATH=17/1、health=86、dead=0、delayed_hits=17、quiet_frames=1、spawned/retired=18/18、active/stale/rejected/overloaded/protocol_errors=0、rebaselines=1、initializations=2。服务端 accepted=18、launched/impacts=18/18、BRCE/BRPJ events sent=36/36；rejected、send_failed、aspect/bind/tick、blocked/expired/projectile errors 和 projectile_send_failed 均为 0。两个真实 welcome 对应不同非零 session，双进程退出与离线 non-network trace 比较保留。

TDD 的首次真实新代 STALE RED 由 implementer 观察到，但原始 STALE 行未保留。parent 的受控 CI selection、no-rebaseline、retained-old-receiver 变异均另有原始 RED/恢复 GREEN 日志，位于未提交的 `build-baseline/projectile-lifecycle-tdd/`。implementer 报告计划精确 regex **11/11 PASS**；parent 另有生命周期 **1/1 PASS**。规格/质量评审在 Minor 修正后分别为 **SPEC PASS**、**QUALITY PASS**。

新 parity 条目为 `CRY-NETWORK-PROJECTILE-LIFECYCLE-001`，只含 **source-derived + unit/focused CTest + real production-server/independent-client Linux loopback**，不回溯提升 SPAWN/SESSION/RECEIVE/LOOPBACK。macOS Snowflake 选择式只配置 **32** 项注册覆盖，远端 macOS 未运行；parent 已实测 focused **13/13 PASS（24.00 秒）**、全部 fuzz **36/36 PASS（6.61 秒）**、ASan+UBSan/LSan **9/9 PASS（23.78 秒）**、TSan 直接 receiver/Session/replica **10/10、35/35、10/10**，no-tests `core_app` 构建通过；未过滤 CTest 实测 **654 项 = 650 PASS + 4 SKIP + 0 FAIL（375.29 秒）**，仓库合同 **3/3 PASS（3.51 秒）**；验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD 合同 **3/3 PASS（176.39 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA。在飞取消、跨连接旧包重放注入、完整生产客户端、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry 差分、跨机、实体平台/GPU 和全进程 Lua/core_app TSan 仍未交付或未验证，长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 补充（2026-12-11）：生产 remote client 的 canonical BRPJ 接收

实现提交 `f69bbbfa820c97c108abdbe3fbb451a3e7038658` 让正式 `core_app --connect --world-replication` 拥有并应用 `BreakProjectileSession`。对端是扩展后的 `test_core_app_remote_peer projectile` / `projectile_before_snapshot`，使用真实 TLS、CHALLENGE/AUTH-v2、SESW、CSNP、World full/ACK 和 canonical BRPJ。该拓扑是 **real production-client/canonical-test-peer Linux loopback**，不是 real production-server/production-client；生产 combat 服务端仍只有供开火端占用的一个连接 slot，完整生产组合留待双连接和独立开火端设计。

生产宿主在 welcome session 非零且已接受非零 CSNP level 后，才按当前 `accepted_level` 惰性创建单上游 manager/receiver。本地 bind/begin_auth/auth_succeeded 只把已完成的真实认证适配到 dispatch manager，不是第二次网络认证。成功 attach/bind/auth 后终身只 open 一次；CSNP 前输入明确 `protocol_errors++` 并 REJECTED。实际 socket envelope 的 message id/version/sequence/payload/size 形成同步 borrowed `BreakNetEvent`，经 manager adapter 调用真实 decoder/store；adapter false 或 last_result 非 OK 都进入拒绝/失败路径，decoder 重读只产生诊断 trace。

更高 CSNP 只有严格递增才进入换代：先完成既有 World rebaseline，再对存在的 projectile receiver rebaseline，随后才更新 accepted level 并回放 pending World。projectile store 清活跃槽、重置代内 projectile id 高水位但保留 event 高水位，active 必须为 0；同代不调用，receiver 不存在时不预创建，也不重开一次性对象。World/projectile 无跨资源回滚。target-limited run 不 close/reset receiver；销毁在 World/TLS/socket 清理前按 manager→receiver 顺序执行。无 receiver 的早期失败也走同一安全销毁边界。

九个新 stats 字段依次为 spawned、retired、stale、rejected、overloaded、active、level、initializations、rebaselines。前五个来自 Session stats，active 来自真实 store 查询，后三个由宿主维护；dispatch/rebaseline 后包括失败以及 run 收尾都刷新，公开 void getter 只复制已验证状态。最终 trace 在原 `entities` 后追加这九项，不改原 remote auth/world 字段或顺序。

专用 CTest `test_core_app_network_remote_projectile` 实测 **1/1 PASS**，双用例的实际结果为：

- 正常：peer/client 均 0；trace 顺序是 spawn(event=1,id=1,level=1,active=1) → retire(event=2,id=1,level=1,active=0) → projectile rebaseline(level=2,active=0) → spawn(event=3,id=1,level=2,active=1) → retire(event=4,id=1,level=2,active=0)。最终 `session=1 level=1 tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1`，以及 `projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1`。World 可见 level=1 与 projectile level=2 分离。
- 早期：peer=0、生产 CLI=2，最终 `applied=0 errors=1`，所有 projectile 计数、active、level、initializations、rebaselines 都为 0；旧实现的 CLOSED/errors=0 没有被当成正确拒绝。
- 两个用例都删除 port 文件。最后 clock request/reply 是 TLS/TCP 有序处理屏障，不是 BRPJ 应用层 ACK、重传或跨机证据。

夹具仅修正无关 World snapshot matcher：现有 `peer_send_full()` 使用内容 hash，本次实际 `snapshot=9089082597983675954`，故从字面量 1 改为 `[1-9][0-9]*` 非零匹配。所有 projectile 事件和统计以及其它原 stats 断言仍精确。TDD 证据为 CI registration 0/1→1/1、真实生产缺 dispatch 的 0/1 行为 RED→1/1 GREEN；省略 dispatch 与跳过 projectile rebaseline 两项生产变异分别因缺事件/统计、第二代 id=1 STALE 而 RED，SHA-256 恢复后均 1/1 GREEN。Tasks 1–2 focused 为 **16/16 PASS（28.27 秒）**。

新增 `CRY-NETWORK-REMOTE-PROJECTILE-001`，只允许 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**，不回溯提升任何旧条目。macOS Snowflake **33** 项只是选择式注册配置，远端未运行。whole-branch 评审无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 修复并复审关闭。parent 实测 focused **16/16（28.31 秒）**、fuzz **36/36（6.70 秒）**、ASan+UBSan/LSan **12/12（24.28 秒）**、TSan 直接库 **10/10 + 35/35 + 10/10** 和真实 remote projectile TSan **1/1**；两种 no-tests 及完整普通/显式 fuzz 构建通过。未过滤全量实测 **655 项 = 651 PASS + 4 SKIP + 0 FAIL（372.49 秒）**，全量后 no-tests 复建与仓库合同 **3/3 PASS（3.62 秒）** 通过；验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA；不得沿用前序切片的完整回归或远端数字。远端实体/表现、位置/物理状态复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机、实体平台/GPU 和全进程 Lua/core_app TSan 仍未交付或未验证。


## 补充（2026-12-11）：受控共享 User 的真实生产 BRPJ 组合回路

实现 `7b7661900861912e6099ef26fb64a12f3f33c34a`、Tasks 1–2 评审修复 `d18439fa52e8a43a67706595632912c1940c7867` 与最终 whole-branch 修复 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 对应 `test_core_app_network_remote_projectile_production`。专用 driver 并发真实生产 core_app 服务端、由既有 remote launcher 启动的正式 `core_app --connect --world-replication` 接收端，以及独立 `test_core_app_net_client combat-projectile-fire-only` 开火端。证据拓扑首次是 **real core_app production-server/production-client Linux loopback**；canonical peer 和独立测试客户端旧回路的证据等级保持不变。

`core_app_combat.c` 把 `BreakCombatSessionConfig.max_connections` 从 1 调为 2，并删除 scalar `runtime->connection` 的第二连接 guard、赋值、close 匹配/清理和 unbind 清理。两个连接有意共享 `runtime->user`，不是两个账号或两个独立 Actor；Session 继续提供每连接认证绑定、request replay/FIFO、独立 close 和按 slot fan-out，projectile/fire id 来自共享 kernel。close wrapper 只保留真实非 combat transport 所需的基础 null/zero guard，未恢复 scalar 状态，Session 生产实现不变。

直接双连接表征使用真实 fixture/authentication/deliver/pump/replica/close，证明相同 request sequence 不跨连接去重、两次发射 id 不同和单 key close 隔离，Session 最终 **36/36 PASS**。两处测试转录修正为传 `fixture.session`，并按 pump launch/advance damage 的实际时序断言 launch health=100。旧 combat 合同现在要求第二 open 成功、重复 open 和第三连接拒绝、关闭第一连接不影响第二连接；旧 transport 合同要求第二 session 保持 AUTHENTICATED。其它旧回路精确行为不变。

### clock-offset READY、fire-only 与 EOF

fire-only 在建立自己的连接之前，以 1 KiB 追加读取行缓冲、30 秒 deadline 等服务端 trace 中指定接收 session 的 `event=network_clock_offset` 且 `samples=4`。这只证明生产接收端在有序 TLS 流上已处理足够的早期消息，使 CSNP 先于 BRPJ；不是 BRPJ ACK、World-full 或通用 readiness API。

第二连接随后执行真实 TLS/AUTH-v2/welcome。客户端只用 `client_recv()` 解码并校验 CSNP，等待首个 snapshot 后实际推进 25 个 fixture frames，再复用 `combat_aim()` 和 canonical `combat_send()` 发送一次 BRCF。它不调用 `combat_process()`，不创建 AspectPeer 或 projectile receiver，BRPJ/BRCE/Aspect/World 均丢弃且不产生 receiver 统计；真正的 SPAWN/RETIRE 应用证据只来自生产 `core_app --connect`。

评审后，25 帧等待先检查 `frame_id >= first_frame`，实际回归 `100→99` 拒绝、`100→125` 接受，避免无符号下溢假绿。空 `SERVER_TRACE` 和零、负数、非数字、溢出 receiver session 都退出 2。

关闭路径先观察到 fire-only socket 的对端关闭/EOF并等待 server `runtime_stopped`，然后由 `wait_launcher_eof()` 使用既有 `poll()`/`read()`、EINTR 处理和 30 秒 deadline 直接 drain launcher stdin 到真实 EOF。服务端停止本身不证明中间 launcher 已写最终状态；只有 EOF 才证明其已退出并关闭 stdout。driver 要求最终 `launcher_eof=1`，没有 sleep、无界 read 或删除原关闭断言。

### 实际 RED、事件和双份统计

旧合同的预期 RED 为 Session 通过、combat 第二 open=false、transport 第二 session=CLOSING，总体 **1/3 PASS**；断言后清理级联没有被计为额外生产缺陷。有效旧生产 RED 中 server=0、生产 receiver=0、fire-only=1，接收端四样本 clock-offset 已出现，两个 session authenticated 但第二连接无 welcome；`fire_only session=0 fire_sent=0 closed=1 protocol_errors=1`，server welcomes=1，combat accepted/events/launched/impacts/BRPJ sent 均为 0，生产 receiver 无 BRPJ。更早的 receiver SIGPIPE 尝试只导致测试等待修正，没有放宽断言。

GREEN 前只把 fire-only trace poll 暂停从 20 ms 调为 1 ms，使 shooter 在移动离开有效区域前发射，保留 event 4 与 impact 断言；另以基础 null/zero guard 修复真实非 combat close 崩溃。最终评审又关闭 launcher EOF 竞态，未以调度运气求绿。

最终生产接收端 session=1，fire-only session=2，两个不同 session 均 authenticated/welcomed。事件严格为 BRPJ SPAWN `event_id=1 projectile=1 level=1 active=1`、BRCE SHOT event=2、BRCE DAMAGE event=3、BRPJ RETIRE `event_id=4 projectile=1 level=1 active=0`。

- 服务端：`opened=2 closed=2 authenticated=2 session_welcomes_sent=2`；`accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0`；`projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`；aspect/bind/tick、blocked/expired/projectile errors 均为 0。
- 生产接收端：`errors=0`，World `applied=acks` 且大于 0；`spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`。
- fire-only：`session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`，不报告 receiver stats。

BRCE `events_sent=4` 与 BRPJ `projectile_events_sent=4` 是两个当前接收者各两份事件的精确双份计数。临时把容量改回 1 或恢复 scalar guard 都使直接/transport/production RED（各 3/4 failed），恢复后各 4/4 GREEN；临时让 BRPJ 广播在首个成功发送后 break 使 `projectile_events_sent=2` 并 RED，恢复后 production+Session 2/2 GREEN。三项均通过 SHA-256 确认精确恢复。

CI 执行语义在 workflow 缺新测试和 34 计数时先 RED，配置后 GREEN；macOS Snowflake **34** 项只表示选择配置。初始精确 focused **17/17 PASS（29.28 秒）** 属于评审修复前；后续评审的 launcher EOF Important、frame 下溢和空路径 Minor 均先 RED 后修复，skip-EOF 变异以 `launcher_eof=0` RED，恢复后 1/1 GREEN。错误 PSK 路径实测 server/receiver 正常退出、fire-only=1 且 `launcher_eof=1`。覆盖评审修复的后续回归为 **8/8 PASS（22.75 秒）**，不是初始 17/17 的替代数字或 Task 3 复跑。

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，只含 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE 或 REMOTE-PROJECTILE。共享 User 不是通用多人身份，fire-only 不是接收端；该 BRPJ 生产组合切片时点的生产客户端仍未接入 BRCF/BRCE/Aspect 战斗处理。后续窄 BRCE 接收只改变其中的 BRCE 历史边界，见文末记录；远端实体/表现、位置/物理复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机和实体平台/GPU 仍未交付或未验证，长期 CryENGINE parity 继续 active。

### Task 3 最终评审与网络门禁

最终 whole-branch 评审无 Critical/Important；null-open、非 EOF 分类、peer-close 措辞三个 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped reviewer 全部 ADDRESSED，无残余发现。null-open 的实际 SIGSEGV 由最小 null guard 关闭；非 EOF poll/read/TLS/协议失败现在计 `protocol_errors`，不再被当作正常关闭，真实 EOF 仍得到 `session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。文档关闭顺序保持 peer close/EOF observed → server stop → launcher EOF → local `client_close()`。

最终代码 direct/production/remote **6/6 PASS（7.17 秒）**，精确 17 项 focused **17/17 PASS（29.57 秒）**。此前 17/17（29.28 秒）与 8/8（22.75 秒）仍是独立历史运行。fuzz-final **36/36 PASS（6.71 秒）**；ASan+UBSan/LSan **13/13 PASS（23.95 秒）**，无 sanitizer/leak 诊断。

直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**；canonical production-client/canonical-peer `test_core_app_network_remote_projectile` **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan **NOT RUN（无通过证据）**：既有 GCC 16 树和新 Clang 23.1.6 树均在 server Lua `longjmp` 报 `can't find longjmp buf`、exit 66，receiver READY 尚未达到。证据为 `build-combat-tsan/production-loopback-final/05-remote-ctest.log` 和 `build-baseline/production-loopback-final/06-clang-tsan-production.log`。这是已知 Fedora/glibc 全进程边界，不是 BRPJ 断言失败、SKIP 或 PASS；不能宣称所有本地 sanitizer 或全进程 Lua/core_app 通过。

两种 no-tests、完整普通构建和显式 fuzz targets 通过，仅有既有 Lua `tmpnam` 警告；默认 no-tests 在全量后复建成功。未过滤 CTest 实测 **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**；SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。仓库命名/源码编码/CI 语义 **3/3 PASS（3.60 秒）**，`git diff --check` 通过。

首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的 crash-build/contract-compat/CTest-config **3/3 PASS（166.44 秒）**，原始日志为 `build-baseline/production-loopback-final/14-final-head-contract-11883279.log`。推送前远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 是本地祖先且工作区干净；fast-forward 后远端为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`，无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。macOS Snowflake 34 项只是选择配置。

最终状态事务正在执行：最终状态提交不预写自身 SHA，必须在该提交重跑同一 crash-build/contract-compat/CTest-config 三项合同后再 fast-forward；最终 SHA 只由最终 `ls-remote` 和交付回复记录。


## 补充（2026-12-11）：真实生产 BRPJ 组合的 quiescent 两代两发

实现提交 `75c9bb3291e17d5f9ef34c8768afd0cadae84320` 对应新 `test_core_app_network_remote_projectile_production_reload`。本节的实现、初始 RED 与变异证据来自 Tasks 1–2 报告；后续 final-code 门禁采用 controller 提供的实际结果和原始日志，本次文档同步未重跑测试。它不回溯改变上节单发 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，也不把 canonical-peer 或 independent-client 的旧拓扑合并成新结论。

### 实际拓扑与双发换代屏障

driver 复用既有生产 core_app 服务端、经 remote launcher 启动的正式 `core_app --connect --world-replication` 接收端和独立 `test_core_app_net_client combat-projectile-fire-only-reload`，沿用 `core_app_projectile_lifecycle.scenario` 并使用自己的 WORK_DIR。两个连接继续共享同一 `runtime->user`，不是不同账号到不同 Actor 的通用多人身份。最终提交仅改 `test_core_app_net_client.c`、production CMake driver、`engine/CMakeLists.txt`、CI 执行语义和 `.github/workflows/ci.yml`；**生产代码、wire、公共 API 和生产 CLI 均无变化**。

fire-only 在接收端 clock-offset `samples=4` READY、真实 TLS/AUTH-v2/welcome 和 level-1 初始 25 帧后发送 request sequence=1。随后 `combat_fire_only_wait_retire()` 用 30 秒 deadline、既有 `client_recv()` 与 snapshot processor 只解码寻找 canonical RETIRE(projectile=1,level=1)。它不创建 manager/store/receiver、不调用 `projectile_process()`、不应用 replica 事件、不生成 receiver stats；RETIRE 只是调度完成屏障，不是接收端证据。level 2 若先于首发 RETIRE 到达即 protocol error，不能改写成在飞取消。

首发 RETIRE 后才以 snapshot-only 循环接受 level 2；该代首个 snapshot 建立新的 `first_frame`，再等待该代 25 个实际 fixture frames，不能跨代相减 frame。随后发送 request sequence=2 并等待 level-2 RETIRE，最后保持 peer EOF → server `runtime_stopped` → launcher EOF。新 kernel 每代的 fire/projectile/BRCE transaction 从 1 开始，故两代 projectile id 都是 1；它与每连接 request sequence=1→2 是不同编号域。

### 实际事件、统计与初始 RED

原 production 单发与新 reload integration 实测 **2/2 PASS**。生产接收端严格观察到：

```text
spawn event_id=1 projectile=1 level=1 active=1
retire event_id=4 projectile=1 level=1 active=0
projectile_rebaseline level=2 active=0
spawn event_id=5 projectile=1 level=2 active=1
retire event_id=8 projectile=1 level=2 active=0
```

最终生产 stats 为 `session=1 level=2`、本次观察到 `applied=203 acks=203`、`rebased=1 need_full=0 errors=0`、`projectile_spawned=2 projectile_retired=2`、stale/rejected/overloaded/active=0、`projectile_level=2 projectile_initializations=1 projectile_rebaselines=1`。driver 捕获实际 applied/acks 并要求相等且至少为 2；**203 仅是观测值，不是固定 expected 常量**。

服务端 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2`，combat 精确为 `accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 各 8 是两代 × 两个当前接收者各一份的双份发送计数，不代表生产 receiver 重复应用。fire trace 含真实 session-2 welcome，fire report 精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`；三进程正常返回 0。

作为证据的初始 RED 让 reload driver 暂选原 `combat-projectile-fire-only`。单发真实完成并正常关闭：`fire_only session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`；server、生产 receiver 和 fire-only 均先返回 0。server 只有 accepted=1/events=4/launch=1/impact=1；生产端只有 level-1 event 1/4，随后 rebaseline 到 level 2，没有 event 5/8，最终 spawned/retired=1/1，因而新最终 receiver stats 断言 RED。两个较早 `protocol_errors=1` 的初步运行未满足正常关闭基线，未用作 qualifying RED。CI 执行语义另因 workflow 缺新测试且两个计数仍为 34 先 RED，只更新选择并改 35 后 GREEN；macOS Snowflake 35 项仍只是配置。

### 四项变异、评审和证据边界

1. 只短路第二次 `combat_send()`：`fire_only_two_requests` 与正常关闭检查 RED，`fire_sent=1`；server accepted/events/launched/impacts=1/4/1/1，生产无 event 5/8、最终 1/1。
2. 只删除 unbind 和 generation-change bind 两处 `combat_keys` reset，保留其它换代簿记：`fire_sent=2` 但第二 RETIRE RED，server `accepted=1 rejected=1`、只有四事件及一次 launch/impact，生产无 event 5/8。先做的 bind-only `memset` 删除因 unbind 已清 key 而 GREEN，只是校准，不算要求变异。
3. 只短路 `core_app_remote.c` 的 `break_projectile_session_rebaseline()`：fire-only 两发及 RETIRE 均完成，生产 receiver 将 level-2 id=1 判 STALE，`projectile_stale=1 errors=1`、退出 REJECTED，无已应用 event 5/8、最终 1/1。
4. 只删除 `break_projectile_replica_rebaseline()` 的 `largest_projectile_id=0`：server accepted=2、launch/impact=2/2，生产 receiver 仍将第二代 id=1 判 STALE，`projectile_stale=1 errors=1`、退出 REJECTED，直接证明 restart-at-1 断言的区分能力。

每项均以 SHA-256 检查精确恢复，并在下一项前取得 reload **1/1 GREEN**；最终没有临时生产变异残留。Task 2 当时精确 focused **18/18 PASS**，直接 CLI 空 trace/零 session/usage 检查均退出 2；这些不是 Task 3 focused 复跑。Tasks 1–2 任务级评审为 **spec compliant + quality Approved，无 findings**。

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001`，证据严格为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级任何旧条目。

Task 3 Steps 1–3 已完成：final whole-branch 独立评审 **Ready=Yes，zero Critical/Important/Minor**；精确 focused **18/18 PASS（28.44 秒）**，见 `build-baseline/production-reload-final/01-focused.log`；fuzz-final **36/36 PASS（6.58 秒）**，见同目录 `02-fuzz.log`；ASan+UBSan/LSan **14/14 PASS（25.13 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`。

直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**，原始日志位于 `build-combat-tsan/production-reload-final/`。默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。默认 no-tests `core_app` 在全量后复建成功，见 `build-baseline/production-reload-final/09-no-tests-after-full.log`；Snowflake-enabled no-tests 此前已通过。

未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，见 `build-baseline/production-reload-final/07-full-ctest.log`。SKIP 为 `test_d3d12_dependency_gate` 与 `test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported` 三个 core_app NM 能力合同，不计 PASS。仓库 naming/source-encoding/CI semantics **3/3 PASS（3.58 秒）**，见 `build-baseline/production-reload-final/08-repo-contracts.log`。

首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，原始日志为 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 是本地祖先且工作区干净；fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`，无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不预写自身 SHA，必须在该提交重跑同一 crash-build/contract-compat/CTest-config 三项合同后再 fast-forward；最终 SHA 只由最终 `ls-remote` 和交付回复记录。macOS 35 只是配置。

真实 production reload 的 full-process TSan 为 **NOT RUN（无通过证据）**：已知 Lua `longjmp` 边界仍存在，未为制造失败而重跑，绝不记成 PASS 或外推为全进程 Lua/core_app TSan。共享 User、该 reload 切片当时的生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、远端 Launch、位置/物理复制、预测、在飞取消、自动重连、跨连接旧包注入、BRPJ ACK/重试、late-join、动态 Cry、跨机和实体平台/GPU 的历史边界不因本段改变；后续窄 BRCE 接收另见文末，不回溯升级本条目的证据，长期 CryENGINE parity 继续 active。


## 补充（2026-12-11）：真实生产 BRPJ 组合的首发在飞换级

实现提交 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1` 对应新 `test_core_app_network_remote_projectile_production_inflight`。本节的实现、初始 RED 与变异证据来自同切片 Tasks 1–2 报告及其原始日志；后续 final-code 门禁采用实际 final 日志，本次文档更新未重跑测试。它不回溯改变上节 quiescent reload 或任何旧拓扑的证据等级。

### 实际拓扑与 frame-450 在飞屏障

driver 复用生产 core_app 服务端、经 remote launcher 启动的正式 `core_app --connect --world-replication` 接收端和独立 `test_core_app_net_client combat-projectile-fire-only-inflight`，沿用 `core_app_projectile_lifecycle.scenario` 并使用自己的 WORK_DIR。两个连接继续共享同一 `runtime->user`，不是不同账号到不同 Actor 的通用多人身份。提交只改测试、production CMake driver、CTest 注册和 CI 选择；**生产代码、wire、公共 API 和生产 CLI 均无变化**。原单发与 RELOAD 的模式、scenario、WORK_DIR、事件及统计断言保持，INFLIGHT 与 RELOAD 互斥。

fire-only 在接收端 clock-offset READY、真实 TLS/AUTH-v2/welcome 和 level-1 初始 25 帧后，以实际 CSNP 等待 `level=1 && frame_id>=450`，再发送 request sequence=1；该条件调度不使用固定 sleep。随后 `combat_fire_only_wait_first_spawn()` 必须实际解码 canonical BRPJ SPAWN `event_id=1 projectile=1 level=1`，只写 socket 不算弹丸存在。level 2 若在该 SPAWN 前到达，或任何 level-1 RETIRE 在换级前到达，都立即失败。

首发 SPAWN 后才接受 level 2；该代首个 snapshot 建立新的局部 `first_frame` 并等待 25 个实际 fixture frames，再发 request sequence=2、等待 level-2/projectile-1 RETIRE。fire-only 不创建或应用 manager/store/receiver、不调用 `projectile_process()`、不产生 receiver stats，SPAWN/RETIRE decode 只控制时序；生产 `core_app --connect` 是唯一接收证据。新 kernel 每代 projectile id/BRCE transaction 从 1 开始，与 request sequence=1→2 是不同编号域。最后保持 peer EOF → server `runtime_stopped` → launcher EOF，仅两次真实发送及全部检查成功才正常关闭。

### 实际事件、统计与同容量 pending 证明

生产接收端严格观察到：

```text
spawn event_id=1 projectile=1 level=1 active=1
projectile_rebaseline level=2 active=0
spawn event_id=3 projectile=1 level=2 active=1
retire event_id=6 projectile=1 level=2 active=0
```

rebaseline 前没有旧代 RETIRE。共享 Session 的权威事件依次为 BRPJ SPAWN=1、BRCE SHOT=2、BRPJ SPAWN=3、BRCE SHOT=4、BRCE DAMAGE=5、BRPJ RETIRE/IMPACT=6。旧 domain/pending 清槽不执行完成回调；生产 receiver 清活跃槽、重置代内 projectile 高水位并保留 event 高水位。

最终生产 stats 为 `session=1 level=2`、本次 observed `applied=219 acks=219`、`rebased=1 need_full=0 errors=0`、`projectile_spawned=2 projectile_retired=1`、stale/rejected/overloaded/active=0、`projectile_level=2 projectile_initializations=1 projectile_rebaselines=1`。driver 捕获实际 applied/acks 并要求相等且至少为 2；**219 仅是观测值，不是固定 expected 常量**。

服务端 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2`，combat 精确为 `accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=6 projectile_send_failed=0`。BRCE/BRPJ 各 6 是三条对应事件 × 两个当前接收者的双份发送计数，不代表生产 receiver 重复应用。fire trace 含真实 session-2 welcome，fire report 精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`；三进程正常返回 0，port 文件清理由 driver 检查。

直接 `projectile_replica_new_kernel_can_restart_projectile_ids` 把 replacement projectile domain 容量从 2 收紧为 1，第二发仍成功 launch 为 projectile 1，直接证明同容量下旧 pending 槽已释放。加强前的直接基线同样通过；这表征既有正确所有权，不是生产缺陷修复。

### qualifying RED、四项变异与验证边界

有效旧行为 RED 暂让 INFLIGHT driver 选择既有 `combat-projectile-fire-only-reload`，不是 unknown CLI、构建失败或提前退出。三进程均先返回 0，旧行为实际产生 level-1 SPAWN=1/RETIRE=4，level-2 SPAWN=5/RETIRE=8，receiver spawned/retired=2/2，server accepted=2/events=8/launched=2/impacts=2/BRPJ=8，最终由 INFLIGHT receiver stats 断言 RED。证据为 `build-baseline/inflight-evidence/initial-behavioral-red-attempt2.log` 与 `behavioral-red/`。更早 `initial-behavioral-red.log` 的暂存 attempt 虽完成两发，但 fire-only 记录 receive failure；**当时根因未确立（后续证据见文末）**，不作为 qualifying RED，没有代码改动掩盖它，也不声称已修复。 unchanged RELOAD comparison 通过，随后同一临时 dispatch 重跑取得上述有效 RED。

四项独立生产变异均实际 RED，且没有改断言求绿：

1. 删除 receiver rebaseline 的清活跃槽 `memset`：直接 `test_break_projectile_replica` 的 active=0 检查 RED，生产 transition 留下 `projectile_active=1`；恢复后 INFLIGHT+replica **2/2 GREEN**。
2. 在旧代 unbind/clear 对已用 pending 槽额外发 canonical RETIRE：旧代 event=3 在第二发前被 `fire_only_inflight_second_level_without_first_retire` 拒绝，server 只 accepted=1/events=2/launched=1；随后 receiver SIGPIPE 是 fire-only 退出后的次级现象，不替代旧 RETIRE 根因。精确移除后 INFLIGHT **1/1 GREEN**。
3. 删除 replica rebaseline 的 `largest_projectile_id=0`：第二代 id=1 被判 STALE，生产 spawned/retired=1/0、stale/errors=1/1；server 与 fire-only 仍完成第二发。恢复后 INFLIGHT **1/1 GREEN**。
4. 删除 transport 换级 unbind/bind 两处 combat key reset：第二请求 rejected，server accepted/rejected=1/1，仅一代 launch，第二 RETIRE 失败，receiver 一 spawn/no retire。恢复后 INFLIGHT **1/1 GREEN**。

所有恢复均核对 SHA-256，最终四个 before-file hash 通过且生产文件 diff 为空。Tasks 1–2 integration/direct **4/4 PASS**、变异恢复后的精确 focused **19/19 PASS**，原始总日志分别为 `initial-green.log` 与 `focused-final.log`。任务级评审为 **spec compliant + quality Approved，无 findings**；这不是 Task 3 whole-branch 或 focused 复跑。CI 执行语义先因 workflow 缺 INFLIGHT 与 36 计数 RED，更新 35→36 后 GREEN；macOS Snowflake 36 项只是选择配置。

新增 `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001`，证据严格为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级任何旧条目。

Task 3 Step 1 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 精确 19 项 focused 复跑 **19/19 PASS（28.61 秒）**，见 `build-baseline/inflight-final/01-focused.log`；fuzz-final **36/36 PASS（6.60 秒）**，见 `build-baseline/inflight-final/02-fuzz.log`。ASan+UBSan/LSan **15/15 PASS（24.71 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`。

直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**，原始日志位于 `build-combat-tsan/inflight-final/`。默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。

Step 3 首轮完整 **658** 项实际 **3 FAIL**；修正后的复跑以最终记录为准。**658 = 654 PASS + 4 个既有 SKIP + 0 FAIL** 仍为 projection，不是实测完成结果，SKIP 不计 PASS。仓库合同、文档 commits、最终 HEAD 合同和远端交付均为 **PENDING**，Steps 3–6 未完成，不转录前一切片数字。macOS Snowflake 36 项只是选择配置。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界为 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不记作 PASS 或外推为全进程 Lua/core_app TSan。

该 INFLIGHT 切片不交付通用取消协议、自动重连、通用多人身份、当时的生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、远端 Launch、位置/物理复制、预测、跨连接旧包注入、BRPJ ACK/重试、late-join、动态 Cry、跨机或实体平台/GPU；后续窄 BRCE 接收不回溯改变这一切片边界，当前状态见下文，长期 CryENGINE parity 继续 active。


## 追加：网络生产组合门禁修正（2026-12-11）

首轮完整 658 项为 **3 FAIL**，第二轮为 **1 FAIL**；没有把串行重试当作通过。随后定位并修正测试客户端的停止后 `ECONNRESET` 分类、预测旧 90-tick 终点竞态、同 tick 等待匹配指纹，以及旧 tick 的实际保留前驱/fresh-World 前提。真实 RST、错误指纹和旧 revision 仍按边界拒绝；没有生产源码或 Snowflake 改动。错误的容量/FULL-retry 方案已撤回。

修正后并行压力 **60/60 轮 PASS（114.52 秒）**，focused **19/19 PASS（24.60 秒）**，fuzz **36/36 PASS（6.55 秒）**，ASan+UBSan/LSan **16/16 PASS（26.58 秒）**。最新 scoped 独立评审 **Ready=Yes，零 Critical/Important/Minor**。完整日志与 RED/撤回证据见 `docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md` 末节及 `docs/design/client_prediction.md` §12。最终未过滤全量实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**（`20-full-final-code.log`），修正提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`；首轮文档提交与最终 HEAD 合同 **3/3 PASS（185.70 秒）**；fast-forward 远端为 `1523f33649054c2918113fad1d56277909e44304`，Actions **NOT RUN**、PR=`[]`，最终状态事务见状态页；生产 INFLIGHT full-process TSan 继续 NOT RUN。

## 补充（2026-12-11）：生产 remote client 的 canonical BRCE 接收

实现提交为 `22131d34289b30d6014192ca03441c33416de4c0`、`723444ce1497fd3fa152c9ae75bd7f183cb35d10`，评审修复为 `64ff9290f68243310d740c35061bb6fa8f3a34b1`。BRCF/BRCE/BRPJ wire、消息 id、registry phase 和 Snowflake pin 均未改变；正式 `core_app --connect --world-replication` 继续使用既有 Snowflake socket/poller/TLS/buffer。`test_core_app_net_client` 仍只是生产组合里的 fire-only 触发端，不是生产接收端。

### 协议、幂等与错误边界

remote 在 welcome session 非零且已接受非零 CSNP 后才处理 BRCE；pre-CSNP 为 REJECTED 并计一次 protocol error，错误 outer version 或 canonical decode 失败为 INVALID 并计一次 protocol error。旧 level 为 STALE，其它 level/身份/事务/状态或同号异内容失败为 REJECTED；低 event id 拒绝，BRCE 自身跳号允许。只有最新 event id 且 80 字节 canonical 内容完全相同的重放返回 OK、duplicate+1，不重复 kind 计数、健康迁移或业务 trace。所有失败在业务镜像提交前发生；提交后的 trace 写失败返回 FAILED、不增加 protocol error，也不回滚健康。

固定 source/target 来自既有 handle `{1,1}`/`{2,1}` 的 `break_aspect_aoi_id`。SHOT 只累计通知，DAMAGE 采用严格事务/健康进度，DEATH 与 REVIVE 分别提交权威 dead 状态；客户端不重新计算伤害或自行复活。更高 CSNP 先完成 World 与 projectile rebaseline，再使 combat 当前代健康无效，最后更新 accepted level/replay pending World；累计计数和 event 高水位保留。公开 `CoreAppRemoteStats` 尾部十一项和只读 `core_app_remote_combat_state()` 暴露实际观察结果，初始状态没有伪造 target=100 健康。

### 两种真实拓扑不得混写

**real production-client/canonical-test-peer Linux loopback：** `test_core_app_network_remote_combat` 驱动 canonical `test_core_app_remote_peer` 和真实生产 CLI。正常顺序为 SHOT event=1、DAMAGE=2 health=93、最新 DAMAGE 完全相同重放、致死 DAMAGE=3、DEATH=4、REVIVE=5、level 2 rebaseline、DAMAGE=6 health=93；最终 shots/damage/death/revive/duplicates/highwater=`1/3/1/1/1/6`，target=4294967298、level=2、health=93、dead=0、valid=1，BRPJ 统计全零。早期用例 CLI=2、applied=0/errors=1、战斗字段全零；同号冲突 CLI=2、applied=1/errors=1、damage=1/highwater=1、health=93，不存在已提交 health=92。组件 trace-failure 用例两次 run 都 FAILED，stats 与公开查询均保留 health=93、valid=1 且 errors=0。

**real core_app production-server/production-client Linux loopback：** 既有三进程 production、quiescent reload 和 inflight 驱动真实生产 core_app 服务端、正式 `core_app --connect` 接收端及独立 fire-only 端。单发实际接收 SHOT=2/DAMAGE=3，shots/damage/highwater=`1/1/3`；reload 两代均接收 SHOT/DAMAGE，为 `2/2/7`；inflight 拒绝旧代 DAMAGE，为 `2/1/5`。三者 target=4294967298、最终新代 health=93/valid=1，death/revive/duplicates=0。这里只有真实生产服务端 SHOT/DAMAGE 证据；DEATH/REVIVE 仅属于上面的直接/canonical 证据。

### 实测记录与剩余边界

Task 1 直接 RED 为 1/10 PASS、GREEN 为 10/10；Task 2 旧生产 canonical 与真实单发均行为 RED。五项变异（不 apply、换代保留 valid、删除最新重放分支、允许重复 DEATH、放宽 DAMAGE transaction）均 RED、精确恢复并 GREEN。首次 combined 8/10 的 reload/inflight 失败来自测试 oracle 把新代 transaction=1 错写为 2，仅改四个 fixture 字符串后定向 2/2 GREEN。最终 Task 2 focused **10/10 PASS（5.67 秒）**，原始日志为 `build-baseline/task-2-evidence/final-green.log`；评审 varargs 修复后 canonical+auth **2/2 PASS（5.73 秒）**，见同目录 `fix-round1-tests.log`。Task 1 日志在 `build-baseline/remote-combat-task1-*`，五项变异日志/hash 在同目录 `mutation1-*` 至 `mutation5-*`。本次文档同步未重跑。

新合同为 `CRY-NETWORK-REMOTE-COMBAT-001`，不回溯升级旧 parity 条目。macOS Snowflake 选择式配置为 **37**，不是远端执行。生产 BRCF、战斗 Aspect、通用身份、真实远端 Actor 表现和动态 Cry 仍开放；whole-branch 最终评审与 Task 3 final-code 门禁见下文新鲜记录，验证提交的最终 HEAD 合同由 Task 3 report 记录。首轮 Step 5 已普通 fast-forward 至 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 post-push `ls-remote` 确认；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。最终状态 HEAD 不预写自身 SHA，须重跑三项合同后再由 controller fast-forward，后续 Step 6 交付 PENDING。生产三进程 full-process Lua/core_app TSan 继续 NOT RUN，长期精确 CryENGINE parity 继续 active。


### BRCE 最终评审与 final-code 网络门禁（2026-12-11）

agent-787 的 scoped 复审确认三项发现全部 **ADDRESSED**、无新破坏，deferred Minor 已解决。wrong outer version、79 字节截断、尾随零字节和非法 canonical 字段均由真实生产 `core_app --connect` 与组件 driver 覆盖；尾随零字节由既有 envelope/registry 上限提前拒绝，未改 registry。早期/无效用例显式禁止业务 trace，受控 decode-guard 变异取得 RED、SHA-256 恢复并 GREEN。`combat_trace_failure` 仍仅为组件证据，不冒充生产 CLI 证据。

在代码 HEAD `750b1d321b810f8b89e9162b847fc1eb33055986` 上重新实测：精确 focused **10/10 PASS（5.60 秒）**、全部 fuzz **36/36 PASS（6.64 秒）**、ASan+UBSan/LSan **19/19 PASS（26.75 秒）**且无诊断；直接 TSan mirror/projectile Session/combat Session/replica 为 **10/10、10/10、36/36、10/10**，canonical remote-combat TSan **1/1 PASS（1.06 秒）**且无诊断。生产三进程 full-process Lua/core_app TSan 为 NOT RUN，未为制造失败而运行。

默认和 Snowflake-enabled no-tests、完整普通构建、全部显式 fuzz targets 均通过。首轮完整 660 项只有命名合同因原规格用词失败（655 PASS+4 SKIP+1 FAIL，377.74 秒）；一词文档修正及 1/1 覆盖 GREEN 后，未过滤复跑为 **660 total = 656 执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**。全量后 no-tests 通过，仓库 naming/source-encoding/CI semantics **3/3 PASS（3.54 秒）**。

原始日志根为 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`；逐命令、首轮/复跑区别和构建规则陈旧诊断见规格 §11 与 Task 3 report。验证提交 SHA 和最终 HEAD 合同结果只在实际产生后写入该 report。首轮 Step 5 已到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 确认，CI NOT RUN、PR=`[]`；Step 6 最终状态 HEAD 不预写自身 SHA 或声称已推送，其合同和后续 fast-forward 按实际结果记录。


## 补充（2026-12-11）：生产 remote client 的 combat Aspect 接收与 BRCE 收敛

实现提交为 `48ab8edd3238e59a2e372012d25f7c250ee88d02`、`796b1ece81a9766d018857b5e706c43281c88059`，计划容量校正为 `8108073ec288a4415a1c780f3818253a5d020123`，Task 2 评审修复为 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce`。BRFG/BRA1/BRCE wire、消息 id、registry phase 和 Snowflake pin 未改变。本节转录任务报告和现有日志，本次文档同步未重跑。

### receiver、schema 与 drain

正式 `CoreAppRemoteClient` 拥有独立、惰性的 `CoreAppRemoteAspectReceiver`。它集中拥有固定 8-schema `BreakAspectStore`、receive-only `BreakAspectSession`/bridge 和独立 `BreakSessionManager`；没有额外 socket 或第二次密码学认证。store 为 **3 slots**（保留 index 0）而非错误的两槽，逻辑对象仍只有 User `{1,1}` 和 Chaser `{2,1}`。schema 1/2/6=U32、3/4/5=F32、7=I32、8=U32；首片 base 必须等于其 canonical hash，非当前 combat 8-schema 明确拒绝。

首个合法非零 CSNP 前 BRFG 为 REJECTED 且一个协议错误，不创建 receiver；World-only 不分配。初始化严格 decode BRFG、校验 base、创建 store/session/manager 并完成本地认证适配/open，失败反向清理。实际 envelope 以同步 borrowed payload 经 manager 和 bridge 重组，owner 用 `break_aspect_session_drain(session,1)` 逐条 drain 至当前输入 completion 排空；生产代码不直接 apply store。adapter/bridge 错误为 INVALID，BRA1 apply rejected 增量为 REJECTED，公开投影不提交失败记录。

`break_aspect_object_record_epoch()` 返回已应用记录的 epoch，与本地 value revision 不同。只有 Chaser record epoch 严格前进才读取 Aspect 7/8、更新 health/flags/valid 并把完成本次输入的 envelope sequence 记为 observed sequence；User-only、同记录和 duplicate 不移动目标投影。缺 7/8、typed get 失败、DORMANT/DESTROY 使当前投影 invalid。公开只读 `core_app_remote_aspect_state()` 和 `CoreAppRemoteStats` 尾部十六项反映真实接收状态；无 receiver/BRCE-only 的新字段保持零。

### BRCE/Aspect 收敛与换代

两条通道不互相写入。只有新提交 DAMAGE/DEATH/REVIVE 记录 BRCE health sequence，SHOT 和最新完全相同事件重放不记录。converged 的充分条件是：BRCE 当前代健康有效、Aspect valid、target/health 相同、flags 只有 bit0 且等于 dead、两个 sequence 非零、**observed sequence 严格大于 health sequence**。暂时 health 不相等或含未知 flags 只表示未收敛，不是 malformed；`combat_aspect_convergences` 仅在 false→true 时递增。

严格更高 CSNP 在 World/projectile/combat rebaseline 成功后清 Aspect health/flags/valid、BRCE health sequence 和 converged，随后才更新 accepted level/pending replay。bridge/store 与 record/delta 高水位、目标 record-epoch/observed-sequence 诊断和连接生命周期累计计数保留；不调用 Aspect bridge rebaseline。同代不失效，旧代 STALE。target-limited run 不 reset receiver；destroy 按 manager→session→store，且早于 projectile/World/TLS/socket 清理。

### 生产服务端 initial-CSNP per-slot 门控

初版 `796b1ece` 的 transport-wide one-pump skip 经真实生产回路暴露 pre-CSNP BRFG 后暂时收窄调度，但评审证明它不能覆盖初始 CSNP encode/send 失败，并会跨 session 抑制更新。三个回归在旧实现上取得真实 RED：send OVERLOAD 和 encode failure 的恢复 pump 都出现 `snapshot=1 brfg=2 brfg_before_snapshot=1`，第二 session welcome 时第一 peer 应有的一次 BRFG 被抑制；汇总 **167 passed / 3 failed / 170 total**。

`b0db0936` 使用每连接 `aspect_initial_csnp_sent[]`，只有该槽实际 CSNP encode 成功且 reactor send 返回 OK 才置位，任何失败均保持 false；release/add 清零，move 转移，level advancement 不清。`net_aspect_sync_sendable()` 要求同一槽的 open/live/welcome 和该 flag，不再使用全局 `sent_any/newly_welcomed`。修复后 transport **1/1 PASS（7.22 秒）**，原精确 12 项加三个回归所属测试为 **15/15 PASS（24.56 秒）**；旧 Aspect 精确两初始记录/value 和 combat reload 断言保持。

### 实际 RED/GREEN、变异和拓扑证据

Task 1 record getter RED 为 **12 passed / 1 failed / 13 total**，receiver/predicate RED 为 **0 passed / 12 failed assertions / 8 cases**；实现后 **13/13、8/8**，focused **6/6（0.02 秒）**。两槽 fixture、头/指针/DTO、wire buffer 和 borrowed packet 生命周期修正均不计为产品行为 RED。Task 2 CI 选择先 RED 后 **1/1 GREEN（0.02 秒）**；旧 canonical 零目标投影、旧真实单发缺 Aspect stats 均为 qualifying RED。宿主 GREEN 前的 health=92 regex 和 rebaseline 实际 valid 是夹具修正。

五项变异均独立 RED、精确恢复并 GREEN：跳过 dispatch（0/2→2/2）、epoch `>`→`>=`（直接 RED→1/1）、sequence `>`→`<=`（0/2→2/2）、invalidate 保留有效状态（0/3→3/3）、忽略 rejected delta（直接 RED→1/1）。Task 2 实现后的精确 focused **12/12（5.61 秒）** 与修复后的 **15/15（24.56 秒）** 分开保留。

证据不跨拓扑升级：

1. **source-derived + unit/focused**：真实 store/session/manager 和 canonical encoder 覆盖 epoch、失败原子性、User/duplicate、DORMANT/DESTROY、invalidate/reproject、严格 predicate 和公共查询边界。
2. **real production-client/canonical-test-peer Linux loopback**：真实分片乱序/incomplete duplicate、health 92→93、DEATH/REVIVE flags/health、level 2 失效与再收敛。最终 applied/rejected/drained=`6/0/6`、duplicate=1、epoch=6、observed=25、BRCE health sequence=23、convergences=5。early/schema CLI=2；trace failure 仅为组件证据。**canonical DEATH/REVIVE 不是生产服务端 DEATH/REVIVE。**
3. **real core_app production-server/production-client Linux loopback**：single/reload/inflight 的 applied/drained 为 `2920/2920`、`2900/2900`、`2910/2910`，epoch 为 `2828/2810/2819`，Aspect/BRCE sequence 为 `6535>552`、`6551>2183`、`6515>2190`，最终均 health=93/flags=0/valid=1/converged=1。reload/inflight 另有 level-2 invalid→BRCE→converged 顺序；fire-only 的 30 秒完整行 trace barrier 不是接收证据。

新增 **`CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`**，不回溯升级旧条目。本段首版以 focused 证据收窄缺口；后续最终评审、deferred Minor 关闭和 fresh 本地门禁见末节。macOS Snowflake **39** 仅为选择配置，远端 macOS NOT RUN；生产三进程 full-process Lua/core_app TSan NOT RUN。生产 BRCF、通用 schema/身份、远端表现和动态 Cry 继续开放，CI/远端交付 PENDING。


### combat Aspect 最终评审与本地门禁（2026-12-11）

`b7fe43812181f6bca0ae60ad797724b4335a5222` 关闭最终评审的本地 OOM/FAILED 误分类和非 owner record-epoch 覆盖发现。agent-793 scoped 复审两项均 **ADDRESSED**、无新破坏，deferred Minor 关闭。host OOM/FAILED 用例是真实 TLS 组件 driver 的一次性本地结果注入，不是真实 allocator exhaustion，也不是生产 CLI fault injection；非 owner 查询在真实 worker 上返回 0，owner epoch/revision/value 不变。

fresh 结果为 focused **15/15（24.58 秒）**、fuzz-label **36/36（6.55 秒）**、两种 no-tests 构建通过；ASan+UBSan/LSan **22/22（26.49 秒）**；TSan 直接 receiver/Aspect/Aspect Session/projectile Session/combat Session/replica **8/8、13/13、12/12、10/10、36/36、10/10**，canonical remote-combat-Aspect **1/1（0.54 秒）**，无诊断。完整构建与全部 29 个显式 fuzz targets 通过。

首轮未过滤 **662 = 657 PASS + 4 SKIP + 1 FAIL（373.20 秒）** 仅因规格外部枚举字面量触发命名合同；单行文档修正和覆盖 **1/1 GREEN（3.56 秒）** 后，复跑 **662 = 658 PASS + 4 SKIP + 0 FAIL（370.31 秒）**。SKIP 不计 PASS。全量后 no-tests 复建通过，naming/source-encoding/CI semantics **3/3（3.56 秒）**。sanitizer 初次旧 Makefile target 失败及标准重配置恢复也分别留档，没有当成行为 RED。

最终验证提交及逐 HEAD 合同输出由 Task 3 report 按实际结果记录。首轮 Step 5 推送与 CI/PR 实际收据见末节；Step 6 最终状态提交须 fresh 合同并由 controller 最终推送，此前 PENDING。macOS **39** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。canonical DEATH/REVIVE 仍不是生产服务端证据，BRCF、通用身份/schema、远端表现和动态 Cry 继续开放。


### combat Aspect 首轮远端收据与最终状态边界（2026-12-11）

Step 5 首轮已普通 fast-forward：`origin/cryengine-behavior-parity` 从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`，post-push `ls-remote` 一致。`gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20` 无行，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建。无强推或 master 合并。

Step 6 本地状态提交记录这一首轮收据，不包含自身 SHA、不声称自身已推送。该新 HEAD 须 fresh 运行三项合同，再由 controller 最终 fast-forward 并以 `ls-remote` 确认；最终 SHA 只由 controller 的最终远端输出/回复记录。Step 6 在此之前 PENDING。

该状态不升级 canonical/production 证据，不改变 host 本地结果注入的组件边界。macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN，长期非目标不变。


## 补充（2026-12-11）：生产 projectile 的致死、死亡后请求与收敛证据

`CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001` 是独立追加，不回溯升级任何旧 BRCE、Aspect 或 projectile 条目。实现 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199` 与三项合同修复 `83ea4b7062f03fbaa078856948a32cb71c9c3317` 已独立 scoped 评审清洁；只增加测试 sibling、CTest 和 CI 配置，没有永久生产源码变化。

### 拓扑和逐发屏障

实际 Linux loopback 同时运行生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端和独立 `test_core_app_net_client combat-projectile-fire-only-lethal`。两个认证连接继续共享同一受控 User，不是通用多人身份。fire-only 在 READY/welcome/初始 25 帧后对 sequence/projectile id 1..16 逐发 canonical send，并只接受同 level、同 id 的 IMPACT RETIRE；它不创建/应用 receiver，不输出 receiver stats。

第 15 发 RETIRE 后、第 16 发前，fire-only 只读生产 trace 的完整行，要求 DAMAGE 59、DEATH 60、RETIRE 61 及目标 Aspect health=-5/flags=1/valid=1/converged=1，对应 observed sequence 严格大于 BRCE health sequence。共同 30 秒 deadline 同时约束外循环和内读取；Aspect 可位于 RETIRE 61 前后。派生 scenario 只在唯一 `1 key w 1` 后插入一次 `150 key w 0`，并验证零预存 key-up、精确长度/位置及移除插入后的原文逐字节恢复；两个负夹具在生产启动前拒绝，源 scenario 和其它模式不变。

### 事件算术和双份统计

最终生产事件严格为 DAMAGE 59/transaction=15/health=-5 → DEATH 60/health=-5/dead=1 → RETIRE 61/projectile=15 → SPAWN 62/projectile=16 → SHOT 63/transaction=16 → RETIRE 64/projectile=16。第 16 发没有 DAMAGE/DEATH。最终 shots/damage/death/revive=`16/15/1/0`，spawned/retired/active=`16/16/0`，BRCE-only highwater=**63**；共享 Session 编号与 projectile RETIRE **64** 另行成立，不把 BRPJ RETIRE 写入 BRCE 镜像。

BRCE health sequence 只由新 DAMAGE/DEATH/REVIVE 推进，SHOT 63 不推进。14 个普通 DAMAGE 各产生一个 false→true 边沿；致死 DAMAGE 59 和 DEATH 60 在下一次目标 Aspect 前连续提交，共享一个未收敛区间并合并为一个边沿，所以总数精确为 **15**。validator 分别拒绝致死对之间的目标 Aspect 和“13 个 pre-59 + 总数仍 15”的位置错误；这些是 validator-only 负证据，真实 trace 自身另计 15 个 true 边沿。

服务端精确 accepted=16、rejected/duplicates=0、events_sent=64、send_failed=0、launched/impacts=16/16、blocked/expired/errors=0、projectile_events_sent=64、projectile_send_failed=0。64/64 是两个真实接收者各一份的**双份发送**，不是生产客户端重复应用。fire-only 为 `session=2 fire_sent=16 closed=1 protocol_errors=0 launcher_eof=1`，三进程均 0，保持 peer EOF→server runtime_stopped→launcher EOF 并清理 port 文件。

### 实际变异和当前门禁边界

漏 DEATH、放开死亡目标扣血、LETHAL 停在 15 三项都先成功构建再实际 RED，随后反向 Edit、`sha256sum -c` 恢复并 lethal GREEN。实际分别为：death=0/BRCE dead=0/Aspect flags=1/converged=0；server events_sent=66 且生产 receiver 拒绝 already-dead DAMAGE（没有虚构 -12 客户端提交）；fire/shots/highwater=15/15/60、缺 62/63/64（receiver SIGPIPE 只是次级症状）。最终三份 before hash 全匹配，lethal+single+reload/inflight+CI semantics **5/5 PASS（0.56 秒）**，verbose lethal **1/1 PASS（0.27 秒）**。

该段为前半快照时点；clean whole-branch/scoped 评审和 Steps 3–4 fresh 门禁见末节，Step 5 精确 HEAD 合同见 Task 2 report。最终状态、Step 6 和 push 均 PENDING。macOS **40** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。canonical REVIVE 不是本项证据；生产 BRCF、生产 REVIVE、远端 Actor 表现、动态 Cry、跨机与实体平台仍开放。命令、hash 和日志路径见 Task 2 report。


### LETHAL 最终评审与本地门禁（2026-12-11）

agent-797 已在执行前将唯一 TSan 计划发现复审为 **ADDRESSED、无新破坏**；whole-branch 无 implementation-side defect 或开放发现。fresh focused **22/22（38.10 秒）**、fuzz-label **36/36（6.86 秒）**、ASan+UBSan+LSan **21/21（50.82 秒）**、direct/component TSan **99/99**，均无诊断；ASan/TSan 构建分别 **11.74/10.04 秒**。

默认/Snowflake no-tests **4.67/5.26 秒**，完整构建 **4.66 秒**，29 个 fuzz target 构建 **3.99 秒**。未过滤全量为 **663 total = 659 PASS + 4 SKIP + 0 FAIL（375.63 秒）**，SKIP 为 D3D12 dependency gate 与三个 NM 合同。全量后 no-tests **0.20 秒**；naming/source-encoding/CI semantics **3/3（3.75 秒）**。

原始日志在 `build-baseline/projectile-lethal-final-20261211-230516/`、`build-combat-asan/projectile-lethal-final-20261211-230516/`、`build-combat-tsan/projectile-lethal-final-20261211-230516/`。Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的三项合同 **3/3 PASS（168.93 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `f5ca92f34c992f43bf010e435b9a385fce24f280` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**，PR=`[]` 且未创建，无强推或 master 合并。本次最终状态提交不包含自身 SHA、不声称已推送；其精确 HEAD 须 fresh 三项合同，再由 controller fast-forward，最终 SHA 由 controller 的 `ls-remote`/最终回复给出，Step 6 在此之前 PENDING。direct/component TSan 不是生产全进程证据；production-lethal TSan CTest 及 full three-process Lua/core_app TSan 均 NOT RUN。证据等级、63/15、14+coalesced-1 与剩余网络非目标不变。

## 补充（2026-12-12）：正式 `core_app --connect` 发送 BRCF 输入请求

实现提交为 `552b5b1c`（共享 ActionMap）、`876d52d3`（scenario 输入）、`0c381d17`（`CoreAppRemoteInput`）、`827be58f`（CLI/socket 接线与 CSNP 身份）、`6fca95c9`（timeout/EOF 回归与 timeout 统计修复）和 `1cd7ee13`（服务端跳帧时的输入游标修复），以及终审后修复轮的 `fix(core_app):`/`ci(network):` 提交。BRCF/BRCE 的字段、长度、消息 id、registry phase 和 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 均未改变。

### 发送与只读边界

- 无 `--scenario` 时行为不变：remote 客户端只接收，不发送 BRCF；只给 `--input-bindings` 也不会开火。
- 联网前校验：scenario 读不到或无效、`fixed-dt-ns` 不等于 16666667、含 remote 不支持命令，或 bindings 读不到、含未知 action 时，客户端不连接，stderr 输出 `core_app: --scenario|--input-bindings PATH: 原因`，返回 INVALID。
- 启用 scenario 后，客户端只在共享 `BreakKernelActionMap` 报告 `fire` 的精确绑定源产生按下边沿时追加意图。发送前要求已接受 CSNP 的 level 等于 accepted 与 presented level，presented tick 等于该 CSNP frame，且 CSNP 恰好包含 ECS User `(2,1,flags=1)` 和 Chaser `(3,1,flags=2)`。
- BRCF 只经既有 `remote_send_envelope`/TLS 发送；完整写入后才提交 sequence 并计 `fire_requests_sent`，然后才写 `phase=sent` trace，因此 trace 失败不会少计已发出的请求。sequence 从 1 起严格递增，换代不重置。发送失败进入既有 sticky 失败，不重试、不重连。通过 `remote_core_snapshot()` 但被输入适配器以 STALE/INVALID 拒绝的 CSNP 计入 `protocol_errors`。
- 接收侧不变：CSNP/World、BRCE mirror、combat Aspect 投影和 BRPJ store 仍只读。客户端不创建权威 `BreakKernel`/combat runtime，不写健康，也不用 SHOT/DAMAGE 推断本地状态。

### 回执、quit、EOF 与 timeout

只有已通过 mirror 高水位与去重、source 为持久 handle 1 的 AOI id `4294967297`、level 与 transaction 等于已发送项的 SHOT 才确认该项；ECS index 2/3 与 BRCE 持久 handle 1/2（AOI `4294967297`/`4294967298`）是两个编号域。错误 transaction、逐字重复 SHOT、DAMAGE、BRPJ 或 World 包都不能解除等待。

scenario `quit` 后客户端继续泵送，直到全部 fire 项被确认才以 0 结束；从 quit 起以 `io_timeout_ms` 为上限，超时返回 TIMEOUT 并计 `fire_timeouts`。活动 scenario 未完成时读到 EOF 返回失败；无 scenario 或仅 bindings 的旧 EOF 兼容路径保留。`--frames N` 仍是 World applied 包上限，不隐式等待 SHOT。

### 信任边界与证据

BRCF 的 origin/direction/max_distance 由客户端提供，服务端从认证连接选择 shooter 并裁决武器、命中、伤害和死亡。本切片不扩大该边界。后续 hitscan 服务端起点切片（下一节）收窄 hitscan：起点由服务端结算；projectile 服务端起点切片（文末）再收窄 projectile 路径。本切片生产回路走 projectile 路径，core_app 已注册回调，发射 origin/direction 现由服务端结算，`max_distance` 仍来自客户端。当前相关性只适用于单一正式 sender 的受控共享 User 拓扑，不是通用多人请求关联。

证据见 `docs/design/cryengine_parity.md` 的 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`：组件 13/13（输入游标修复后 15/15）、canonical fire/reload/timeout/EOF 和真实生产服务端/正式生产客户端两进程 Linux loopback 均 PASS，四项定向变异实际 RED 并恢复 GREEN。输入游标修复（`fix(core_app): replay remote input across skipped frames`）后，首个 CSNP 之后的快照会应用全部未处理的 `tick <= frame_id` 事件，服务端跳帧不再丢开火，语义见 `input_extended.md` 的 Remote fire edges 节。生产 fixture `core_app_remote_fire_production.scenario` 在 tick 120 开火，因为 tick 300 时 User 已下坠、弹道 blocked。Task 6 fresh 门禁（代码 HEAD `de0bb8f3`）：未过滤 673 = 669 PASS + 4 SKIP + 0 FAIL，fuzz 36/36，ASan+UBSan/LSan 33/33（真实两进程 5/5），TSan 直接 124/124 + canonical fire 7/7；验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 的三项 HEAD 合同 3/3。首轮交付已将 `origin/cryengine-behavior-parity` 从 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI NOT RUN（不是 PASS），PR=`[]` 未创建，无强推或 master 合并。本最终状态提交不包含自身 SHA、不声称自身已推送，其 HEAD 须重跑三项合同后由主代理 fast-forward，此前 PENDING。生产 full-process Lua/core_app TSan NOT RUN；macOS Snowflake 选择 49 项（含终审修复轮新增的 `_trace_sent`/`_stale`/`_zero_frame`）仅配置；后续 hitscan 起点切片增至 50 项、projectile 起点切片增至 51 项，同样仅配置。

## 2026-12-12：hitscan 起点由服务端结算

`BreakCombatSession` 新增可选 `shooter_origin` 回调，core_app 注册它，返回权威 User 位置加 0.25 眼高。注册后 hitscan 请求不再用 BRCF 的 origin 结算：服务端从自己的起点射向客户端声称命中点 `origin + normalize(direction) * max_distance`，长度为两点距离，`view_tick` 不变。这只对齐 Cry `SvRequestShoot`→`NetShoot` 的方向约定（服务端起点、方向指向声称命中点、偏差不拒绝）。Cry 的 `NetShoot` 生成弹丸，会飞过客户端 `GetProbableHit` 命中点；Break 把射线截断在声称点，是 Break 自身限制。

- 拒绝：回调失败、输出非 finite、方向退化、声称点非 finite 或与服务端起点重合时 `rejected++`。拒绝发生在 replay 标记之前，因此不扣弹、不发事件，同 sequence 修正后可重投。
- 未注册回调的调用方行为不变。本切片交付时 projectile 分支不调用回调，发射 origin/direction 仍来自客户端；Cry 普通子弹（CBullet，对应 Break projectile）走 `SvRequestShoot`→`NetShoot`，从服务端 `NetGetFiringPos` 发射。该缺口已由后续 projectile 服务端起点切片（文末）在注册回调时收窄。`max_distance` 仍来自客户端，服务端射程上限未实现。
- 不做散布、`weaponPosition`/helper、准星辅助或回溯起点。起点使用 bind 时的当前 User 位置，User 移动时至少比客户端视图超前 1 tick，随延迟与排队增加。
- 证据：`CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`，包括 Session unit、core_app component，以及测试客户端 `test_core_app_net_client` 与真实 core_app 服务端的两进程 Linux loopback `test_core_app_network_combat_origin_tamper`。生产 remote fire 走 projectile 路径，没有覆盖 hitscan 分支（弹丸路径自 `19d22cda` 起调用同一回调）。origin_tamper 依赖结算帧 CSNP 到达客户端，8 槽 outbox 溢出会误报 FAIL。Task 4 fresh 门禁（代码 HEAD `4b07f149`）：未过滤 674 = 670 PASS + 4 SKIP + 0 FAIL，fuzz 36/36，ASan+UBSan/LSan 36/36，origin_tamper ASan 重复 10/10、普通树 0/20 失败，TSan 直接 153/153；生产 full-process Lua/core_app TSan NOT RUN；macOS 50 仅配置。首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（173.20 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。

## 2026-12-12：projectile 发射起点由服务端结算

注册 `shooter_origin` 回调后，projectile 分支与 hitscan 共用同一 helper：弹丸从服务端起点（core_app 为权威 User 位置 + 0.25 眼高）发射，方向指向客户端声称命中点 `origin + normalize(direction) * max_distance`。速度、继承速度和寿命不变，飞行不在声称点截断（仅此一点与 Cry `NetShoot`→`NetShootEx`→`Launch` 一致；继承速度使用射手完整速度，未按开火方向点积缩放）。BRPJ SPAWN 的 `initial_position/initial_direction` 是服务端值；BRPJ wire、BRCF/BRCE、registry 与 Snowflake pin 不变。core_app 上一切片已注册回调，生产 remote fire 与 projectile production 系列都经过新逻辑。

- 拒绝：回调失败、输出非 finite、方向退化、声称点非 finite 或与起点重合时，在占用 pending、继承速度和发射之前 `rejected++`；不扣弹、不发事件、不标记 replay，同 sequence 可重投。未注册回调时行为逐位不变。
- 独立客户端 `test_core_app_net_client` 的 SPAWN 校验改为服务端规则：位置与发送后某帧 User 眼位相距 ≤ 0.01，方向与“眼位→声称点”共线。配对按“一次一发”进行：SPAWN 与最后发送的请求配对。校验要求发射帧的 CSNP 先于 RETIRE 到达客户端；服务端在 reactor 事件队列非空时暂缓发送 snapshot（`core_app_net_transport.c:3564`），8 槽 outbox 溢出时丢帧（`core_app_network.c:398`），两种情况都会让 RETIRE 时的校验失败而误报。该校验同时覆盖 `combat_projectile`、`_drop`、`_lifecycle`（每次 16–21 发）。core_app 每 tick 先 advance 后 pump，命中最早在下一 tick，不存在同帧发射并命中。
- 证据：`CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`，即 source-derived + Session unit（46/46）+ 测试客户端与真实 core_app 服务端两进程 Linux loopback `test_core_app_network_combat_projectile_origin_tamper`（篡改起点距服务端 SPAWN 2.906）。诚实模式 `test_core_app_network_combat_projectile` 无法区分起点来源，定向变异中只有 tamper 捕获；生产 fire-only/remote fire 路径不检查起点，只靠既有数值回归。
- 保留缺口：射程上限（`max_distance` 来自客户端）、散布、准星辅助、`weaponPosition`/helper、回溯起点、继承速度按开火方向点积缩放（Cry `GetFiringVelocity`）、serverSpawn 弹药类型（Cry 沿用客户端参数，Break 无对应类型）。
- 门禁：Task 4 fresh 门禁（代码 HEAD `34b91b38`）未过滤 **675 = 671 PASS + 4 SKIP + 0 FAIL**、fuzz 36/36、ASan+UBSan/LSan 37/37（两项 tamper 各 10/10）、TSan 直接 157/157；既有 `test_core_app_network_remote_projectile_production_lethal` 偶发失败（`576b8392` 8/120、HEAD 3/190，第 16 发偶为 BLOCKED）不是本切片引入，待下一切片修复。首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（179.01 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。macOS Snowflake 选择 51 项仅配置。

## 补充（2026-12-12）：projectile 继承速度按开火方向缩放

projectile Session 现在只继承射手速度在开火方向上的分量，`v * max(0, dot(normalize(v), dir))`，速度平方不超过 0.01 时为零，与 Cry `CSingle::GetFiringVelocity` 一致；回调输出非 finite 时在发射前拒绝。上文“继承速度按开火方向点积缩放”的保留缺口由此关闭。射手速度仍是 core_app 相邻 tick 的 User 位置差。证据见 `docs/design/cryengine_parity.md` 的 `CRY-NETWORK-PROJECTILE-INHERITED-VELOCITY-001`。

## 补充（2026-12-12）：射程上限不是 Cry parity 缺口

Cry 服务端 `SvRequestShoot`/`NetShoot` 不校验声称命中点距离，`WEAPON_HIT_RANGE`（2000）只用于客户端探测，子弹射程由速度和寿命决定。上文列出的“射程上限”缺口因此不属于 Cry 行为对齐；如需服务端上限，应作为 Break 自身加固另行设计。详见 `docs/design/cryengine_parity.md` 的“服务端射程上限不是 Cry 行为”一节。

## 2026-12-13 实测：生产客户端发送 level-user 移动输入

`core_app --connect --level-users` 与 `--prediction --level-users` 服务端组合：客户端注册槽组件 7..18 后应用 World，把 scenario 移动作为 BRPI 发送，窗口 8，按 BRPS tick 确认。真实两进程回路 `test_core_app_network_remote_level_user_move` 是生产服务端加生产客户端，macOS Snowflake 选择增至 **58**，仅为配置。本地预测、回滚、表现、跨机和实体平台仍未交付。细节与证据见 `client_prediction.md` 第 13 节。
## 2026-12-14：CryNetwork 缺口清单的当前状态

本文第 189 行等处的“core_app 启用、生产 level rebaseline、跨连接共享 World、预测回滚及远端验收仍未完成”写于 2026-11-24，此后逐项变化如下。旧条目保留原文。

- **core_app 启用**：已交付。`core_app --network --world-replication`（服务端）与 `core_app --connect`（生产客户端）均在发布二进制中，World、combat、projectile、移动输入与本地预测都经固定 Snowflake、TLS、AUTH-v2 走真实两进程回路（`test_core_app_network_remote_*`、`test_core_app_network_*`）。
- **生产 level rebaseline**：已交付。服务端经 Runtime adapter 的 REBASELINE 推进关卡并为每个连接强制 fresh full；生产客户端在更高 CSNP 后 rebaseline World、projectile 与 combat 状态并回放暂存分片（`test_core_app_remote.cmake` 断言 `network_client_rebaseline accepted=2 presented=1`）。
- **预测回滚**：已交付到生产客户端。`core_app --connect --level-users` 在 BRCC 回放 World 上本地预测角色、按 BRPS 校正并重放；服务端空闲帧沿用最近输入（与参考 `CNetPlayerInput` 一致），BRPS v2 携带服务端模拟步，步数对齐的校正全部逐字节一致（回路断言）。2026-12-14 当时的边界是：客户端窗口满后的空闲帧没有共享模拟时钟，预测在这些帧后会被校正，`predict_converged` 仍为 0，见 `client_prediction.md` §13 与 `docs/superpowers/specs/2026-12-14-character-prediction-idle-steps-design.md` §9.1。**2026-12-17 当前行为**改为只按 BRPS 已报告的服务端步补历史：以前确认 `(P,Q)` 对新 `(T,S)`，同输入插入 `S-Q`，确认一个新输入插入 `S-Q-1`，然后以 `S` 校正；真实输入 `T` 用上下文 `T+1`，重复输入 `P` 用 `P+1`。`S<Q` 保留较新历史，其它不可证明映射走权威 reset 且只回放输入 tick `>T` 的项，旧 same-input defer 不再增加。完成时停止新移动输入并有界排空到 `last==acked`、wire/predictor pending 均为 0；现有生产 Linux loopback 实测 `predict_corrections=0 predict_converged=1 predict_deferred=0 predict_timing_resyncs=0`，详见 `client_prediction.md` §14。此结果不承诺任意延迟下零校正或预测渲染。
- **预测回滚的 whole-slice 补强与代码 HEAD 门禁（2026-12-17 bounded-window 阶段）**：`agent-903` 的两项 Important 由生产修复 `e593bee5` 处理，`agent-905` scoped 复审均 ADDRESSED。现在 one-new-input 除 `T==P+1` 外还要求 predictor entry 0 位于 `Q+1`、绝对元数据/context 为 `T+1` 且字节等于 pre-ack `move_inputs[0]`；任何不符都 reset 到 `(T,S)` 并只回放 `>T`，不给 exact/convergence credit。通用插入在验证后把 source 保存到有界 4096-byte 存储，允许 `pending_input` borrowed alias 穿过 callback/环移动而不被改写。普通 focused **6/6（8.13 秒）** 的 loopback 为 `reconciles=586 idle=553 last=acked=33 corrections=0 converged=1 timing_resyncs=0`；Snowflake ASan+UBSan **6/6（11.18 秒，无诊断）** 为 `reconciles=780 idle=747`，其余上述关键计数相同。首次 `e593bee5` 全量为 **679 PASS + 4 SKIP + 1 FAIL（226.60 秒）**，turn-move 的 z 阈值在约 8:1 x/z 轨迹下仍失败；drain-bypass 同样失败，排除了 drain 作为唯一原因。测试专用 `6ea4ebe` 改用至少 255 samples 的 indices 0/254，保留全部 wire/位移断言，`agent-906` 复审 ADDRESSED。最终 code HEAD `6ea4ebe` 为 **684 = 680 PASS + 4 SKIP + 0 FAIL（235.65 秒）**，三项合同 **3/3（48.41 秒）**。另一次 concurrent-lane sanitizer 曾以 25 inputs/`client_x=1.58000028` 失败，孤立/顺序运行通过；最终 documentation HEAD 复验与远端交付仍待执行，不宣称时序敏感性全部消失。
- **远端验收**：master 的远端 CI 覆盖 Linux（GCC、Clang、ASan+UBSan、TSan、Wayland）、macOS（Metal、MoltenVK）、Windows（MSVC、Clang、Clang ASan、MinGW）与 arm64 QEMU，各提交结果记在 `Implementation_Status.md`。跨机、公网和实体平台验收仍未运行。
- **跨连接共享 World**：第一条数据已交付（2026-12-14 晚些时候）：`--world-client-view` 下每个连接只能写自己预测槽的视角组件 19（偏航）与 20（俯仰，服务端限 ±80°），经权威合并进入服务端 World 并发布给其它连接，两进程回路 `test_core_app_network_world_client_view` 验证；生产客户端 `core_app --connect --world-client-view` 由鼠标视角动作驱动并发送，`test_core_app_network_remote_client_view` 验证（见 `ecs_snapshot_replication_aoi.md` 同日补充）。下面是此前的记录：未完成。每个连接仍有独立的入站诊断 World；`BreakWorldMerge` 与按连接生命周期授予写权限的 `BreakAuthorityMerge`（`ecs_snapshot_replication_aoi.md` 2026-11-27、2026-12-13）已交付为库，但 core_app 尚未在连接 OPEN/CLOSE/REBASELINE 时调用它们，客户端也还没有向自己的入站 World 写状态。


## 2026-12-16：生产乘员开火真实回路

新增 `test_core_app_network_remote_input_fire_vehicle`，复用现有生产 core_app 服务端、正式 `core_app --connect --world-replication --aspect-replication` 客户端、TLS/AUTH-v2 和 canonical BRCF/BRPJ/BRCE。服务端 scenario 在 tick 40 成功上车，生产客户端 scenario 在 tick 60 产生一次开火边沿；断言开火时 `occupied=1`。后续视角切片使用 72° yaw 与 -7° pitch 以匹配该眼位。

修复前，同一永久场景得到 accepted=1、SPAWN 和 `projectile_blocked=1`，客户端没有伤害。修复后服务端为 `accepted=1 rejected=0 duplicates=0 events_sent=2 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=1 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=2 projectile_send_failed=0`。客户端严格依次观察 SPAWN event=1、SHOT event=2、DAMAGE event=3/health=93、RETIRE event=4，projectile spawned/retired/active=1/1/0，BRCE highwater=3，Aspect health=93/flags=0/converged=1，fire edges/requests/SHOT ACK=1/1/1，protocol errors=0。

普通和 Snowflake+ASan+UBSan 的真实回路均 1/1。测试使用 loopback 的受控单车单乘员拓扑，不证明通用多人、跨机、动态 Cry、载具武器、客户端弹道预测或 full-process Lua/core_app TSan。CI Snowflake 选择由 58 增至 59，只是选择配置。


## 2026-12-17：远端视角开火与权威发射 tick

`CoreAppRemoteInput.build_request` 不再以快照 Chaser 的位置自动生成射击方向，而是使用本地已积分的 yaw/pitch：`sin(yaw)*cos(pitch)`、`sin(pitch)`、`cos(yaw)*cos(pitch)`，yaw 0 朝 +Z，正 pitch 向上。`max_distance` 使用参考 `WEAPON_HIT_RANGE=2000`。BRCF wire、Snowflake、服务端起点和权威命中/伤害不变，快照仅用于身份、呈现和有限位置校验；位置重合不再产生错误的零目标方向拒绝。

直接测试 `view_rotation_drives_fire_direction` 验证 yaw/pitch=-0.14985 的逐分量方向和 2000 m 范围，remote input 总数 **26/26**。生产客户端在 tick 55 输入 72° yaw，tick 60 开火；jump 场景加 -19° pitch，载具加 -7° pitch，位置/眼高均来自真实 trace。服务端前 30 tick 前进，再显式释放旧方向交替移动，保持速度和墙后瞄准线，crouch 从 tick 1、jump 从 tick 60。

`network_projectile_launch tick=N count=M` 在 launch count 变化时记录真实 combat tick，供 spread 校验选择服务端速度和空中状态；起点仍必须匹配该 tick 的眼位，解决往返位置重复问题。普通与 Snowflake+ASan+UBSan 的全部 remote-input/peer CTest 均 **13/13**，包括 fire/spread/jump/crouch/vehicle 与 canonical peer。恢复自动目标方向的变异在直接测试和真实 spread 回路均 RED，恢复后 GREEN。无自动瞄准兼容回退、通用目标选择、动态 Cry、跨机或原生 Windows/macOS 验收。


### 复审：换代基线与载具发射时点（2026-12-17）

`net_combat_trace_rebaseline` 在战斗绑定、解绑时同步当前代际和累计 launch count；`net_tick` 仅在相同代际且计数增加时记录发射，避免换代重放旧计数。新增换代用例按生产换级方式重建 World/Kernel，以真实 session 去重规则发送第二条 BRCF，验证解绑 tick、第二代空 tick 均无旧发射记录，第二代首发累计计数从 1 增至 2。两构建的 `test_core_app_net_transport` 均为 **175/175**；序号注入仅在 `BREAK_NET_TESTING` 编译，未改 Snowflake 源码或线上 wire。

载具测试从 `network_projectile_launch tick=N count=1` 取 N 后检查同 tick `occupied=1`，不再固定检查 tick 60。一次普通回路实际 N=88；该值不是固定测试常量。服务端 `--net-poll-ms 2` 用于让认证先于 tick-55 鼠标输入，避免场景负载差异使输入在首快照前被既有游标规则跳过。普通和 Snowflake+ASan+UBSan 的 remote-input/peer 均再次为 **13/13**，原方向、命中和座位要求未降低。


## 2026-12-17：生产服务端到正式客户端的 REVIVE

`test_core_app_network_remote_input_revive` 复用正式 remote-input launcher，在真实生产服务端开启 `--combat-auto-revive`，由正式 `core_app --connect` 客户端完成 15 次输入驱动的 BRCF 开火、致死和复活观察。它独立于旧 `test_core_app_network_combat_revive` 的独立客户端证据，也不同于 canonical peer 人工注入 REVIVE。生产协议与 Snowflake 未改变。

15 次点击按 tick 60 的 8 个与 tick 80 的 7 个分批，避免超过 Session 的 8 项请求队列。最终客户端 shots/damage/death/revive=`15/15/1/1`，最后 DEATH transaction 15、health -5，REVIVE transaction 16、health 100、level 1。BRCE 共 32 个事件，BRPJ spawn/retire 共 30 个事件，二者共享 event-id 空间，故最终 combat mirror high-water 为 62。Aspect 恢复 health 100/flags 0，BRCE/Aspect 收敛，15 个请求均 ACK，弹丸全部退休。

时间证据使用死亡前最后快照与复活后首个快照，间隔必须至少 150 tick，不能用 REVIVE 前快照缩短该间隔。禁用 `--combat-auto-revive` 的定向变异实际得到 `combat_revive_events=0`，恢复后普通相关测试 **15/15**；补齐独立 `test_core_app_net_client` 与其他选中目标后，普通及 Snowflake+ASan+UBSan/LSan 的相关测试均 **15/15**。独立复审确认此前预检失败来自过期可执行文件，不是当前独立 revive 缺陷；该错误分类已撤回。

该切片不交付复活请求、载具退出、朝向或出生点选择，也不把固定两 Actor Linux loopback 外推为跨机、原生平台或动态 Cry 验收。


## 2026-12-17：权威武器的按需散布更新

服务端战斗现在按 fire-mode 请求推进散布，而不是每个 combat tick 无条件衰减。接受的 BRCF 经权威 `break_kernel_weapon_fire` 设置 pending；零冷却只执行一次后续更新，冷却在同装备周期内继续到就绪，合法 idle 为 OK/false。网络不负责客户端计时，也没有新增消息或 Snowflake 改动。

普通及 Snowflake+ASan+UBSan 的 remote-input/revive 均为 **14/14**，单发方向与散布仍匹配既有生产断言。直接 kernel/combat/Session 分别为 **27/27、32/32、57/57**，覆盖冷却边界、换枪清理、非法输入和非 owner。这里不新增自动开火、客户端伤害授权或其他 CSingle 定时器，跨机和动态 Cry 不在证据范围内。


### 复审修正：多射击的武器时钟（2026-12-17）

生产服务端每个 combat tick 现在推进一次 User 武器时钟，再处理网络开火请求，修复独立复审发现的第二次及后续射击无法调度的问题。冷却到期和随后一次 spread 更新都执行，保持 Cry `m_next_shot`/`keepUpdating` 的边界语义；请求去重、伤害裁决和客户端权限未变。

普通与 Snowflake+ASan+UBSan 的 remote-input/revive 均 **14/14**。直接 kernel/combat/Session 为 **29/29、33/33、57/57**，其中 hitscan/projectile 三发用例先复现第二发后与 3.0 相差 0.72，再取得 GREEN。全量结果只在修复后的完整运行后记录。


## 2026-12-17：连续真实请求的散布递进

新增 `test_core_app_network_remote_input_fire_sequence`，把此前 runtime 的多射击调度验证延伸到正式网络客户端。两个不同权威发射 tick 分别产生首发 1.5 加攻速项和第二发 2.28 加攻速项，下一组 seed 随机偏移随第二发使用。health 93→86，两个请求 ACK、两个弹丸退休，Aspect 恢复到最后伤害值并收敛。

普通及 Snowflake+ASan+UBSan 的 remote-input/revive 均 **15/15**，kernel/combat/Session 为 **29/29、33/33、57/57**。完全跳过发后更新时第二发偏差 0.636899°，独立期望 0.691193°，按预期 RED；恢复后 GREEN。旧连续衰减只差一个 combat tick 时未超容差，该边界明确保留。未新增自动开火、消息或 Snowflake 改动。


### 复审修正：单次 launch 的 projectile/transaction 诊断（2026-12-17）

新增 `network_projectile_launch_shot` 诊断：仅在单个发射计数增加的 tick 输出，字段为 tick、projectile 和 transaction。`BreakCombatSessionStats.last_projectile_id` 仅记录最后一次成功发射，未改变 wire 或 Snowflake。原累计 launch 记录继续供既有 spread 测试使用。

连续发射验收直接以该诊断绑定两发时点，要求至少一个 idle tick，并逐事件检查 id 1..8、geometry id 1/5 和 signed rotation 全分量。退休 id、SHOT 事务交换、rx/rz 交换、相邻 tick 四类变异均被拒绝。普通及 sanitizer 的 Session **57/57**、net transport **175/175**、remote-input/revive **15/15** 均通过，未把角度大小误当成完整方向验证。


## 2026-12-17：乘座物理角速度进入权威散布

服务端 spread state 现在直接使用有效 linked chassis 的 `RigidBody.angular_velocity`，而不是恒零或客户端视角差分。无效句柄为零，非有限分量失败，离座后不再使用该向量。权威命中、弹药和事件顺序未变，没有新增 wire 或 Snowflake 依赖。

普通及 Snowflake+ASan+UBSan 的 combat **34/34**、Session **57/57**、remote-input/revive **15/15** 均通过，既有载具开火回路保持通过。该证据只覆盖乘座刚体，不表示独立角色身体角速度、跨机或动态 Cry 已交付。


## 2026-12-17：remote fire 的 SHOT ACK 背压

原始高负载 REVIVE 失败给出了完整的队列算术：tick 60 的八发之后，tick 80 的七发到达时首批仅两发已 dequeue；六项仍占队列，只留下两个空位，所以第二批两项接受、五项拒绝。服务端合计 `accepted=10 rejected=5`，客户端只有 10/15 SHOT ACK 并永久等待五项 pending，目标停在 health 30，未发生死亡/REVIVE。8+7 的输入分批本身不能保证任意调度下都有容量。

`58b01ad2462d02f5222e3d3c256bc7ccaef3c770` 在 `break_combat_wire.h` 暴露共享 `BREAK_COMBAT_FIRE_QUEUE_CAPACITY=8`，服务端原有 FIFO 仍使用该容量。客户端每次 prepare 都从压缩后的现有 `RemoteFireSlot` 数组重新计数 `sent && !acknowledged`，不增加会与前缀 compaction 偏离的状态计数；达到 8 时返回 `BREAK_RUNTIME_OK`、全零 request、`ready=false`，并在 unsent 槽选择之前停止。`remote_pump_input` 据此暂停，既有精确 SHOT ACK 处理后再准备下一 unsent sequence，输入不丢弃。

ACK 与容量的因果顺序是：`break_combat_session_pump_at` 先从每连接 FIFO 取出请求并递减 count，成功处理后才 emit SHOT；客户端收到匹配 SHOT ACK 时，该请求占用的服务端槽已经释放。因此 sent-unacknowledged 上限 8 是队列容量不变式，而不是基于 `fire_pending` 的限流。`fire_pending` 继续统计所有未 ACK 本地边沿（包括 unsent）；用例在 15 边沿中发送 1..8、ACK 1、再发送 9 后仍为 `pending=14`（`sent=9 acks=1`）。该机制不提供通用 rejected-shot retry。

线上格式保持不变：BRCF 64 字节、BRCE 80 字节及各自字段、版本、消息 id、认证 phase 和 Snowflake 传输均未修改。直接 RED/GREEN 为 **26/1 → remote-input 27/27、Session 57/57、生产 revive 1/1**，RED 位于 `ASSERT_FALSE(ready)`。本步相关 CTest **16/16**、生产 revive 连续 **20/20**；Snowflake+ASan+UBSan/LSan 为 remote-input **27/27**、Session **57/57**、revive **1/1**，无 sanitizer/leak 诊断。完整 CTest、最终合同和远端交付不在本步结果内，亦无动态 Cry 验证声明。


## 2026-12-17：remote fire sequence 的服务端 fixture 包络

前节背压修复后的完整 `-j16` 仍曾让 sequence 两发 accepted/launch 后全部 EXPIRED、无 DAMAGE；客户端有 **2/2 SHOT ACK、pending=0**，孤立运行通过。两发不触及八项队列上限，失败证据指向 fixture 调度几何。成功轨迹在服务端 tick **76/123** 发射且 User z≈2.5；失败轨迹的 `fire_view_waits` 从 62 增至 309。旧共享服务端 scenario 在 tick 120 后不再交替 W/S，而是持续前进：tick 121 已从 tick 31–120 的 z=2.465/2.55 跳到 **z=2.63500094（y=-8.38190317e-09）**，tick 300 为 y=-1.17199063/z=17.8500252，tick 396 为 y=-37.7053299/z=26.0099373。延迟 launch 时 User 已离开近距区域，服务端眼位到客户端声称点的连线可以合法 miss。

sequence 检查器新增 tick **31–1500** 的真实 User 包络：每 tick 必须有记录，`abs(y)<=0.001` 且 `2.4<=z<=2.6`。旧 fixture 即使两发恰好命中也确定性 RED 于 `tick 121 ... z=2.63500094`，与间歇性无伤害区分。独立复审的 NaN Minor 已由 `cc80cd0d` 修正：Y 条件采用 `not abs(y)<=0.001`，NaN/Inf 均不能通过；探针由 `old_envelope_rejects_nan=False`（exit 1）到 `new_envelope_rejects_nan=True`（exit 0），修复后 sequence **1/1 PASS**。

最终 scenario 精确保留原 214 行前缀和 tick-120 的 `s 0`→`w 1` 顺序，tick **121–1500** 奇数发出 `w 0`/`s 1`、偶数发出 `w 1`/`s 0`，以 **`1501 quit`** 结束，共 **2975 行**及末尾换行。2973 行中间版本四场景为 3/4，sequence 缺 User tick 1500；只移动 quit 到 1501 则在 tick 1500 得到 z=2.38000083 越界。由于 quit 在 `app_tick_level` 前处理，tick-1500 输入与 1501 quit 都是最终边界的必要部分。Task 1 最终 sequence **1/1**、共享 fixture 四场景 **4/4**、相关网络选择 **16/16**。

本步原样循环得到 sequence **20/20 PASS（50.04 秒）**；Snowflake+ASan+UBSan 的 fire/spread/revive/sequence 在 leak detection 和 UBSan halt 下 **4/4 PASS（CTest 2.85 秒）**，无 sanitizer/leak 诊断。生产 C/C++、BRCF/BRCE/BRPJ、认证 phase、Snowflake、客户端 scenario、武器与瞄准行为均未改变。证据只覆盖固定 Linux loopback 的 fixture 稳定性，不宣称所有网络时序问题已解决；本步未执行完整 CTest、最终合同或远端交付。


## 2026-12-17：生产 prediction presentation mirror 的当前网络边界

本节只追加当前边界，前文各日期关于预测输入、碰撞上下文、服务端模拟步校正、完成排空和当时尚无表现接线的记录保持原样。实现 `6875776f6ae39f54785479fac05936660dd4e6e0` 增加独立 `prediction_world` 与 `core_app_remote_prediction_world()`；评审修复 `2c7bf93a6f0c103bcd53d1d8ff2fe88a029582e8` 修正权威 trace 来源和身份回退。

`presentation_world` 仍是唯一权威接收镜像。prediction mirror 在所有 level schemas 注册后由其深拷贝建立，并保存完整解码预测状态及有效标志。getter 只有在 predictor、有效保存状态、mirror 和唯一 `remote_own_slot` 全部成立时返回 prediction mirror，否则返回权威 presentation。projection 只写该唯一 AUTH 身份实体的组件 13/14/15；缺失或重复身份不写其它实体且 getter 回退，恢复唯一身份并成功 projection 后才重新启用 prediction view。

权威 World 成功提交后，客户端先 clone/replace prediction mirror，再重应用保存预测。clone OOM、replace/trace/schema-storage failure 均使 remote step 失败并清理临时对象；已提交权威状态不被回滚。独立 `refresh_result` 保留 commit block 的 FAILED sentinel，确保后续只读 world trace 失败在 controls 前返回，不会因 refresh success 发送 ACK。

trace 的 `authoritative=` 只读 presentation World。持久 observation 保存完整 `(entity,predicted,authoritative)` tuple，跨 mirror replacement 保留；每次 tuple 变化都更新，包括 predicted==authoritative，只有 pair-change 且二者不同才发射。相等更新使后续 re-divergence 可观察，旧 mirror 值只控制是否写本地 13/14/15。真实 loopback 验证每条 triple 均不同，不要求 last emitted x == final `predict_x`，最终统计和收敛断言不变。`core_app_remote_world`、`remote_send_view`、snapshot id/tick/schema hash、BRPI/BRPS/BRWD/BRCC、registry、Snowflake/pin 和 outbound clone/encoding 保持权威路径，预测不会经网络写回服务端。

任务级 `agent-908`/`agent-909` 评审与 scoped 复审已关闭两项 Important；Controller 独立运行两个 self-tests 和真实生产 turn/level **2/2**。修复后普通 focused turn/level **2/2**、相关回归 **5/5**、额外 level-user repeat **5/5**，ASan+UBSan direct **380/380** 加真实 turn/level **2/2** 且无 sanitizer/leak 诊断。修正后的普通 loopback 观测 620 条 present records、616 reconciles、617 matched contexts、583 idle steps，`present_x=predict_x=23.935257`、`last=acked=33`、`applied=acks=5`、exact convergence 1，corrections/failures/aligned mispredictions/timing resyncs 为 0；最终 sanitizer level 为 726 present records、722 reconciles、723 matched contexts、`present_x=predict_x=26.8252258`。这些计数是各自运行观测，不规定 canonical idle/present 数。中间一次 turn 只有 **246/255** samples，随后 turn-only、pair 和最终 pair 通过；该记录及预存警告不用于宣称所有网络时序敏感性消失。

**当前 `--connect` 没有 renderer/render loop。** `network_client_prediction_present` 证明 prediction mirror 中的真实本地投影，不是 GPU 或屏幕呈现证据。whole-slice 终审、完整 CTest/最终合同和远端交付尚未在本切片 Step 1 执行；不扩展为通用多人、动态 Cry、原生平台、跨机或全进程 Lua/core_app TSan。完整合同与变异细节见 `client_prediction.md` §15、`Implementation_Status.md` 和 `CRY-NETWORK-REMOTE-PREDICTION-PRESENTATION-001`。


## 2026-12-18：presentation 评审修复与完整代码 HEAD 证据

Whole-slice reviewer `agent-912` 找到 trace pair-change/equality defect。`a43bd93b915e063b10653f93b75d54c8684e1f07` 用持久 observation tuple 修正相同 refresh、authoritative-only change、equality 与 re-divergence 语义，`agent-913` 确认 ADDRESSED、无新破坏。三条确定性 refresh 记录分别覆盖首次差异、authoritative-only 新值和 equality 后重新分叉；相同 refresh 与 equality 本身不发射。真实 loopback 的完整 triple inequality、final stats/convergence/transport/ack 断言均通过，最后 emitted x 不再与 final `predict_x` 绑定。

GDB 另证明初始实现共享 `result` 会让 refresh success 覆盖 trace-failure sentinel，导致 FAILED 返回前仍发 ACK。生产修复 `320e6c212e9af7fc1f07e552137f030fc2ba4117` 使用独立 `refresh_result`，`agent-915` 确认 ADDRESSED；`remote_auth` **1/1 PASS（5.28 秒）**，`first=FAILED second=FAILED applied=1 acks=0 errors=0`。这是本 slice 的 ACK 生产回归修复，与下述测试夹具变化分开。

独立 full-suite projectile 失败来自 forward-only fixture 的 shooter 在 tick 208 仍下落并离开战斗区域，表现为 `projectile_blocked=1` 和缺 RETIRE。Test-only `fd244292e3351ed04729e9dce5189dda1838bda1` 仅让 `test_core_app_network_remote_projectile_production` 使用现有稳定 scenario，保留最初 25 个输入状态和所有生产断言；sibling registrations 不变。`agent-916` 确认 fixture stabilization 合理；production+siblings **4/4**、changed test **20/20（5.33 秒）**、sanitizer **1/1（0.75 秒，无诊断）**。这不是生产 projectile 修复。

Controller 在 clean committed code HEAD `fd244292` 完整构建和未过滤 CTest 为 **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（234.70 秒）**；skip 为 D3D12 dependency gate 和三个 core_app NM 能力合同。三项最终 contracts **3/3 PASS（49.35 秒）**，diff/status 干净，Task 2 Step 2/3 完成。另一次中间 full run 的 remote input fire sequence 曾缺 damage、孤立 rerun 通过；该观察和此前 246/255 turn sample 均保留，不宣称网络时序敏感性消失。

最终 documentation-HEAD 完整门禁（Step 4）与 push/remote identity（Step 5）仍 PENDING。可选 failure-injection/reset-drain hardening 和预存 tmpnam 警告保持 deferred；无 renderer/GPU、完整 CryENGINE parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论。


## 2026-12-18：turn direction ratio 与最新完整代码 HEAD 验证

前文 `6ea4ebe` 的 255-sample/indices-0/254 方案保留为 bounded-window 历史。最终 documentation-HEAD full gate 曾以 `only 144 rotated forward frames; need 255` 失败，但轨迹 x `0.984343588 -> 13.0454912`、z `0.0105429534 -> 1.51818609` 约 8:1，且 `moved_x=12.061147612 > 5`、`2 * abs(moved_z)=3.0152862732 < moved_x`。这证明固定窗口仍把连接时长混入方向判断。

当前 test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 要求至少 8 个 rotated samples，比较 first/last full trajectory，`moved_x>5`，并直接要求 **`2 * abs(moved_z) < moved_x`**。全部 rotated/no-unrotated wire 断言保持；这是测量修正，不是生产变化或削弱方向要求。`agent-917` 确认 ADDRESSED、无新破坏。普通 turn/level **2/2（0.58/0.62 秒）**、turn **20/20（12.92 秒）**、Snowflake ASan+UBSan turn/level **2/2（0.94/0.79 秒，无诊断）**。

Controller 随后在 clean committed HEAD `4757c8a4` 完整构建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（227.91 秒）**；四个 skip 为 D3D12 dependency gate 和三个 core_app NM 能力合同。三项最终 contracts **3/3 PASS（48.18 秒）**，diff/status 干净，Task 2 Step 3 在该最新 code HEAD 完成。既有 prediction mirror、tuple trace、`refresh_result`、stable projectile fixture 和此前 gate 证据保留。

中间 fire-sequence 缺 damage、246/255 turn sample 及其它时序观察继续保留，不宣称所有网络时序敏感性消失。Step 4 最终 documentation-HEAD 完整门禁和 Step 5 push/remote identity 仍 PENDING；可选 failure-injection/reset-drain hardening 与预存 tmpnam 警告保持 deferred，无 renderer/GPU、CI、动态 Cry、原生平台、跨机或完整 CryENGINE parity 结论。

## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-23）：生产客户端播放对端语音

在既有 `0x4007` relay → `BreakVoiceMixer` 之后，生产客户端新增 AudioSystem PCM 输出。`--connect --voice-relay` 是播放 opt-in；不带该选项的客户端仍只更新原统计。`--audio=null` 提供显式无声后端，`--audio=device` / `--audio-device` 选择真实输出，但 Null fallback、未知名称和 record 都拒绝。Snowflake、relay wire、消息 ID 和服务端转发不变。

每条合法 relay 的 mixer 初始化同时懒建 PCM stream。普通与 concealment 帧全量写入，部分写入按 1 ms 间隔等待，单帧上限 2000 ms，失败经 tick/flush 返回。AudioSystem 由生产 `run_remote_client` 持有，remote 仅借用；销毁顺序为 client/stream → AudioSystem。

证据分层：真实 mixer self-test 验证 concealed 和满 ring 超时；真实 peer + FAKE render 验证两路混合样本；生产 CLI + null 后端验证 relay/mixer/playback 计数一致。`test_core_app_remote_voice_playback`、`test_core_app_network_remote_voice_playback_null` 已加入 Snowflake 选择，实际远端执行仍取决于 runner/token。真实听测、跨机和声卡验收仍 NOT RUN。


## 补充（2026-12-23）：生产客户端接收服务端原生语音

`b480f844` 在 remote dispatch 接入既有 `0x4006`，使用独立 `BreakVoiceReceiver` 处理服务端 `--voice=fake|device` 发出的 BRV1/BRV2；`5ec11149` 增加独立 `voice_server_stream`。原生通道没有 session id，不进入要求非零来源的 `BreakVoiceMixer`；两条 PCM stream 由 AudioSystem 同时混音，不能把 PCM 串接当作混音。`f2e6912b` 同步 Snowflake 实际执行合同。

`CoreAppRemoteConfig.voice_server_receive` 零值默认关闭；生产 `--voice-relay` 显式开启，统计-only 测试可独立开启。关闭配置收到同一批原生/relay 时只保留 relay 行为，不创建原生 receiver 或 stream。原生 stream 沿用 relay 的 48 kHz 单声道、40 ms jitter、10 ms pop、最多 16 次追赶和 128 帧 flush。普通与 concealment 帧均通过同一有界写入 helper，统计行末追加 `voice_server_accepted/invalid/frames/concealed/peak`。旧 relay 的 sources/accepted/mixed/peak 不含原生帧；没有原生输入时新字段为零，没有播放配置时仍统计-only。registry 不支持的 outer 版本在 dispatch 前保持既有 protocol error/断开语义；合法 envelope 中的畸形语音只计 native invalid。

有效 RED 为 relay=42、protocol_errors=0 而 native accepted/frames/peak 全零；receiver 实现后 stats-only 通过。FAKE 播放 RED 为 native accepted=20、frames=20、concealed=1，但 playback 只有 relay 的 20 帧；真实生产服务端/客户端 RED 为 accepted=74、frames=68、concealed=70、playback=0。独立 stream 后普通 focused 与 ASan+UBSan focused 均 **10/10 PASS**。FAKE 证明原生加两路 relay 的真实混音峰值，生产 null 要求 `playback_frames = native_frames + native_concealed` 且样本为 480×帧数。移除 dispatch/pop/stream、共享 stream、跳过 concealment 均 RED 并恢复；提前销毁 AudioSystem 精确报 heap-use-after-free。

生产客户端麦克风采集与语音上行仍未交付；Opus、entity 空间化、真实听测、跨机与声卡验收仍 NOT RUN。Snowflake 选择数为 69 只是配置，远端执行取决于 runner/token；本机 FAKE/null 不提升为真实设备或完整 Cry VoIP parity。完整门禁与最终远端结果以 `Implementation_Status.md` 的实际记录为准。


## 补充（2026-12-24）：生产客户端语音采集与上行

`b9f4d678` 让 `CoreAppRemoteClient` 在 welcome 后启动借用的 `CoreAppVoice`，经既有 `0x4006` 编码发送 BRV2；`c181bc60` 让生产 `run_remote_client` 按 `--voice=fake|device` 创建并拥有 capture/reference。`core_app_voice_default_config` 与普通 core_app 共享，fake reference 与输出 AudioSystem 分离，真实设备使用 worker。默认 `--voice=off` 没有 capture/worker，既有原生接收与 relay 播放不变。

上行循环复用现有 fake 440 Hz 注入、reference render、手动/worker 两种泵和队列。新增 `voice_capture_frames/frames_sent/sequence_gaps/send_failures`，其中 capture 取 `CoreAppVoiceStats.produced`，包含尚未 pop 的队列项。停止时只有 run 结果为 OK 才 drain；FAILED/CLOSED 不重试失败帧。正常 socket CLOSED 不冒充 send failure，真正编码/发送失败显式传播。销毁顺序为 stop/join → client → capture → fake reference → 输出 AudioSystem。

TDD 先得到 peer 收不到 `0x4006`、capture/sent=0；随后得到生产 server received/relayed=0 和 fake 未带 relay 未明确拒绝。真实 peer 独立解码 20 帧并覆盖 fake threaded worker；真实三进程 sender→server→receiver 验证至少 20 帧、发送端无 echo、接收端非零 PCM 和完整 playback 计数。普通与 ASan+UBSan focused 均 **13/13 PASS**，两个上传回路各连续 20 次通过。去掉启动、fake 注入或实际发送、失败计成功、runner 不创建 capture 均判红；提前销毁 capture/AudioSystem 在 ASan 下精确报 use-after-free。

`test_core_app_network_remote_voice_upload` 和 `test_core_app_network_remote_voice_uplink` 已加入 Snowflake 选择，当前选择数为 75，只是配置，不是远端执行证据。真实麦克风、扬声器、听测、跨机、Opus 和空间化仍 NOT RUN。完整 CTest、最终合同与远端结果以 `Implementation_Status.md` 的实际记录为准。


## 补充（2026-12-24）：语音上行评审边界修正

独立审查后，未发帧口径改为队列容量加一（当前 17）：16 个 SPSC 项加当前已弹出未发项，边界自测精确产生 produced=17、sent=0、send_failures=0。threaded worker 原始错误先于 fake inject 返回，stop 的 UNAVAILABLE 可覆盖 generic FAILED/REJECTED。`voice_drain` 在 peer 保持连接时验证 produced=sent=8，删除 stop 中 pop 会同时使客户端和 peer 失败。

`core_app_remote_capture_create` 直接消费生产配置：显式 `--voice-null-capture` 允许 Null 输入，未知名采集设备 REJECTED，未显式 Null 时默认 Null fallback 为 UNAVAILABLE 且输出为空。后端 override 只在测试构建中启用，生产路径不变。`agent-950` 最终 Ready to merge: Yes，无剩余 Critical/Important/Minor。


## 2026-12-24：每个 World 连接只公开自己的预测槽身份

`core_app --network --world-replication --prediction --prediction-identity-self-only` 在传输前视图中只保留当前连接自己 prediction slot 的组件 10（`key_id`）。其它实体是否进入视图仍由原 AOI、同组、level-user 和持久身份 scope 规则决定；即使其它槽实体可见，其组件 10 也被移除。自己的身份保留，未知连接与未分配槽不得到组件 10；身份目录重连迁回原槽后，新连接只看到自己的身份。权威 World、组件 10 类型、统一 schema/hash 规则、BRWD/aspect 线上布局和 Snowflake 均不变。

该选项默认关闭，要求 World replication 和 prediction，拒绝与 `--prediction-anonymous` 或 `world_use_legacy_publish` 组合；`--connect` 仍拒绝服务端专用配置。联合实体/组件视图同时接入 Runtime publication 和 reliable log，full/delta、OVERLOAD resume 与可靠 epoch 消费沿用既有 Session 合同。这里没有实现第三套发布路径，也不支持 self-only 经 legacy fallback 绕过过滤。

这是 Break 新增的按连接隐私边界，不宣称参考引擎具有同名选项或字段，也不是任意组件/用户的通用 ACL。真实测试 `test_core_app_network_world_prediction_identity_self_only` 与 `test_core_app_network_world_reliable_prediction_identity_self_only` 使用两个不同设备身份经固定 Snowflake TLS/AUTH-v2 连接，A/B 对称检查自己的非零身份和 foreign identity=0，并保留 AOI 进出、full/delta、ACK/恢复及协议错误断言。B 的每次实际 attempt 应用都执行身份检查，首次看到自己的身份后的缺失、重复或错槽也会失败，不会被后续正确快照掩盖。恢复后的两项 **2/2 PASS**，加上默认公开、匿名和 interest 的兼容选择 **7/7 PASS**。

三项生产变异取得区分性证据：组件谓词全部保留使两项均 RED；adapter 不安装组件谓词使两项均 RED；仅 reliable log 漏接时 publication GREEN、reliable RED。每项精确恢复并重跑 GREEN。CI 的固定 Snowflake 执行选择现为 **75** 个唯一测试名，名称与执行语义合同已复核；本地 label 数为 95，二者不是同一口径。

这些证据仅为本机 Linux loopback。跨机、公网、原生 Windows/macOS、实体设备、远端 Snowflake、通用访问控制和完整 CryENGINE parity 均未因此交付；CI 实际结果不预写。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 2026-12-24：BRWD/v2 每连接持久身份接收

`0x400A`/`0x400B`、BRFG、envelope、认证 phase 和固定 Snowflake 不变。BRWD/v2 在 BRWD payload 内扩展身份语义：72 字节头、既有 17 字节 World record header，以及后续 17 字节 BIND/UNBIND 记录。full 携带完整 id→Entity 集，delta 携带精确变更和最终映射 hash；v1 与 BRWC/v1/v2 控制格式保持兼容。

每个接收连接独立持有映射。full/delta 只有在 target snapshot、身份一一对应、实体存活、容量和 hash 全部通过后才一起提交 World/map/baseline；错误包保留 last-good 并产生 NEED_FULL，不生成成功 ACK。A 的提交不污染 B，B 的错误或恢复也不改变 A。close/reopen 清空，rebaseline 在新 full 成功前保留最后确认值。

`world_session_two_sockets_apply_independent_brwd_v2_identity` 使用两个真实 TCP socket 和既有 Snowflake Session 回路，反序且重复 BRFG 分片后分别 drain：A 为 100/200，B 为 300；A 重绑 100 并删除 200，B 重绑 300；B 的 hash 篡改仅使 B NEED_FULL，A 正常 delta/ACK；B 随后 full 恢复并再应用 delta。最终 applied=7、rejected=1、need_full=1、drained=8，loopback **11/11 PASS**，普通和 ASan+UBSan+LSan focused 均 **6/6 PASS**。

该证据仅限本机 Linux socket/Session，不是 TLS、core_app、跨机或生产自动发布验收。aspect、core_app/Runtime adapter、权威映射自动生成 outbound、跨 World 换级迁移和完整 CryENGINE parity 仍开放；远端工作流结果不预写。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
后续审查补充分段恢复：客户端显式记录 capture active，connect、公开 step 和每次 run 都按需幂等启动，stop 后清状态。同一客户端先 `run(...,1)` 再 `run(...,2)`，手动与 threaded 均返回 OK，第二个 World 包被应用且发送帧数增长，不再因 capture 只在首次 connect 启动而停止上行。`test_core_app_network_remote_voice_upload` 新增 `voice_world`/`voice_world_threaded` 两个真实服务端场景；本轮还把漏出 CI 的 `test_core_app_remote_voice_playback_unit`、`test_core_app_remote_voice_options` 纳入 Snowflake 选择。

生产弹丸回路补充两项关闭稳定性约束：`test_core_app_remote_server_launch.cmake` 等 `fire.report` 与 `production.ready` 都存在后才启动服务端，两个客户端因此已在等待端口，不会错过服务端退出前删除的端口文件。保留原始 stdin 管道，fire 仍等待生产接收端 clock-offset 后连接，生产端保持 session 1、fire 保持 session 2，`launcher_eof` 语义不变。客户端记录 poller 当前读写掩码，只有方向变化才调用 `SnowPollerMod`，避免 kqueue 在每次等待前递增注册代次、丢弃两次等待之间排队的 EOF。原 `.scenario` 不延长，避免改变重力和角色轨迹。最终方案单发真实回路连续 **100/100**，临时 close 记录确认两个 accepted fd 均关闭成功。

## 2026-12-25：RELOAD 的几何与停止边界复审

上述启动屏障不是永久无间歇失败证明。复审又观察到首发被地形阻挡、第二代被 `DynamicWall` 遮挡，以及 accepted fd `close(rc=0)` 后接收端仍 `ESTABLISHED` 的情况。RELOAD 改用已有的近距 `core_app_remote_fire_view_server.scenario` 生成独立输入，在 tick 500 插入一次 `level`，并在 501–530 连续前进以处理换级后的位置和速度重置；原 lifecycle 场景及 INFLIGHT/LETHAL 不变。两发前保留 25 个实际 fixture frames，并等待 User 进入 `z=2.4..2.6` 且目标 `z>2`，避免把地形或墙遮挡误判为生产命中错误。两代 shot/damage/retire、统计和协议断言均未放宽。

关闭路径同时补齐写方向 EOF：adapter 先完成当前输出，在写缓冲为空时执行 `shutdown`，然后设置 close；reactor stop 在 driver 退出后、后端连接句柄销毁前对有效连接兜底关闭写方向，避免与关闭回调或 fd 复用并发。Snowflake 源码和 pin 未修改，普通 close-after-flush 不变。清除所有临时诊断后，RELOAD 连续 **100/100 PASS**；独立 scoped 复审未发现锁顺序或夹具语义问题。这些证据仍不覆盖所有负载、跨机或原生 Windows。


## 2026-12-25：BRWD/v2 权威身份的生产双连接验收

实现提交 `ec6b0189`、`7b15a7a3`、`7333dc3e` 和 `132211c4` 将既有 BRWD/v2 接收事务扩展到发布与 core_app。`identity_publisher` 是调用方借出的权威源，不是共享可变接收 map；attempt clone 后按 target 实体集合过滤，history/confirmed 同时保存 World/map。S1 已确认、S2 未确认时 S3 仍以 S2 为共同基线，ACK/full/close/rebaseline 同步推进或释放两项。默认 NULL publisher 继续 v1。

full 携带完整 BIND 和目标 hash，delta 精确表达 UNBIND/BIND；空身份变化不分配记录数组。clone/编码/容量失败不创建 attempt，delta 编码失败与分片失败不得回退为 full，OVERLOAD 后重试冻结字节。可靠日志仅在 OK 或 OVERLOAD 且 attempt 确实存在时消费 epoch；clone、delta 和分片三类 no-attempt 故障均保留原 epoch。`--world-identity` 默认关闭且要求 World replication，固定 id 1/2、预测槽 3–10 与 `client_view_ids` 独立，生产 `--connect` 以同开关启用接收映射。生产 `--connect` 的专用身份回路与独立测试客户端证据不混称。

`test_core_app_network_world_identity` 和 `test_core_app_network_world_identity_reliable` 使用两个不同设备身份、真实 TLS/AUTH-v2、core_app 服务端和独立 World Session。A/B 的固定对象与可见预测槽均可正反映射；B 断开令 A 的 id 4 消失，重连后恢复。仅 A 的 BRFG 分片被重组为合法帧但篡改 identity hash，A 的 World/map/baseline 保持 last-good 并请求 full，B 正常应用 delta。A full 恢复后继续 delta。

publication 必须捕获实际 UNBIND 和 BIND；reliable 在慢读者逐出后允许 full 重同步到相同状态，并在 NEED_FULL 前已排队的过期 delta 上继续拒绝到 full，不把合法逐出当成每迁移必有 delta。普通关联选择（两项新场景、CI 语义、world、world_reliable、prediction_interest、loopback）**7/7 PASS（113.85 秒）**。Clang ASan+UBSan+LSan 下 recovery、loopback、map 和两项生产场景 **5/5 PASS（45.97 秒）**，无地址、泄漏或 UB 诊断。

不同实体的历史重绑由 Session 真实 socket 覆盖，生产固定对象和预测槽不为此新增虚假改绑入口。aspect、跨 World 换级身份迁移、共享 live World、跨机、原生平台与完整 CryENGINE parity 未因此关闭。独立 scoped review（含最终测试环境修正复核）为 **Ready: Yes**，无未关闭发现；完整 CTest、fuzz 和远端工作流结果以 `Implementation_Status.md` 的实际记录为准。


## 补充（2026-12-25）：Aspect 持久身份与 BRA2

`af63fbea`、`313e3213`、`4d68398c` 在既有 `BreakAspectStore`、AOI scheduler 和 `BreakAspectSession` 上交付可选持久身份；`6683c673` 只把 core_app 的六处 `BreakAspectStoreConfig` 显式补为 `persistent_identity=false`。代码锚点是 `break_aspect_object_bind_identity`，另有 `break_aspect_object_identity` 与 `break_aspect_object_find_identity`。零初始化、默认配置以及启用但未绑定的对象都继续输出原 BRA1；schema hash、BRFG、消息 ID `0x4009` 和固定 Snowflake 不变。

BRA2 只在 Store 显式启用且对象已绑定非零 u64 身份时使用。固定头字段的精确字节布局如下，后续 varint 与值规则完全复用 BRA1：

```text
offset  0..3   magic = "BRA2"
offset  4..11  schema_hash:u64le
offset 12..19  object_id:u64le
offset 20..27  persistent_id:u64le（非零）
offset 28..    record_epoch:varuint || kind:u8 || aspect_mask:varuint || values...
```

BRA1 的 `record_epoch` 仍从 offset 20 开始，没有为身份预留字节。BRA2 的 33 字节 golden 使用 `persistent_id=0x0102030405060708`、epoch 1、DIRTY、mask 2 和 U32 值 300，依次断言身份字节位于 20..27、epoch/kind/mask 位于 28/29/30、值字节 `ac 02` 位于 31/32。持久身份开关和 id 均不进入 schema hash；增加的 8 字节仍受原有包容量、分片和带宽预算约束。

身份在一个 live 对象生命周期内只能绑定一次：同 id 重绑幂等，改绑或与其它 live 对象冲突返回 REJECTED；DORMANT/DESTROY 控制记录不会退休身份。只有显式 `break_aspect_object_destroy` 退休 generation 后，合法 create/adopt 得到的 gen2 才能复用同一 id，旧 gen1 包仍返回 STALE。

接收端仍先按线传 handle 找到已 pre-adopt 的 live 对象，未绑定对象可从合法 BRA2 学习身份。`break_aspect_apply` 在提交前完成 magic、schema、身份冲突、handle、kind、mask、全部值、精确包结束以及 record epoch/hash 检查；只有整包成功才同时提交身份、值、active mask 和 record epoch/hash。BASELINE/DIRTY 与 DORMANT/DESTROY 控制记录遵守同一原子边界，后续 BRA1 不清除已学习身份。**不会按 persistent id 选择另一个 handle、自动创建对象或执行跨 World/跨 handle 隐式迁移。**

AOI enter/stay/leave 继续走同一 encode/fragment/publish 路径和显式 epoch owner，同步路径不分配内存。Tasks 1–3 的实际验收为 direct `22/22`、AOI replication `11/11`、真实 socket Session `13/13`，最终 focused CTest `5/5 PASS`；真实主路径为 socket AUTH → Session handler → BRFG bridge/reassembly → owner `break_aspect_session_drain` → `break_aspect_apply`，没有直接注入 completion。bridge 的新增去重仅覆盖仍在 completion 队列中的合法单片完整重传，其它完成后重传边界不由本切片扩张。

本项不交付 core_app aspect 持久身份生产启用或自动权威身份生成，不交付跨 World/跨 handle 迁移、共享 live World、权威 simulation 合并或完整 CryENGINE parity。Task 4 的最终门禁与远端结果以 `docs/Implementation_Status.md` 的实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：core_app Aspect 持久身份生产接线

`962d3576`、`fcce8ad5`、`39dfa21a` 将既有 BRA2 能力接入 core_app 生产配置和接收路径。`--aspect-identity` 默认关闭，独立于 `--world-identity`；服务端显式开启时要求 `--aspect-replication`，在 authoritative/inbound 两个 Store 中把固定 handle `{1,1}`、`{2,1}` 分别绑定持久 id **1/2**，绑定失败沿用启动失败回收。未开启时对象身份为 0，原 `test_core_app_network_aspect` 仍逐字要求 **BRA1**。

实际验收分为两种拓扑，不能混称：

1. **生产服务端 → 独立测试客户端**：真实 `core_app --network --aspect-replication --aspect-identity` 与 `test_core_app_net_client aspect-identity` 经 TLS/AUTH-v2、BRFG 重组和真实 apply 学习 id 1/2，并验证反查仍指向原 handle。默认 `aspect` 与 identity 两项新旧回路 **2/2 PASS（48.47 秒）**；Task 1 transport 为 **190/190**，最终配置/CLI focused **2/2 PASS（10.84 秒）**。
2. **canonical 测试 peer → 生产 remote**：`test_core_app_remote_peer` 只在其权威源绑定自定义 source id `0x1122334455667788`（**1234605616436508552**）和 target id `0x2233445566778899`（**2464388554683811993**）。生产 `core_app --connect --aspect-identity` 及公共组件 driver 只 pre-adopt 两个固定 handle，不预绑期望 id；合法 BRA2 经 owner drain 后才学习上述自定义 id。正例最终 applied/drained=3/3、rejected=0、duplicates=1、target epoch=2、health=92、flags=0、convergences=1。Task 3 direct **10/10**，最终联合 focused **10/10 PASS（32.08 秒）**。

自定义 Aspect id 不替换 BRCE 身份：正例的 Aspect/combat target 仍为既有 handle-derived id **4294967298**，以自定义 persistent target id 查询 Aspect 或 combat 状态均失败，BRCE 线格式和事件顺序未改。`combat_aspect_identity_ready` 对启用和未启用身份的生产 remote 重放同一 snapshot/full/ACK、SHOT/DAMAGE 及完整 BRA2 baseline（合法重复首片）。启用方 applied/drained=1/1、duplicates=1、source identity=0、target identity=**2464388554683811993**、epoch=1、health=93、convergences=1；未启用方以 rc=2、`errors=1` 结束，保留 World applied=1 和 SHOT/DAMAGE health=93 prelude，而 Aspect initializations/applied/rejected/drained/projection/identities 全为 0。首个 completed packet 在任何 Aspect commit 前被拒绝时会销毁半初始化 receiver；直接 disabled-open 同样返回 INVALID 且 receiver=NULL。

macOS Snowflake 精确选择的本地注册由 77 增至 **79**，两个新 CTest 注册 **2** 项，执行语义合同 **1/1 PASS**；这是本地选择/合同证据，不是远端 CI 通过。Tasks 1–3 未运行完整仓库 sanitizer、完整 CTest/fuzz、七项合同或最终 HEAD archive，Task 4 的实际结果见 `docs/Implementation_Status.md` 本切片记录。本切片远端 CI/Windows/Proton/QUIC/Snowflake **NOT RUN**；全进程 Snowflake/core_app TSan **NOT RUN**。

这里只关闭固定 core_app Aspect 身份的生产接线。动态身份分配、跨 World/跨 handle 迁移、共享 live World、权威 simulation 合并仍未交付；persistent id 不会自动创建对象或改选 handle。两种既有回路不组成**生产服务端/生产客户端专用 Aspect 回路**，该拓扑仍 **NOT RUN**。跨机、公网、原生实体平台、QNX、`#326` 和完整 CryENGINE parity 也保持开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：生产双端 BRA2 身份回路

`cd15cad9` 参数化既有 `test_core_app_remote_projectile_production.cmake` 三进程拓扑，新增 `test_core_app_network_remote_projectile_production_aspect_identity`。拓扑是生产 core_app 服务端、生产 `core_app --connect --aspect-identity` 接收端和独立开火端；独立开火端只驱动战斗，不冒充第三个生产客户端。服务端同时 opt-in，生产 remote 从真实 BRFG/BRA2 学习 source/target id **1/2**。

此前生产 projectile 场景已经覆盖同一生产双端拓扑的 BRA1 Aspect apply/drain、health 和 BRCE 收敛；本节补的是该拓扑的 BRA2 身份证据，而不是首次出现任何生产双端 Aspect 回路。原 default/reload/inflight/lethal 继续默认 BRA1，新增身份统计必须为 0/0，新项必须为 1/2，并绑定同一完整最终 stats 行检查。

TDD 中，launcher 未接线时新项功能完成但身份 0/0，按预期 RED；接线后新旧 **2/2 PASS**。临时只关闭生产 remote 的身份开关，服务端 BRA2 使接收端 `runtime returned INVALID`，新项 RED；精确恢复后再次 **2/2 PASS（2.69 秒）**。CI Snowflake 选择由 79 增至 **80**。完整门禁和远端结果以 `docs/Implementation_Status.md` 实际记录为准；动态迁移、共享 live World、跨机和完整 parity 仍开放。


## 补充（2026-12-26）：Aspect AOI Real 两阶段退休与真实 Session 验收

`1a75065f` 在既有 `BreakAspectReplication` 上交付 `break_aspect_object_retire` 与 `break_aspect_object_retirement_pending`；`c400df77` 和 `585b59bc` 分别补充多连接/失败/BRA2 直接验收和真实 AUTH/BRFG/TCP Session 验收。BRA1/BRA2、BRFG、消息 ID、record epoch/hash、远端 DESTROY 语义和固定 Snowflake 均未改变。

第一阶段只在 owner 线程启动退休：非法 handle 返回 `INVALID`，未知、已完成或旧 generation 返回 `STALE`，重复 retire 幂等返回 `OK`。对象先移出空间索引，移除失败则保持 active；随后 Real 标记 retiring，普通 setter/`set_flags` 返回 `STALE`，旧 AOI enter/stay 不能重新建立 baseline。每个已发送 baseline 的连接把 pending leave 武装为 DESTROY，已有 DORMANT 也升级为 DESTROY；尚未发送 baseline 的 Ghost 直接清零。

第二阶段复用既有 sync、预算、分片和重试路径发送 DESTROY。预算不足或发送回调失败保留 pending；一个连接完成后不为另一个连接重复发送。只有所有仍连接 Ghost 都没有 `baseline_sent` 和 `pending_leave` 时，最终扫描才销毁本地 Store 对象并清 Real；disconnect 清 Ghost 后也执行该扫描。扫描不分配内存，sync 错误返回不执行最终扫描。发送回调次数与对端成功 apply 次数分开记账，既有部分发送/失败后重试仍不冒充 exactly-once。

直接验收最终为 replication **21/21**，覆盖无连接立即完成、空间移除失败、可见/不可见连接、DORMANT 升级、每连接独立失败与重试、disconnect、多 Real 预算恢复、旧 gen1 包和 gen2 显式 adopt 边界。真实 Session 验收最终为 **16/16**，其中 BRA1/BRA2 单连接用例穿过真实 AUTH、AOI scheduler、BRFG/TCP socket、bridge completion 和 owner drain：网络到达但尚未 drain 时远端值/active mask/identity 不变，drain 后 active mask 清零；双真实 socket 用例证明 A 完成后 B 未 sync 时本地仍 pending，B close 后再显式 replication disconnect 才完成。Task 1 的新 API 编译 RED、Task 2 的四项生产变异 RED/恢复 GREEN、Task 3 的双连接真实 socket 变异 RED/hash 恢复 GREEN 均留有实际记录。

这里退休的是**权威本地 generation**，不是远端 generation 或持久身份迁移。远端 DESTROY 仍只清 active mask，BRA2 identity/find_identity 保留原 handle；本地最终完成后的 gen2 槽位复用不会让远端自动 adopt gen2，旧 gen1 包仍为 `STALE`。跨 World/跨 handle 迁移、共享 live World、core_app 自动退休、权威 simulation 合并和完整 CryENGINE parity 仍开放。本切片的本地最终门禁按实际结果记入 `docs/Implementation_Status.md`，远端推送和工作流结果不预写。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：Aspect 显式跨 handle 身份切换

`2591fbec` 在 `BreakAspectStore` 交付 `break_aspect_object_migrate_identity(store, source, target, identity)`。这是 owner 线程在同一个 Store 上的显式本地操作：不发送数据、不调用 AOI、不分配内存，也不由网络包自动触发。全部校验在首次写入前完成：NULL/非 owner 或未启用 persistent identity、零 id、非法/相同 handle、未知或过期 source、source 未绑定或 id 不符、防御性 live-id 冲突、不同槽 used target（包括空 placeholder）、过期 target generation、同槽非严格下一代及 `UINT32_MAX` 换代溢出均按既有错误分类返回。任一失败都保持 source/target 的身份、值、active mask、revision、record epoch/hash 和 schema 状态不变；通过全部预校验后的提交路径没有分配、I/O、回调或其它失败点。

同槽切换要求 `target.generation == retire_generation(source.generation)`，成功后以 target generation 重建该槽。不同槽切换要求 target 未使用且 generation 不低于该槽已退休 generation，成功后先按现有 destroy 规则退休 source，再初始化 target。两条路径都写入同一个非零 id，保留 schema lock/hash，并把 target 清为 fresh 状态：值不可读，active mask、value revision、record epoch/hash 全为 0。**不搬移旧值、active/revision、自动编码器历史或 record epoch/hash**；target 随后由新的 BRA2 **epoch 1 baseline** 建立新生命周期，旧 source handle 和旧包保持 `STALE`。

AOI/Session 的调用顺序是旧 Real 退休并完成 DESTROY，authority 注册替代 Real 并绑定同 id，remote owner 在计算或发送 replacement baseline 之前显式调用迁移 API，然后才发送 fresh baseline。未 cutover 的独立负例必须拒绝 gen2 baseline；成功用例不在主路径先发送会被拒绝的包，也不提供拒绝后的自动重发。真实 socket 验收还分别检查网络到达但 drain 前 target 不变、drain 后新值和 epoch 1 生效，以及旧 gen1 BASELINE/DESTROY 经新 BRFG delta id 重放仍被拒绝且不改写新状态。

实际证据为 Task 1 缺 API 编译 RED 后 direct **27/27**；Task 2 同槽/异槽 AOI 组合 **23/23**，fresh-epoch 变异取得 **22 PASS + 1 FAIL** 并按 SHA-256 恢复；Task 3 真实 Session **18/18**，stale 误记 applied 的变异取得 **16 PASS + 2 FAIL** 并恢复。Task 2 审查补强的异槽重放后 identity 与 BRA2 magic 断言位于 `cfa3929e`。本项只提供**单连接显式编排**所需的 Store 原语；多连接须由各 Store owner 分别调用，不提供自动、多连接或跨 World 编排，也不交付 core_app 自动替换、共享 live World、权威 simulation 合并或完整 CryENGINE parity。Task 4 的本地最终门禁以 `docs/Implementation_Status.md` 的实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：迁移 automatic-encoder 直接探针

`ecc11c99` 在 `test_break_online_aspect` 增加 `aspect_identity_migration_resets_nonzero_automatic_encoder_history` 与 `aspect_identity_migration_rejection_preserves_automatic_encoder_history`。探针先通过公开 `break_aspect_encode` 建立 epoch 1 baseline 和 epoch 2 DORMANT 的真实 high-water/hash，再覆盖同槽/异槽成功后的 fresh epoch 1，以及同槽错误下一代、异槽 used-target 失败后的原包重放和严格下一 epoch。BRA2 epoch 直接按既有 golden 的字节 28 验证，完整包比较和 apply 继续检查编码一致性。

正确实现首次即为 direct **30/30**、focused **5/5**，没有生产 RED 或生产代码改动。临时保留目标 `encoder_epoch/hash` 时，同槽与异槽成功探针均 RED；临时在同槽拒绝分支清 source 历史时，保留探针 RED。生产文件恢复前后 SHA-256 均为 `f53da11847e074eea792c00c6e6d4f6458f344adf755d0a4d06965fa224f687b`，恢复后 **30/30**。这关闭的是此前 deferred Minor 的直接覆盖缺口，不新增自动迁移、跨 World、多连接协调或共享 live World 能力；完整门禁以状态文档实际收据为准。


## 补充（2026-12-26）：Aspect 显式跨 Store 身份 handoff

`145858cf` 新增 `break_aspect_object_migrate_identity_across_stores(source_store, source, target_store, target, identity)`。两个 Store 必须不同、由当前线程持有、启用 persistent identity 且 schema hash 相同；source/target 完整 handle 必须不同。相同 handle 会让旧 World 的 epoch 1 BRA2 在目标 Store 看似合法，因此直接 REJECTED。source gen max 返回 OVERLOAD，used target/双 Store 任一处 live-id 冲突返回 REJECTED，旧 target generation 返回 STALE。所有校验先于任一 Store 写入，失败保持两个 Store 的身份、值、active/revision、record/encoder 历史、generation 和 schema 状态不变。

成功按 destroy 规则退休 source，并整体初始化 target：只延续非零 id，不搬值、active/revision、record 或 automatic encoder 历史。target 从无可读值和全零 fresh 状态开始，随后由所属 World 的 authority 发送 BRA2 epoch 1 baseline。旧 source 包不会命中不同 target handle；主验收中为 STALE，若 source handle 在目标 Store 属于其它 live 对象，则按既有身份冲突返回 INVALID，两种情况都不得修改 replacement。

`d0fa9310` 用两组独立 scheduler/remote 验证 no-handoff 负例和 handoff 主路径：未切换时 gen2 baseline STALE；切换后 health=63、record epoch=1，旧 BASELINE/DIRTY/DESTROY 在两个 remote Store 都失效，后续 STAY 无重复发送。`6954240f` 使用两个独立真实 AUTH/BRFG/TCP Session/socket：replacement 到达未 drain 时值/epoch 不变，drain 后 health=63、signed=-63、epoch=1；第一条连接保存的旧 BASELINE/DESTROY 经第二条真实 socket 重放均被拒绝，最终 applied=3、rejected=2、drained=5。

direct **35/35**、replication **25/25**、Session **19/19**、focused **5/5**。相同-handle 变异为 **34 PASS + 1 FAIL / 35**，Session 误计 applied 变异为 **16 PASS + 3 FAIL / 19**，均按原 SHA-256 恢复。本项只交付单 owner 应用显式编排的身份 handoff，不交付值/状态/schema 转换、自动/多连接协调、跨进程事务、core_app 自动换 World、共享 live World 或完整 CryENGINE parity。最终门禁和远端结果以状态文档实际收据为准。


## 补充（2026-12-26）：Aspect 显式跨 Store 状态接续

`8ce7ef59` 新增 `break_aspect_object_migrate_state_across_stores`，与身份 handoff 共用完整双 Store 预校验和无失败提交。两个 Store 仍须同 owner、同 schema hash、启用 persistent identity 且 source/target 完整 handle 不同。成功退休 source，并给 target 同一 id、active Aspect 原始值/长度、active mask 和 dormant；未激活历史字节不复制。目标 value revision、record epoch/hash、automatic encoder epoch/hash 全为 0，第一次自动 baseline 仍为 BRA2 epoch 1。

状态路径复制最多 64 个 active Aspect，无分配、I/O、回调或晚期失败。U32/I32/F32/BYTES 均按 schema 编码复制，active 零长度 BYTES 保持读取 OK/size 0；source/target value stride 可以不同。dormant 也接续，后续 baseline 的 dormant 处理保持现有 apply 规则。

handoff 后 active 值在 target 立即可读，但 record epoch 为 0。目标 authority 仍可发送不同 baseline 值，现有 apply 会提交 baseline；API 不同步 authority、不保证双方自动一致。`1eeda199` 将真实双 socket 测试参数化：原身份路径 baseline 前无值，状态路径 health=63、signed=-63、active mask 已接续而 record/revision 为 0；到达未 drain 时 record 不变，drain 后 record=1、revision=0。旧包 applied/rejected/drained 计数和后续 STAY 完全共用。

direct **39/39**、Session **20/20**、focused **5/5**。漏拷值变异为 **36 PASS + 3 FAIL / 39**，误复制 record/encoder 为 **37 PASS + 2 FAIL / 39**，屏蔽 active mask 的真实 Session 变异为 **19 PASS + 1 FAIL / 20**；均精确恢复。该能力不是版本化 blob、跨进程持久化、schema 转换、自动/多连接协调或共享 live World。最终门禁以状态文档收据为准。
## 补充（2026-12-26）：迁移耗尽与退休交付复审

两条身份迁移路径现在都拒绝已退休的 `generation=UINT32_MAX` target，返回 `OVERLOAD` 且在任何 source/target 写入前退出。普通 create 已禁止该槽复活；迁移也遵守同一边界，避免清空 epoch 后让相同 handle/id 的旧高 epoch BRA2 覆盖 replacement。同槽从 `UINT32_MAX-1` 到 `UINT32_MAX` 的合法下一代不受影响。两个新用例在旧实现上实际为 **35 PASS + 2 FAIL**，修复后 direct **37/37**，同时验证 target 槽快照、source 自动编码历史和旧包拒绝。

退休调度新增独立的 baseline attempted 状态：每次发送回调前标记，只有完整成功才设置 baseline_sent。这样基线已交付但回调随后报错时，retire 仍会安排 DESTROY 并保持 pending，直到控制记录成功或连接断开；普通 baseline 重试不视为已确认成功，leave/reentry 也使用同一可能交付边界。新增用例先证明远端已应用 baseline，再验证 DESTROY 和最终退休；旧实现为 **25 PASS + 1 FAIL**，修复后 direct **26/26**，相关网络/Session focused **10/10 PASS**。


## 补充（2026-12-26）：Aspect 普通换级的每连接 baseline

`43198d75` 新增 `break_aspect_replication_force_baseline(replication, connection_id)`。owner 和连接校验通过后，它只把指定连接所有 ghost 的 `baseline_sent` 清为 false；`baseline_attempted`、dirty mask、pending leave、AOI scope、Real、其它连接及发送历史不变。API 不分配、不编码、不回调也不立即发送，下一次既有 AOI sync 才按原预算、分片和 BRA1/BRA2 路径发送完整 active baseline。post-delivery/retire 状态和 pending leave 不因 force 被清除。

`80f01bc6` 在 core_app 保存最高已见 level 与每 slot `aspect_synced_level`。只有非零旧水位落后于全局最高 level 时才请求 force，并在请求成功后推进水位；水位 0 的首次连接和换级后迟到连接都走既有首次 baseline。相等或回退 level 不触发，close 清对应水位。force 后的实际预算不足或发送失败仍由 `baseline_sent=false` 在后续 sync 重试，不重复 force；普通换级不重建 Store，persistent id、完整 handle、schema hash 和 authority value revision 保持不变。

网络到达仍只进入既有 BRFG/Session completion 队列，远端 owner 调用 `break_aspect_session_drain` 并成功 apply 后才推进 record epoch 和投影；请求、发送、送达与 apply 不是同一计数。私有 `network_aspect_stats.level_baselines` 只统计成功返回的换级 force 请求，不统计分片送达或远端 apply。

真实 `test_core_app_network_remote_aspect_level` 使用生产 core_app 服务端、正式 `core_app --connect`、固定 Snowflake、TLS/AUTH 和真实 socket。无键盘输入 scenario 仍允许自主 chaser 产生合法自然位置 dirty；测试不添加伤害或 dirty 驱动，也不要求换级后恰好一个投影，而以服务端 `level_baselines=1` 鉴别接线，并检查正式客户端最终 health/flags、identity、applied=drained 和 drain 后 record 推进。旧实现因缺该请求计数而 RED，跳过 force 的变异使单元与 E2E 同时 RED。

Task 1 缺 API 的 C/C++20 编译 RED 后，最终 direct **41/41**、replication **28/28**、Session **20/20**、link **1/1**、core transport **191/191**，Task 2 真实组合 **6/6**，CTest 注册 **732**。本项只交付普通换级重发；自动跨 Store/跨 World 持久化、自动多连接 handoff、跨进程事务、共享 live World 和完整 CryENGINE parity 继续开放。Task 3 完整门禁与 clean 结果以 `docs/Implementation_Status.md` 的实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：服务端武器射程上限

`1fda992f5af83762741addde73a1cb0f45698e56` 把权威 `max_distance` 放入 `BreakKernelWeaponDesc` 末尾并提供 owner-only 只读查询；`735603c0808ec964996fe4e2fe2c42849d33ef4a` 在 Session 进入 projectile/hitscan 分支前查询当前武器并收窄本地 BRCF 请求，core_app 的 User/Chaser 武器均显式配置 **2000.0f**。描述符 **0 只保留旧配置的无限射程兼容**，生产 core_app 不使用 0。注册拒绝负数和非有限值且保持原子性；查询失败不改输出，非 owner 返回 `REJECTED`。

较小客户端值不放大，较大客户端值封顶而不是协议拒绝，接受的合法开火继续走既有 ammo/SHOT/replay 规则。Session 是第一层：分支前收窄保证 server-origin 的声称点和 projectile 瞄准方向使用权威上界，hitscan 在 `resolve_server_aim` 后再限制几何长度。kernel combat 是第二层：不经过 Session 的直接宿主也在 hit provider 前封顶。两层分别由方向/长度测试鉴别，不能相互冒充覆盖。

有-origin 回归以客户端 origin `(100,0,0)`、服务端 origin `(0,0,0)`、请求 1000 和上限 5 计算收窄后的 claimed `(100,0,5)`，逐分量检查 ray 方向，并要求最终 ray 长度为 5。无-origin 覆盖 100→5 与 2→2；kernel 另覆盖 0 配置保持 100。projectile 对同一 origin 几何直接检查真实 BRPJ SPAWN initial direction，并以 speed=10、lifetime=0.001、advance 0.5 验证到期、无伤害和健康不变。

本切片对 projectile 只收窄瞄准点重建；实际飞行仍只由既有服务端 **speed/lifetime** 权威控制，既有 speed_scale 与继承速度不变。BRPJ/BRCE 没有新增射程字段，不把 `max_distance` 换算为 lifetime，**逐武器 projectile 飞行距离未交付**。BRCF/BRCE/BRPJ wire、registry 和 Snowflake 不变；通用 BRCF 相机/真实 muzzle 与完整 BRCF parity 也未完成。

Tasks 1–2 最终直接计数为 weapons **32/32**、combat **12/12**、Session **59/59**、core_app combat **35/35**，八项组合 **8/8 PASS（24.04 秒）**，CTest 总数 **732** 不变。Task 2 旧实现方向断言取得 Session **57 PASS + 2 FAIL / 59**、core_app 2000 配置断言取得 **34 PASS + 1 FAIL / 35**；跳过 Session 收窄和 core_app 归零下两项变异均 RED 并恢复。Task 3 的 sanitizer、完整 CTest/fuzz、七项合同及 clean 结果以任务报告实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-26）：Projectile 实际射程进入既有 Session 回路

前节“逐武器 projectile 飞行距离未交付”是前一切片的历史边界。`a05c689d9fae97d73616110ee192cea6acba169d` 让 kernel projectile 在成功开火后从实际 `shot.fire.weapon_id` 的注册描述符复制 `max_distance`，在私有 slot 累计实际使用段长；`59f714051e8e9d840666a37bd2da26dc2e6abbdb` 仅补充真实 Session 覆盖。没有新增公共 launch/view 字段、公共 API、Session 配置、wire 字段、消息 ID、registry 项、Snowflake 改动、core_app CLI 或 CTest。

每次 advance 先检查 lifetime deadline，再用已经包含继承速度的实际 `velocity * dt` 计算 raw length；有限射程下以 `max_distance-distance_traveled` 得到 remaining，raw length 大于或等于 remaining 时同步收窄 raycast 长度与 candidate。provider 前不改 slot，provider/有效伤害/伤害应用失败均不提交位置或累计。边界内命中先 IMPACT/伤害，边界内阻挡再 BLOCKED；只有 MISS 才提交 candidate 和段长，到达边界后计 EXPIRED 而不计 advanced。`max_distance=0` 保留旧无限射程兼容，speed、speed_scale、damage drop、ammo/replay、BRPJ/BRCE 和事件顺序不变。

Session 长 lifetime 对照使用 speed=10、lifetime=100、权威射程 0.05、客户端请求 1000 和 dt=0.5：raw length=5，provider 实际收到 0.05，随后 `projectile_expired=1`、RETIRE_EXPIRED、impacts/errors=0、目标健康 100、只有 SHOT 而无 DAMAGE、active=0。既有 lifetime=0.001 用例仍验证寿命到期，因此射程到期与 lifetime 到期有可区分证据。Task 1 旧实现为 projectile **33 PASS + 3 FAIL / 36**，最终实现 **36/36**；Task 2 旧生产实现和单独禁用段长收窄均使 Session **59 PASS + 1 FAIL / 60**，恢复后 **60/60**。core_app combat **35/35**，七项组合首轮与恢复后 **7/7（26.57/23.73 秒）**，CTest 注册 **732**。

这里只交付既有匀速点弹丸的实际段长上限，不是新的弹道物理模型，也不关闭通用 BRCF 相机/真实 muzzle、完整 BRCF parity、客户端预测、共享 live World、跨 World 持久化、QNX、`#326`、跨机/实体平台或完整 CryENGINE parity。Task 3 门禁和 clean 的实际结果见任务报告。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：正式 remote 的零冷却自动开火

Task 1 `3ce681bc` 与修复后的最终 HEAD `5a68bb5c` 在 remote input 内交付默认关闭的 automatic 模式。fire held 来自既有 ActionMap `down`，不是键名猜测；跨 automatic enable/disable 的 key/pad 事件也更新 held。输入在 `core_app_remote_input_accept_snapshot` 应用完同快照事件后统一调度，每个新接受快照最多追加一个 slot：deferred physical edge 优先，否则 held 且未 quit 才追加一个 repeat。release/quit 不新增 repeat，stale snapshot 不产生请求；同快照 press+release 仍保留一个 physical edge。

两类请求都复用既有 RemoteFireSlot、FIFO sequence、prepare/mark_sent、8 个 sent-unacknowledged 上限、SHOT ACK、prefix compaction 与 pending/done。repeat 满槽只增加 `fire_backpressure`，不令快照失败、不覆盖 FIFO；physical edge 的 OVERLOAD 不变。统计尾部追加 `fire_repeats/fire_backpressure`，旧 stats/trace 字段顺序不变。BRCF/BRCE/BRPJ、registry 和 Snowflake 未改，服务端仍独立裁决零冷却、ammo、命中与伤害。

Task 2 `5ae7bb32` 将配置接到 `--auto-fire`。该选项只适用于正式 `core_app --connect` + 输入 scenario，缺 connect 或 scenario 都明确 exit 2；默认 off 保持单发。真实生产服务端与正式 remote 复用动态 World fixture、tick 55 瞄准和 tick 400 quit，客户端在 tick 60 press、65 release，实际对 tick 60–64 的接受快照生成 **1 edge + 4 repeats**。auto 组实测 **5 SHOT/5 DAMAGE、requests=ACK=5、pending=0、backpressure=0**，默认组为 **1 SHOT/1 DAMAGE、requests=ACK=1、repeat=0**；服务端保持固定零冷却 hitscan，projectile 计数均为 0。

presented World 与最新 core snapshot 对齐后才发送，故 release 后仍可发送已经排队的 slot。同批多个 slot 可共享 `view_tick`，sequence 保持 1..N，跨批 view tick 不得回退；最终 repeat=4 与五发总数约束 release 后没有新 repeat。Task 1 实现者直接测试 **36/36**，Task 2 实现者 focused **5/5 PASS**、注册总数 **733**；主会话独立交接复跑也是 focused **5/5**、总数 **733**。

Task 3 实测完整 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL（717.72 秒）**，独立 fuzz **37/37**，七项合同 **7/7**；默认全部目标和 **30** 个 fuzz targets 构建成功。纯库 TSan **1/1**，ASan+UBSan+LSan 的注册选择器实际 **1/1**，driver 三项直接自检另通过且无诊断；`test_core_app_remote_driver` 未注册为 CTest，故不写 brief 预期的 2/2。完整新回路中的 auto/default 精确为 **5/1**，auto 同批五个 `view_tick=75`。archive/clean 与最终合同复跑按实际结果写入 Task 3 report。

## 补充（2026-12-27）：正式生产回路的权威视角快照与诊断

Task 1 `8a7d6847` 在每连接 transport 内保存只读 `CoreAppNetClientViewSnapshot`，Task 2 `d98516f4` 让既有生产服务端在成功 authority merge 后通过真实查询输出诊断。数据来源仅限当前 slot 的 `world_authoritative` 组件 19/20；该切片当时的条件是 merge 返回 OK 且 `report.written != 0`，2026-12-29 的 fresh/unchanged 修订见文末。diagnostic inbound 未 tick、rejected merge、他人 slot 或非可写组件都不推进快照。当前代拒绝保留上一份快照，缺少组件 19 或 20 则不发布半快照。

open 先使槽内旧值无效，再分配 inbound map/授权；close 立即使快照无效；session/level rebaseline 在重新授权前使所有快照无效。查询先清零输出，并同时核对 `world_open`、非零且等于当前连接的 session id、等于当前关卡的 level generation。相同 slot 重连得到新 session 后必须重新 merge，换级后即使权威 World 仍带 19/20 组件也必须等新 merge 才恢复有效。合法 `yaw=0,pitch=0` 返回 `valid=true` 和 +Z 方向，不能当作未设置。

方向使用 `yaw & 0xffff` 的低 16 位 wrapping 相位和有符号 pitch，分母均为 65536；生产夹具 `yaw=4294904776,pitch=3126` 的六位小数方向为 `(0.272432,0.295235,0.915760)`。查询 API 不分配、不加锁、不访问网络、不写 World，只允许 CoreAppThread 调用。它只是 core_app 内部只读 POD 数据面。

成功提交后写出的完整生产 trace 行格式为：

```text
COREAPPTRACE version=1 event=network_authoritative_view slot=0 session=1 level=1 yaw=4294904776 pitch=3126 direction=0.272432,0.295235,0.915760
```

`test_core_app_network_remote_client_view` 继续走真实 core_app server、正式 `core_app --connect`、TLS/AUTH-v2、Snowflake、BRWD full 和权威 merge。旧断言仍要求客户端实际发送 yaw/pitch、服务端 `merged>0,rejected=0`，并且旧 `network_client_view` 只落在 slot 0；新增断言收集全部 `network_authoritative_view`，取最后一条与上述事件主体完整精确比较，同时固定 slot/session/level/yaw/pitch/三个方向分量。没有以 canonical peer 或固定文本替代生产回路。

Task 2 在旧实现上因没有该事件真实 RED，接入后 1/1 GREEN；最终 focused 为 transport、真实 client-view、remote input、remote fire **4/4**，CTest 注册 **733** 不变。省略事件、方向分母错用 `2^32`、省略 session/level/direction 三种生产变异均分别 RED，精确恢复后 GREEN。Task 1 最终 direct **194/194**、focused **2/2**；主会话交接复跑结果相同。

该诊断不是送达、交互、LOS 或开火计数。BRCF 没有改用这份合并快照，通用交互/视线、共享 live World、跨机和完整 parity 未交付；原“服务端读取合并的视角组件 19/20（交互与视线）”开放项保留。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

本项不是通用非零冷却自动节奏、武器模式协商、可靠拒绝回执或完整 ActionMap activation/hold。真实 muzzle、共享 live World、跨机/实体平台、QNX、`#326` 和完整 CryENGINE parity 继续开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：权威视角进入远端载具的生产消费与回放

`ff666dd2` 将前一切片只读快照接入 `CoreAppLevelUserIntent`：功能关闭写 flags=0/零方向；功能开启但当前代无有效快照写 REQUIRED，进入 fail-closed；有效时写 REQUIRED|VALID 并逐分量复制方向。view 与 BRPI interact 被封装进同一服务端应用 tick 的 applied intent，不能描述为客户端按键瞬间，也未新增 BRPI/BRWD/BRCF 字段或 revision。

`f5f9dbbf` 在现有 remote enter 上增加目标门：原 3 m 水平 reach 先检查，眼位为人物位置 +0.25Y，目标为权威 chassis position，归一化三维方向严格 **dot > 0.8**。缺失 applied intent、无效视角和非法方向均拒绝；legacy flags=0 保留旧行为。local enter、所有 exit、session leave 与驾驶不变。whole-file/streaming record 接受旧 **7/8** 与新 **12** 字段，三个方向分量以 f32 bit pattern 的无符号十进制保存，replay 不重算或重新查询。

`a12e50d8` 的真实 server/正式 remote/TLS/AUTH-v2 回路保留 legacy 与 view 对照，严格检查 enter/exit 顺序、12 字段 record 及离线 replay 完整事件行一致。离线 tick 60 的原 +X 在实际几何为 dot 约 -0.332，fixture 修为 +Z 后约 0.913；正式 remote 首次鼠标修为 **0.1**，没有用事件容差或删除断言取得 GREEN。

`d4d4021f` 的 supervisor 以外层控制管道、guardian、精确 PGID 和 Linux `PR_SET_PDEATHSIG` 清理 STOP 状态 server；Python `select` 取代外部 fractional sleep，120 s 内层超时、150 s CMake 与 180 s CTest 分层。真实 100 ms 内层超时、STOP 后外层 SIGKILL、临时 CTest TIMEOUT=1 均验证回收和无残留。非 Linux PDEATHSIG 与其他 POSIX 的 `select` 实际计时未测试，不声称全 POSIX 生命周期保证。

本项仍是单载具进入门；完整 Interactor、多候选、世界 AABB/fallback、物理 LOS、BRCF 视角约束和共享 live World 未交付，原“服务端读取合并的视角组件 19/20（交互与视线）”开放行保留。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：远端载具 box fallback 的生产消费与回放兼容

Task 1 `576f0ed7` 的纯几何以完整世界旋转计算 chassis AABB，并以三个盒轴和三个叉积轴的无除法 SAT 测试 3 m 视线段；接触和内部起点相交，精确空盒、反向盒和 NaN/Inf 拒绝。Task 2 `8f8a4270` 将它接到现有 remote enter：原 reach 先检查，旧中心 dot winner 直接放行，仅 dot 失败且当前服务端应用 tick 的 intent 精确为 REQUIRED|VALID 时才走 box fallback。缺快照、REQUIRED/no-VALID、close/rebaseline 后旧视角和非法方向均不能借 fallback 绕过；legacy 仍由原路径放行。

该接线不新增 BRPI/BRWD/BRCF 字段、revision、schema 或 Snowflake 行为。view 与 interact 仍来自同一服务端应用 tick，whole-file/streaming record 仍接受旧 7/8 和新 12 字段，replay 直接使用记录方向，不访问实时网络或重算几何。local enter、exit、驾驶和 session leave 不变。

view fixture 的 tick60–69 使用方向 bits **3210656048 1050693244 1052966569**，直接几何收据为中心 dot **0.710799**、盒内非中心目标距离 **1.837998**，证明 enter60 来自 box 而非 dot。tick1=0、enter60=1、exit70=1、enter80=0、enter90=1、100 条数据与 101 quit，以及 legacy 五事件均保持原期望；正式 remote vehicle-view 回路继续覆盖真实 server/client。

本项只有唯一 chassis 候选，不实现通用 Interactor、多候选全局 dot/box 排序、物理 LOS、OBB/render bounds 或 BRCF 视角约束；原“交互与视线”开放行保留。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-29）：Aspect 换级等待当前 level 的 CSNP

core_app 每 slot 新增 `aspect_csnp_level`，只有当前 snapshot 编码成功且该连接的 CSNP 发送返回 `BREAK_NET_SEND_OK` 才推进。换级后旧水位与新 level 不相等，完整 BRA 不得先发；encode/send 失败保留最后成功水位并等待，下一次新 level CSNP 成功后才请求一次 force baseline。其它已就绪 slot 独立推进。

同 level 普通 dirty 和首次 baseline 继续在原 outbox 前路径执行，避免把“Aspect 对应当前 CSNP”的既有接收比较反转；outbox 后只处理旧 Aspect 水位非零且落后的换级 slot。因此顺序保证是**新 level CSNP → 完整 active BRA**，不是把所有 Aspect 流量都移到 CSNP 后。

`net_slot_move` 现在同时迁移 Aspect synced/CSNP 水位并清源，close/release/add/destroy 均清理。直接 RED 为 195/199，修复后 **199/199**；聚焦 **4/4 PASS** 包含正式 remote 的 `test_core_app_network_remote_aspect_level`，其实际服务端 trace 为 `level_baselines=1`。wire、BRA1/BRA2、BRFG、Snowflake 和远端 owner drain 规则均未改变。

## 补充（2026-12-29）：权威视角的 unchanged、重连与共享 PSK 生命周期

正式 remote 的 `remote_send_view` 不再通过 `remote_own_slot` 猜自己的 prediction slot。每个成功呈现的新服务端 World 包最多触发一个 BRWD full：clone presentation 后，固定 `{3+i,1}` 中同时具有组件 19/20 的候选槽都写入当前量化 yaw/pitch，随后沿用递增 `view_delta_id`、当前 stream epoch 和既有分片发送。是否写入权威 World 仍完全由服务端当前连接的 slot grant 决定，通用 merge、welcome、AUTH 和 wire 不变。初始 0/0 与本地值未变化不再阻止发送。

服务端只在每连接 drain 使 `applied_packets` 实际增加后执行 client-view merge；`drained` 不能替代 applied。原 `written!=0` 路径不变，fresh unchanged 只有在 `entities==1、skipped==0、written==0、unchanged+kept==2` 时才建立快照。close/reopen 换 session、rebaseline 换 level 都先作废旧快照，必须由新代 fresh full 恢复，即使 yaw/pitch 与权威 World 残留值相同也能恢复。无新包、rejected/malformed 和旧 diagnostic 不推进或复活快照，非法 pitch 与越权 slot 继续拒绝。

新增生产 `test_core_app_network_remote_client_view_shared_psk` 同时启动两个正式 `core_app --connect`，双方共享 PSK/key-id、产生不同 yaw/pitch；断言两个 slot 都先发布合法初始 +Z，再分别保持各自最终方向，且 `applied==view_sent`。dual 采用 requested 强制回收，没有优雅退出统计，不再声称该回路断言 `rejected=0`；非法 pitch 与越权拒绝由 direct 的真实 BRWD full 承担。原有单客户端回路继续检查初始 0/0、精确非零方向及结束时的 `rejected=0`。直接 transport 用例经真实 BRWD full 覆盖 unchanged、同值重连/换代、缺组件、非法 pitch、无新包与 anonymous 缺组件 10；发送边界 self-test 另覆盖重复 key-id 和无组件 10 的实际分片重组/解码。匿名 direct/self-test 不冒充匿名正式 remote 生产验收。

每个呈现包发送 full 会让 unchanged 视角也付出 clone、编码、分片、带宽、merge 和诊断流量，当前没有额外的 unchanged suppression 或 merge ACK。`view_sent` 仅是发送入口成功处理 full 的计数；BRWC ACK 仍只确认 World Session target，不能当作 authority merge 回执。`remote_prediction_project` 和 `core_app_remote_prediction_world` 对唯一 `remote_own_slot` 的本地预测资格限制保持独立且未修改。

## 补充（2026-12-29）：combat 换代快照与血量恢复分别等待

精确 Snowflake 85 项的第一次本轮完整执行为 **84 PASS + 1 FAIL**：`test_core_app_network_combat` 在 `combat_level_rebound` 失败，报告仍保持 `protocol_errors=0`，随后实际到达 level 2 并完成新 level 命中。原因是测试只在 `level_generation` 离开旧值时停止接收，但 CSNP 新代快照与恢复完整血量的 Aspect baseline 是不同消息；先读快照时仍可能保留旧代死亡血量。

等待条件现同时要求新 level、`health_valid`、默认完整血量和非死亡，最终断言仍要求 `protocol_errors=0`；不把分离消息改成伪原子快照，也不接受超时、断连或旧代血量。修正后该真实生产回路连续 **5/5 PASS**。这是测试对消息到达边界的修正，未改 combat、Aspect、CSNP/BRA wire 或服务端换代逻辑；最终85项结果以状态文档的实际收据为准。
