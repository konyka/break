# core_app 真实角色预测校正与回放设计

日期：2026-12-09

状态：本切片已交付到功能分支，完整 CryENGINE parity 仍未完成。Task 6 的 BRLC fuzz、三条 CI 构建门禁、适用的 sanitizer、独立评审及五项 Important 的 RED→GREEN 修复均已完成；复审无剩余 Critical/Important。修复后完整普通回归为 **645 项、0 失败（641 PASS + 4 个既有条件 SKIP）**。实现提交 `b488012bc7beea21e1a013f0d9d56bd3c2fb5c42` 与文档提交 `678607adfffb87acef0deeef618862aba26edeb0` 的三个 archive 合同均为 **3/3 PASS**，no-tests 与命名/编码/CI 语义检查通过。后者已实际推送并由 `git ls-remote` 核对；当时 `gh run list` 为空、同分支 PR 为 `[]`，所以远端 CI、Windows D3D12、Proton、实体 macOS/Windows、跨机和参考引擎动态差分均为 NOT RUN。后续交付记录只追加实际结果，不把本地 loopback 写成远端验收。

## 1. 目标与范围

在长期 CryENGINE 行为一致目标中，本切片只处理一个网络缺口：让现有 `--prediction --world-replication --level-users` 路径的真实物理角色进入客户端预测、权威校正和待确认输入回放，不再由同连接上的一个独立整数物体代替角色完成网络验收。

本切片交付：

- 一个物理角色槽的客户端即时预测。
- 真实 `core_app` 服务端的角色状态校正。
- 有待确认输入时，从权威角色状态回滚并重放。
- 独立 `test_core_app_net_client` 经固定 Snowflake、TLS 和 AUTH-v2 的真实进程验收。
- 普通 `--prediction` 整数路径及其他现有模式的回归证据。

明确不包含：完整生产客户端、通用多 World 合并、任意动态碰撞拓扑的回放、完整多人战斗、跨机或公网验收。测试客户端的完成不能写成完整生产客户端完成。

## 2. 代码现状与选择

当前 `test_core_app_net_client` 的 prediction 模式已经调用 `break_prediction_reconcile()`，但服务端与客户端共用同一个整数 `core_app_prediction_step()`，真实回路要求 `mispredicted=0`。库层的随机测试已有回滚，真实生产路径没有证明一次校正后的回放。

`--level-users` 已经通过 `CoreAppLevelUserIntent` 驱动 `CharacterController`，并经 World 槽组件 13..16 发布位置与 flags。该位置/flags 子集不足以回放：角色还包含速度、地面支撑、几何参数、碰撞过滤和跳跃状态。

transport 的 `world_authoritative` 是向多个连接发布的诊断/预测槽 World，不是 `CoreLevel.world`。本切片不通过合并这两个 World 来伪装共享 live World 已完成。

比较三种方案：

1. **采用本设计：真实角色预测。** 直接验证现有生产角色路径，需新增角色状态协议和提交 tick 对应关系。
2. **先统一 World 身份与生命周期。** 是后续通用工作的基础，但单独不能交付校正回放。
3. **给整数预测增加人工错配开关。** 只增加测试后门，没有生产价值，排除。

## 3. 不变量

1. 服务端权威。客户端报文只能携带输入，不能携带位置、速度、支撑体、碰撞指纹或校正结果。
2. 输入仍由现有 `BreakPredictionInbox` 按 tick 去重、排序和限制；新路径不得重复应用输入。
3. 角色状态只在真实 `core_app_level_users_apply()` 提交后成为权威状态。网络入队不等于角色已步进。
4. 客户端只在确认后的状态上重放仍未确认的输入。STALE、旧 session、旧 level 和错误碰撞上下文不得修改预测状态。
5. 所有状态编码显式指定字段、大小端和保留位，不发送 C 结构体填充、指针或 ABI 快照。
6. 普通整数 prediction 的输入、快照、统计和既有 golden 不变；默认关闭组合模式的行为不变。
7. 所有队列、历史和回放仍使用固定上限，网络 handler 不直接修改角色。

## 4. 角色状态协议

新增 `CoreAppCharacterPredictionState` 及严格 codec。固定状态为 **76 字节**，名称为 `CORE_APP_CHARACTER_PREDICTION_STATE_BYTES`：

| 偏移 | 字段 |
|---:|---|
| 0 | magic `"BRLC"`，4 字节 |
| 4 | 角色状态版本 u8，当前为 1 |
| 5 | 保留 3 字节，必须为 0 |
| 8 | position，3 个 f32le |
| 20 | velocity，3 个 f32le |
| 32 | radius、height、slope_limit、step_height，4 个 f32le |
| 48 | grounded u8、jump_requested u8、保留 u16，均规范化为 0/1/0 |
| 52 | ground_body.index、ground_body.generation，2 个 u32le |
| 60 | collision_layer、collision_mask，2 个 u32le |
| 68 | collision_context_fingerprint，u64le |

