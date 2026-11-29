# 设备在线注册（一次性注册码换取逐设备密钥）（设计）

状态：已实现（2026-11-29，Tasks 1–3，采用 TDD）。实际测试范围与限制见 §5；本提交自身的远端工作流结果不在此预写。

## 1. 背景

逐设备密钥环已交付（`break_keyring`、`break_session_manager_close_key_id`、core_app `--keyring-file`、`break_keygen --max-keys`，见 `2026-11-28-device-keyring-design.md`）。剩下的手工环节是把设备的 PSK 文件拷到设备上。本设计让设备在一条 TLS 连接上用运维下发的一次性注册码换取自己的 `key_id` 与 PSK，服务端把新 key 写入密钥环。

## 2. 目标与非目标

目标：

1. 服务端库 `break_enroll`（纯 C11，不依赖 Snowflake）：管理一组一次性注册码；用注册码换出新的 `key_id`/PSK 并加入 `break_keyring`；每个码只能用一次，过期失效。库内不设尝试次数上限（见 §3 “猜码与限速”）。
2. 线上报文：`ENROLL`（客户端→服务端，未认证阶段）与 `ENROLL_RESULT`（服务端→客户端）。只在 TLS 连接上接受。
3. core_app 可选启用（`--enroll-codes-file PATH`，需同时使用 `--keyring-file`），注册成功的 key 追加写回密钥环文件。

非目标：

- 信任根的建立：客户端如何确认服务端身份由现有 TLS 证书校验负责（客户端用 CA 验证服务端证书）。本设计不新增证书钉扎或 TOFU。
- 设备证明（attestation）、硬件绑定、注册码的分发渠道。
- 吊销仍按现有方式（从密钥环文件删除 key）。

## 3. 协议

信任模型：注册码是运维通过带外渠道交给设备的一次性秘密（例如打印或扫码）。TLS 保护注册码与返回的 PSK 不被窃听；注册码本身证明设备获得过运维授权。

- 注册码：16 字节随机数，文本形式 32 位十六进制。服务端只保存其 SHA-256，不保存明文。
- `ENROLL`（id `0x400e`，v1，相位 `ANY`，载荷 16 字节）：注册码原始字节。只在连接仍为 NEW（未认证）时接受；其他状态按现有相位规则拒绝。
- `ENROLL_RESULT`（id `0x400f`，v1，载荷 41 字节）：`status u8`（0 成功、1 拒绝）‖ `key_id[8]` ‖ `psk[32]`；拒绝时后 40 字节为 0。
- 一条连接最多发起一次 ENROLL；处理后服务端关闭该连接（成功或失败都关），设备随后用新 key 正常走 CHALLENGE/AUTH v2。
- 拒绝原因（未知码、已用、过期、密钥环满）对客户端不区分，只记录在服务端统计里。
- 猜码与限速（2026-11-29 决定，审查 I1 方案 b）：`break_enroll` 不做尝试次数上限，也不做全局令牌桶，因为全局上限会让一个攻击者耗尽所有合法设备的注册机会。猜中一个码的难度由 128 位码空间决定（每次尝试命中概率约 `codes / 2^128`）。未认证的 ENROLL 流量（每个连接一次 SHA-256 与一次 1024 槽常量时间扫描）由 reactor 的 per-IP 接入限速约束：Task 3 在 core_app 设置 `--enroll-codes-file` 时**必须**启用 `break_net_reactor_set_rate_limits`（per-IP 每分钟上限），并有测试覆盖；`security_threat_model.md` 记录这一边界。
- 回复绑定到发起连接（2026-11-29，审查 C1）：会话层处理 ENROLL 时，先比较会话在 OPENED 时记录的 AUTH server nonce 与该 key 当前 live identity 的 nonce，不一致（snow 槽位已被新连接复用）或连接已不在时，不 redeem、不回复、不关闭传输，会话记 `STALE` 并进入 CLOSING。回复与关闭经 `break_net_reactor_send_and_close_if_nonce` 在同一把锁内完成身份检查、入队与关闭请求；reactor 在槽位复用而淘汰旧 identity 时丢弃其尚未写出的出站命令。因此 ENROLL 需要已配置认证（`break_session_set_auth`），否则会话没有 nonce，记 `HANDLER_FAILED`。
- 回复未入队（reactor `OVERLOAD`，或连接在 redeem 与入队之间离开）时，只有 persistence rollback 返回 OK，`break_enroll_cancel` 才把新 key 移出密钥环并让 code 恢复可用；rollback 为 UNKNOWN 时保留 code/issued key 的签发记录，core_app latch 禁止后续注册，直到运维检查/修复后重启。
- 只在 TLS reactor 上应答：会话层在明文 reactor 上拒绝 ENROLL（`HANDLER_FAILED`，不 redeem）。`BREAK_NET_TESTING` 测试库提供 `break_session_enroll_allow_plaintext_for_test` 供明文 loopback 测试使用，正式 `break_net` 没有这个开关。

