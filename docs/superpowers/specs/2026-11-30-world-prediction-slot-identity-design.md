# 权威 World 预测槽绑定设备身份（设计）

状态：已实现（2026-11-30）。先设计后实现，实现采用 TDD。会话层接口见提交 `07fb4d1d`，测试为 `test_break_session` 的 `break_session_key_id_reports_the_authenticated_key`、`break_session_key_id_is_false_before_auth_and_for_unknown_connections`、`break_session_key_id_is_false_after_revocation`；组件 10 的测试为 `test_core_app_net_transport` 的 `world_prediction_slot_identity_is_the_device_key_id`（两个真实 AUTH v2 keyring 连接、一个未认证连接、断开与重连）及扩展后的 `world_prediction_slots_exist_only_in_combined_mode` 等四例，真实 TLS 场景 `test_core_app_network_world_prediction` 与 `test_core_app_network_world_reliable_prediction` 断言客户端自己槽的组件 10 等于 `coreapp1`。实现记录见 `docs/design/core_app_integration.md` 2026-11-30 补充。

## 1. 背景

2026-11-29 起，`core_app` 同时启用 `--world-replication` 与 `--prediction` 时，权威 World 为 8 个连接槽各有一个固定实体，组件 7/8/9 为位置、速度和占用标志（见 `2026-11-29-core-app-world-prediction-bodies-design.md`）。槽号只是服务端的连接槽下标：连接断开后槽会被下一个连接复用，其他连接无法分辨某个槽属于哪台设备，也看不出同一设备重连后落在了另一个槽。设计文档把「槽实体与持久用户身份的绑定」列为未交付。

AUTH v2 已为每个会话认证一个 8 字节 `key_id`（逐设备密钥环 `break_keyring`、设备注册 `break_enroll` 签发）。会话层把它存在 `BreakSessionEntry.key_id`，但没有对外读取接口；`core_app` 只用它吊销（`break_session_manager_close_key_id`）。

## 2. 目标与非目标

目标：

1. 会话层新增只读接口，返回已认证会话的 AUTH v2 `key_id`。
2. 组合模式下，每个槽实体增加组件 10 `prediction_slot_identity`（u64），值为该槽已认证连接的 `key_id`；槽未占用（未打开预测或未认证）时为 0。
3. 其他连接从重建的 World 中能按 `key_id` 识别某个槽属于哪台设备；同一设备重连后，`key_id` 相同而槽号可能不同。
4. 只开其中一个选项时，行为、schema 与线上字节与改动前相同。

非目标：

- 不新增持久的 World 实体身份或跨进程身份目录；`key_id` 是现有的认证身份，不是新的用户账号。
- 不改槽的分配方式，不按 `key_id` 固定槽号。
- 不对其他连接隐藏 `key_id`（见 §4 安全）。

## 3. 设计

### 3.1 会话层接口

```c
/* Copies the AUTH v2 key_id of the authenticated session on connection into
 * out_key_id. False (out zeroed) when the manager or out is NULL, the
 * connection has no session, the session is not AUTHENTICATED, or it did
 * not authenticate with AUTH v2. Crypto builds only. */
bool break_session_manager_key_id(const BreakSessionManager *manager,
                                  BreakConnectionKey connection, u8 out_key_id[8]);
```

放在 `break_session.h` 现有的 `BREAK_ENABLE_CRYPTO` 区块内，与 `break_session_manager_close_key_id` 相邻。吊销后（`close_key_id` 把 `key_id_valid` 清掉、会话进入 CLOSING）返回 false。

### 3.2 组件 10

| id | 名称 | 类型 | 含义 |
|----|------|------|------|
| 10 | `prediction_slot_identity` | u64 | 已占用槽的 AUTH v2 `key_id`，按 8 字节小端组成 u64；未占用为 0 |

只在组合模式下注册，与组件 7..9 一起。`key_id` 按字节 `k[0]..k[7]` 以小端组装为 u64（`k[0]` 为最低字节），客户端按同一规则还原 8 字节。

### 3.3 写入时机与来源

`net_world_write_prediction_slot` 已在 `prediction_open && authenticated` 时写组件 7..9。组件 10 在同一条件下写入。`key_id` 在 `net_sync_sessions` 把槽标记为已认证时，经 `break_session_manager_key_id` 读一次，存入 `t->slot_key_ids[slot]`；槽释放时清零。在非 crypto 构建或 `--psk-env` 单密钥模式下，会话没有逐设备身份：前者没有 AUTH v2；后者所有设备共享固定 `key_id` `coreapp1`，组件 10 照实写这个值，文档注明此时它不区分设备。

## 4. 安全

`key_id` 不是密钥：它只是选择 PSK 的标识，AUTH v2 用 HMAC 证明持有对应 PSK，单知道 `key_id` 无法认证。把它发给其他已认证连接，暴露的是「哪台已登记设备在线、在哪个槽」。这与本功能的目标一致（让各连接互相识别），但应写入 `security_threat_model.md`：组合模式下已认证对端可见彼此的设备 `key_id`，需要匿名性的部署不应同时启用这两个选项。World 包只发给已认证、已收到 welcome 的连接，未认证连接看不到。

## 5. 测试

- `test_break_session`：真实 AUTH v2 loopback 认证后，`break_session_manager_key_id` 返回所用 `key_id`；认证前、未知连接、NULL 参数返回 false 且输出清零；`close_key_id` 吊销后返回 false。
- `test_core_app_net_transport`：组合模式下组件 10 已注册且只在槽实体上；两个用不同 `key_id` 认证的连接，各自槽的组件 10 等于其 `key_id`；未认证槽为 0；关闭后归 0 且实体句柄不变；单选项模式未注册组件 10。
- 真实 TLS 场景 `test_core_app_network_world_prediction` 与 `..._world_reliable_prediction`：客户端 schema 加组件 10，断言占用槽的组件 10 等于客户端自己的 `key_id`。

## 6. 假设（未经用户逐项确认，按「继续所有的开发项」的指令自行决定）

1. 身份直接采用 AUTH v2 `key_id`，不另建身份表。
2. 组件 10 只在组合模式下出现，id 紧接 9。
3. 对已认证对端公开 `key_id` 是可接受的，并在威胁模型中记录。

## 7. 交付边界

完成后：其他连接能按设备身份识别每个占用槽。仍不包括：关卡多用户 simulation、物理角色、AOI 裁剪、跨进程身份目录、匿名模式。