76 字节位于 `BREAK_PREDICTION_MAX_STATE_BYTES` 内。状态尺寸、magic、版本、布尔规范化、保留位和所有浮点值都严格校验。非有限浮点、非正半径/高度或未知版本拒绝并清零输出。支撑句柄要么精确等于 `PHYSICS_BODY_HANDLE_INVALID`，要么具有非零 generation 且 index 不为 `UINT32_MAX`；其是否对应当前上下文的有效 body 由步进适配器再次解析，codec 不假装能脱离 World 验证生命周期。编码在全部校验通过后才提交输出，短缓冲和非法输入不改变调用方缓冲区。

BRPI 输入批次与 BRPS 外层版本 1 保持不变。角色模式由现有组合配置选择 76 字节状态，BRLC 自身的 magic/version 是角色状态版本；不修改通用 `BreakPredictionSession` 的默认版本行为。旧 24 字节整数状态与 76 字节角色状态因配置和精确尺寸不能混用。

slot、session、level generation 和输入 tick 不放在客户端可写的角色状态中，继续由认证连接、当前 level 和 BRPS tick 提供。

## 5. 碰撞上下文与步进

`CharacterController` 不是完整物理世界。回放还必须在客户端的碰撞世界上调用同一个 `character_update()`，不能只对位置做数值插值。

新增碰撞上下文指纹，逐字段覆盖影响角色查询的活动 body：稳定槽身份与 generation、形状、位置/朝向、几何尺寸、layer/mask 和 retired/parked 状态。指纹使用明确的 canonical 字节序列；不直接复用 ABI 相关的 `physics_snapshot_save()`，也不把 `physics_state_hash()` 中未包含的字段漏掉。指纹不是安全认证机制。

客户端从同一 level 资产建立有界的本地碰撞上下文。步进前要求状态指纹与本地实际上下文一致；不同则步进失败，`BreakPrediction` 保持原状并报告可见错误。不得为了通过测试而忽略墙、地面、载具或过滤规则。

本切片只承诺指纹一致时的回放。动态碰撞上下文已由 BRCC canonical 传输覆盖；尚未收到匹配上下文或状态/历史不一致时保持 pending 或 fail-closed，不得用旧 World 冒充新状态。通用跨会话恢复、完整生产客户端和共享 live World 仍不在本切片。

**计划复核修订（2026-12-09）：** 上述限制不能直接作为本切片的最终生产行为。现有关卡的动态墙与载具可在运行中改变碰撞上下文，永久 fail-closed 会使既有 `--level-users` 场景在变化后无法继续预测，不等于 CryENGINE 行为一致。为避免以不完整状态协议开始实现，先把“canonical 碰撞上下文同步”拆成独立前置规格与 TDD 计划：它必须传递角色实际查询所需的活动 body 状态、身份和生命周期，而不是 ABI dump。只有客户端能接收并应用合法上下文变化后，才实施本文件其余角色预测内容。在此之前本文件是后续目标设计，不是可直接执行的实施计划。

角色步进适配器使用显式 codec 读取/生成状态，调用真实 `character_update()`，并重新计算输出指纹。所有字段都写入输出，满足 `BreakPrediction` 的逐字节比较约束。

**实现时序修正（2026-12-10）**：先按当前 level 和实际输入 tick 选择执行上下文。本地生成的前驱状态可用 `history_select(tick-1)` 的指纹；来自权威后验快照的基线则可用当前 `history_select(tick)` 的指纹。两者都不匹配才拒绝，tick 1 仍只接受当前首个出生上下文。这样快照 N 携带 revision N+1 时，pending 输入 N+1 仍能合法回放。选择后每步 reset/apply 回放 World，实际指纹在角色步进后重新计算；任何失败都不提交输出字节。

## 6. 服务端提交 tick 与状态流

现有网络回调在入队时推进 prediction inbox，但角色要到后续 CoreAppThread 关卡步进才真正改变。两者必须分开：

1. `net_prediction_apply()` 在 `--level-users` 下继续只负责校验、登记和入队，同时保存该队列项的 prediction tick。
2. 现有每槽每关卡 tick 最多消费一项的有界队列保持；不得为校正另开无界队列。
3. `core_app_level_users_apply()` 成功后，CoreAppThread 才生成该槽的完整角色状态和当前碰撞指纹，并报告本次实际消费的 prediction tick。
4. transport 保存该已提交 tick 与状态，再向对应认证连接发送 BRPS。未提交输入不得被确认。
5. 为通用 Session 增加显式 tick 的发送入口，保留旧 `send_snapshot()` 的 inbox-last-tick 包装。显式 tick 不得超过该连接已接收的输入 tick；初始 tick 0 合法。队列满时角色路径必须在 inbox 推进前返回失败，不能用后续快照隐式确认从未执行的输入；保留有界队列与 queue-dropped 诊断，下一批可重试同一 tick。
6. 角色模式允许同 tick 的不同权威状态再次发送，因为物理状态可以在后续 owner tick 改变；不得用 last-tick 相等过滤掉真实校正。发送失败沿用既有有界重试。

