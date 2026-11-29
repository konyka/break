# 设备在线注册（一次性注册码换取逐设备密钥）（设计）

状态：设计，待实现。先设计后实现，实现采用 TDD。

## 1. 背景

逐设备密钥环已交付（`break_keyring`、`break_session_manager_close_key_id`、core_app `--keyring-file`、`break_keygen --max-keys`，见 `2026-11-28-device-keyring-design.md`）。剩下的手工环节是把设备的 PSK 文件拷到设备上。本设计让设备在一条 TLS 连接上用运维下发的一次性注册码换取自己的 `key_id` 与 PSK，服务端把新 key 写入密钥环。

## 2. 目标与非目标

目标：

1. 服务端库 `break_enroll`（纯 C11，不依赖 Snowflake）：管理一组一次性注册码；用注册码换出新的 `key_id`/PSK 并加入 `break_keyring`；每个码只能用一次，过期失效，尝试次数有上限。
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
- 拒绝原因（未知码、已用、过期、尝试超限）对客户端不区分，只记录在服务端统计里。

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

比较码时对存储的全部哈希做常量时间比较（与 `break_keyring_resolve` 相同的无早退扫描）。生成的 `key_id` 若与环中已有 key 冲突则重新生成（最多 8 次，否则 `FULL`）。

### 4.2 break_session 接线

`break_session_manager_set_enroll(manager, enroll)`：设置后，NEW 状态收到 `ENROLL` 时调用 `break_enroll_redeem`，经 reactor 发 `ENROLL_RESULT`，然后关闭会话（CLOSING）。未设置时 `ENROLL` 被当作未注册消息拒绝。只在 `BREAK_ENABLE_CRYPTO` 下可用。客户端助手 `break_session_enroll_client_send(reactor, connection, code)` 便于测试与工具。

### 4.3 core_app

`--enroll-codes-file PATH`（需 `--keyring-file`）：启动时加载码文件；注册成功后把新 key 以一行追加到密钥环文件（与 `break_keygen` 相同的单次写入），使重启后仍有效。码文件按 tick 重读（与密钥环相同的节奏），已用码的状态只在进程内存中，重启后由运维从码文件删除已用码。

## 5. 测试

- `test_break_enroll`：加码与哈希存储（明文不落内存表）、一次性、过期边界、未知码、满环、`key_id` 冲突重试、码文件解析与全有或全无、统计。
- `test_break_session`：真实 loopback：未设置时 ENROLL 被拒；设置后用有效码得到 `key_id`/PSK，连接被关闭，再用新 key 走 AUTH v2 成功；同一码第二次被拒；已认证连接发 ENROLL 被拒。
- core_app：码文件 + 密钥环文件端到端，注册后的 key 出现在密钥环文件且能认证。

## 6. 假设（未经用户逐项确认）

1. 信任服务端身份完全依赖现有 TLS 证书校验，不做钉扎或首次信任。
2. 注册码 16 字节、带过期时间，一次性；不支持多次使用的码。
3. 注册成功后服务端关闭连接，设备重新连接走 AUTH v2，而不是在同一连接上直接进入已认证状态。
4. 已用码状态不持久化；重启前由运维清理码文件。
5. 报文 id 取 `0x400e`/`0x400f`。

## 7. 交付边界

完成后：设备可在线用一次性码领取逐设备密钥，服务端自动入环并持久化。仍不包括：设备证明、证书钉扎、码的分发、跨进程共享的已用码状态。