## 4. 组件

### 4.1 `break_enroll`（`engine/src/network/break_enroll.{h,c}`）

```c
#define BREAK_ENROLL_MAX_CODES 1024u
typedef struct BreakEnroll BreakEnroll;
typedef u64 (*BreakEnrollClockMsFn)(void *user);

BreakEnroll *break_enroll_create(BreakKeyring *ring, u32 max_codes,
                                 BreakEnrollClockMsFn clock, void *clock_user);
void break_enroll_destroy(BreakEnroll *enroll);
/* Adds a code (16 raw bytes) valid until expires_ms. Stores its SHA-256. */
bool break_enroll_add_code(BreakEnroll *enroll, const u8 code[16], u64 expires_ms);
/* Loads "<32 hex code> <expires unix ms>" lines; all-or-nothing. */
bool break_enroll_load_codes_file(BreakEnroll *enroll, const char *path);
typedef enum { BREAK_ENROLL_OK = 0, BREAK_ENROLL_REJECTED, BREAK_ENROLL_FULL } BreakEnrollResult;
/* Consumes a matching unused, unexpired code, generates a fresh key_id and
 * PSK with break_crypto_random, adds them to the ring, returns them. */
BreakEnrollResult break_enroll_redeem(BreakEnroll *enroll, const u8 code[16],
                                      u8 out_key_id[8], u8 out_psk[32]);
typedef struct { u64 redeemed, unknown, reused, expired, ring_full; } BreakEnrollStats;
void break_enroll_stats(const BreakEnroll *enroll, BreakEnrollStats *out);
```

比较码时对存储的全部哈希做常量时间比较（与 `break_keyring_resolve` 相同的无早退扫描）。`break_enroll_cancel(enroll, code, key_id)`（2026-11-29）撤销一次结果未送达的 redeem：先 resolve 本次 issued key 并立即擦除临时 PSK，已不存在则 false 且 rollback 次数为 0；只有 persistence rollback 返回 OK 后才移除 key 并让码恢复可用。slot 以 `issued_valid` 证明本次签发 id 仍有效；reload/add/cancel 都清除该状态，all-zero id 不会因零初始化而被误 cancel。`break_enroll_set_persistence` 让 core_app 在 code 被消费前同步 append，库本身不直接做文件 I/O；任何历史 redeem（包括后来 cancel）后都拒绝 set/clear。

持久化回调返回三态：`OK`、`FAILED_ROLLED_BACK`、`FAILED_UNKNOWN`。未写入的安全失败和写入后已验证恢复均为 `FAILED_ROLLED_BACK`，此时删除内存 key、保持 code unused 并返回 `FULL`。UNKNOWN 时输出全零、客户端仍得到统一拒绝，但 code 与 issued key 保持 redeemed，返回 `BREAK_ENROLL_PERSISTENCE_UNKNOWN`，不得谎称 ring/code/disk 三方不变。生成的 `key_id` 若与环中已有 key 冲突则重新生成（最多 8 次，否则 `FULL`）。

### 4.2 break_session 接线