现有 World 组件 13..16 继续用于其他观察者，不改变其格式。完整 BRLC 状态只通过该连接自己的 prediction 快照发送，不向其他槽泄露额外内部状态。

close、session 替换和 level 变化清空队列、已提交 tick、待重试状态及旧角色快照。新 session 从该 level 的新出生状态开始，不继承旧连接的回放历史。

**评审修正（2026-12-10）**：三个编码轴都在入队前校验，非法 tick 不入队、不推进 inbox，可用同 tick 合法输入重试。BRCC 的 effective tick 使用该连接实际 `committed_tick+1`，不是 inbox-last-tick+1。由于 BRPI 不携带 level，level unbind 必须释放旧预测连接并要求新连接/session，从 tick 1 重建；不能只清队列却保留旧 inbox epoch。新连接必须重新认证，旧连接的未消费输入不得进入新 level。

## 7. 客户端校正与本地表现

客户端仍使用真正的 `BreakPrediction`，不是自行比较两个快照：

- `apply_input()` 立即用角色步进函数更新本地预测。
- 收到 BRPS 后严格解码 BRLC，再调用 `break_prediction_reconcile()`。
- 快照与客户端预测不同且有未确认输入时，必须出现 `mispredicted=true` 和非零 `replayed`。
- 回放成功后才把该槽的本地预测表现更新为最新预测状态；失败保持上一次有效状态并报告错误。
- 同一 tick 的重复校正按既有 `BreakPrediction` 语义处理；STALE 不回滚，未来快照的 resync 不冒充本切片的 rollback 证据。
- **计划自审补充（2026-12-10）**：初始 tick 0 是角色出生基线。它只允许使用当前 session/level 首个 effective tick 1 的初始碰撞上下文，因为该上下文正是输入 1 执行前的状态；非零 tick 仍严格按历史选择，不能借此借用未来项。初始上下文未到时 STALE 且不修改预测器。既有要求零误预测的 level-users 场景先接受该出生基线；真实校正场景则在本机已应用输入但尚未处理出生基线时验证真实 rollback。

现有 `world-level-users` 测试仍保留，不能用删除旧断言的方式隐藏回归。

**真实回路时序补充（2026-12-10）**：BRLC 快照指纹属于产生该状态的输入步之后；客户端以 `snapshot_tick+1` 的已收历史项验证它，初始 tick 0 仍只使用首个 effective-tick-1 出生上下文。未来项未到时保留 pending，不以旧上下文强行校正，也不把未来 World 提前用于步进。真实角色在 idle owner tick 也可能改变，因此旧整数场景要求的零误预测改为输入全部确认、protocol_errors=0 和最终表现与最新服务器状态逐字节一致；真实校正计数仍如实输出。

## 8. TDD 与验收

按以下顺序取得真实 RED，再实现对应最小能力：

1. **codec**：固定 76 字节 golden、全部截断、尾随、非法 magic/version/bool/保留位、非有限值、支撑与过滤边界、输出原子性。
2. **角色步进**：与直接 `character_update()` 对照；位置、速度、支撑、过滤和指纹一致；错误上下文步进失败且预测器不变。
3. **提交 tick**：入队但未执行不得发送确认；消费后 tick 正确；同 tick 状态变化可再次校正；close/换关卡清除旧状态。
4. **默认回归**：普通 prediction 的既有 golden、真实 `test_core_app_network_prediction`、World/level-users 与 transport 全部保持。
5. **真实校正回放**：客户端先对本地初始假设应用至少一个输入，再接收来自真实出生状态或已移动角色的权威状态。必须实际观察到 `mispredicted=true`、`replayed>=1`，且回放后与服务端后续状态一致。不得通过测试专用服务器篡改状态或强行设置计数取得这一结果。
6. **负向集成**：旧 session、旧 level、错误指纹、错误版本/尺寸和其他槽均不能写入。
7. **交付门禁**：相关 fuzz、普通 focused、ASan+UBSan、适用的 TSan、完整普通 CTest 与最终提交上的 archive 合同全部实际执行。TSan 不包含真实 Lua/core_app 进程时继续明确排除。

任何失败先定位真实原因，不删除碰撞、减少回放断言或扩大测试排除表达式。实现中若发现状态字段不足，先修改本设计并补 RED，不在代码中静默遗漏。

## 9. 文档与远端边界

实施时同步更新 `docs/design/client_prediction.md`、`core_app_integration.md`、`online_session_network.md`、`docs/cross_engine/missing_capabilities.md` 和 `docs/Implementation_Status.md`。历史段落注明时间，不把旧“未交付”误读成新提交后的状态。

当前远端 PAT 不能创建 PR 或 dispatch Actions。若权限仍未变化，远端 CI 保持 NOT RUN；不能把本地 Snowflake loopback 写成 CI、实体平台、跨机或公网验收。

完成本切片也不关闭完整 CryENGINE 全模块行为一致目标。