`break_session_manager_set_enroll(manager, enroll)`：设置后，NEW 状态收到 `ENROLL` 时，确认 key 仍指向发起连接且 reactor 为 TLS，再调用 `break_enroll_redeem`，经 `break_net_reactor_send_and_close_if_nonce` 发 `ENROLL_RESULT` 并请求关闭传输，会话进入 CLOSING（各分支见 §3 与 `docs/design/session_protocol.md` 2026-11-29 补充）。未设置时 `ENROLL` 被当作未注册消息拒绝。只在 `BREAK_ENABLE_CRYPTO` 下可用。`break_session_enroll_client_send(reactor, connection, code)` 只是测试助手：声明与实现都在 `BREAK_ENABLE_CRYPTO && BREAK_NET_TESTING` 下，只存在于 `break_net_test`，正式 `break_net` 不含它（`test_release_config_contract` 用 nm 检查）。它按通用连接 key 直接入队，不检查 TLS，也不确认 key 仍指向原连接（slot 复用后可能落到新连接），因此不是客户端 API；真实客户端必须在自己的 TLS 连接上发送注册码（参考 `test_core_app_net_client` 与 `test_core_app_net_transport` 的 TLS 客户端），生产代码不得用可复用的 connection key 发送 code（2026-11-29 终审 I1/I2）。

### 4.3 core_app

`--enroll-codes-file PATH`（需 `--keyring-file`）：启动时加载码文件；注册成功后把新 key 以一行追加到密钥环文件，使重启后仍有效。写入前同时检查内存环与当前磁盘环容量，磁盘已有 1024 个 key 时拒绝，避免外部 append 后尚未 reload 时写出第 1025 行。POSIX 使用 `O_APPEND`、`flock`、no-follow/普通文件/path-inode 检查，Windows 使用 `_O_APPEND`、`_commit`，以及 core_app 与 `break_keygen` 共用的 `_get_osfhandle` + `LockFileEx(LOCKFILE_EXCLUSIVE_LOCK)` 从 offset 0 覆盖 `MAXDWORD`，事务结束在 close 前检查 `UnlockFileEx`；可选前导 LF 和 82 字节记录放在一个缓冲区，仅调用一次 write，只有 `write == -1 && errno == EINTR` 才重试，其他短写/error 都进入恢复。

追加在成功回复入队前完成。`FAILED_ROLLED_BACK` 包括 open/load/capacity/collision 等尚未写入的安全失败，以及写入后 truncate 与第二次 sync 均成功的已验证恢复：此时删除内存 key、保持 code unused 并允许重试。任一恢复步骤失败均为 UNKNOWN，保留 code/issued key、输出统一拒绝、记录高可见计数并禁止后续 enrollment，直到运维检查/修复 keyring 后重启。回复未入队时，cancel 先确认 key 仍在 ring，再要求 rollback 成功才恢复 code；rollback 失败同样进入 UNKNOWN。单次 append+fsync 只缩小崩溃窗口，不是完整崩溃原子事务。外部 writer 按同一锁协议追加的行保留，redeem 与 append 同在 transport 线程，周期重载不能插入二者之间。

必须同时在 reactor CREATED 状态启用 `break_net_reactor_set_rate_limits`（见 §3 “猜码与限速”）。per-IP 默认是保守的 60 次/分钟，可用 `--enroll-per-ip-per-minute N`（正 u32）配置；global 保持既有的 0/不限速默认，未启用注册时不安装限速器。core_app 的注册时钟读 UTC 毫秒；`timespec_get` 失败时返回 `UINT64_MAX`，使所有码（包括 expires 为 `UINT64_MAX` 的码）都按过期拒绝，时钟故障不会签发过期码（终审 I3）。码文件每 60 tick 与密钥环一起重读，malformed 文件全有或全无，已用码状态在进程内跨 reload/re-add 保留；该状态不持久化，重启后由运维从码文件删除已用码。

## 5. 测试

实际已执行：

- `test_break_enroll` **23/23**（normal、ASan+UBSan、TSan）：加码、一次性、过期边界、未知码、满环、码文件解析与全有或全无、reload 保留 redeemed、三态 append/cancel、UNKNOWN 保留、cancel 前 key 存在性预检查、历史 redeem 后 setter 拒绝、all-zero cancel 防护、统计。**纠正两项原测试声明**：库只存 SHA-256 由实现审查保证，公开接口不提供“明文不落内存表”的可测试断言；`key_id` 冲突重试没有随机 seam，只有代码审查覆盖，不能写成已测。
- 终审 fix wave（2026-11-29）：`test_break_session` 的 `break_session_enroll_test_helper_injects_the_code` 只验证测试助手的报文形状；`test_release_config_contract` 检查正式 `libbreak_net.a` 不含该助手和任何 `*_for_test`；`test_core_app_net_transport` 新增 `enrollment_clock_failure_rejects_every_code`（UTC 失败时已过期码与 expires=`UINT64_MAX` 的码均统一拒绝、零次 write/sync/truncate、ring 与 keyring 文件不变、`expired=2`，时钟恢复后同码签发）。
- `test_break_session` **68/68**（normal、ASan+UBSan、TSan）：真实 loopback ENROLL、新 key AUTH v2、code 重用、连接身份/nonce、防误关闭；同 nonce、nonce 不可读、无旧 nonce 的 CLOSING+OPENED 均 STALE/id 不变，不同 nonce 才 reclaim。
- `test_core_app_net_transport` **80/80**（normal、ASan+UBSan、TSan）：真实 TLS 注册与 AUTH、1023→外部 1024 容量拒绝及 code 重试、codes reload/cadence、per-IP 实际拒绝、D1 正反向、两个锁协议 writer 与 ENROLL 的真实交错（34 行完整且签发行位于外部行之间）、testing-only 短写/EINTR/首次与第二次 sync/truncate fault 下的 code/ring/disk/后续注册状态、rollback 故障与修复后重启，以及 EOF 检查后/truncate 前外部 append 的 UNKNOWN 与外部行保留。`test_keyring_lock` 2/2 验证共享互斥；`test_keyring_lock_windows_contract` 只验证 Win32 调用点/范围，不是 Windows 实机或交叉编译证据。fix round 1 的四项及 fix round 2 的锁获取/lock_held mutation 均实测变红并恢复。
- `test_core_app_network_enrollment`（真实 `core_app` 进程）：keyring + codes 启动，ENROLL 得到 key 后关闭，新 TLS 连接 AUTH v2，文件追加恰好一行，同 code 重用拒绝，缺 keyring 的 CLI error，以及重启后再次 AUTH。normal 与 ASan+UBSan 均通过；TSan 的该进程用例在既有 Lua `longjmp` 处理处中止，非本注册路径的 sanitizer 报告，未将其写成通过。
- 相关 normal 回归 `test_core_app_network_(loopback|keyring|start_failure|enrollment)`、`test_core_app_net_transport`、`test_break_(net_adapter|session|enroll)` 共 **8/8 CTest** 通过。六项指定 mutation（去 append、去 per-IP、reload 忘 redeemed、去 CLI 检查、去 D1 reclaim、去 D2 issued_valid）均实测变红；恢复后 normal 定向 **4/4 CTest** 通过。全量与 HEAD archive 结果见 `task-3-report.md`，不在本节预写。

## 6. 假设（未经用户逐项确认）

1. 信任服务端身份完全依赖现有 TLS 证书校验，不做钉扎或首次信任。
2. 注册码 16 字节、带过期时间，一次性；不支持多次使用的码。
3. 注册成功后服务端关闭连接，设备重新连接走 AUTH v2，而不是在同一连接上直接进入已认证状态。
4. 已用码状态不持久化；重启前由运维清理码文件。
5. 报文 id 取 `0x400e`/`0x400f`。

## 7. 交付边界

完成后：设备可在线用一次性码领取逐设备密钥，服务端自动入环并持久化。仍不包括：设备证明、证书钉扎、码的分发、跨进程共享的已用码状态。
