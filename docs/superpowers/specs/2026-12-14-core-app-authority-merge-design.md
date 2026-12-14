# core_app 接入权威合并：连接生命周期授予写权限

日期：2026-12-14

状态：设计。对应 CryNetwork 缺口“跨连接共享 World”（`docs/design/online_session_network.md` 2026-12-14 清单）。

## 1. 参考行为

CryENGINE 3.1.2 的客户端写入只经两件事：

- **按 aspect 声明可委托**：`CGameContext` 构造时（`CryAction/Network/GameContext.cpp:175-187`）把 `GameClientDynamic`、`GameClientStatic`、`GameClientA..D` 与 `Physics` 声明为 `eAF_Delegatable`，`GameServer*` 与 `Script` 不可委托。只有可委托的 aspect 能由拥有权限的客户端写回服务端；玩家输入走的就是 `GameClientDynamic`（`IPlayerInput::INPUT_ASPECT`，`Game/GameDll/IPlayerInput.h:63`）。
- **按实体委托权限**：连接进入游戏时，`AddDelegateAuthorityToClientActor`（`GameContext.cpp:456`，实现在 `CET_NetConfig.cpp:97-132`）调用 `INetContext::DelegateAuthority(actorId, channel)`，把该通道自己的 actor 委托给它。其它实体（关卡、别的玩家）不委托，客户端对它们的写入不被接受。断开时通道销毁，委托随之消失。

## 2. Break 现状

- `BreakWorldMerge`（按实体授予连接写权限、只合并登记过的组件、每个值经校验回调、整批原子）与 `BreakAuthorityMerge`（每连接一个槽，open 全有或全无授予、close 撤销、reset 用于换关卡、拒绝计数）已在 `break_ecs_replication` 中交付并测试。
- core_app 服务端每个连接有一个入站诊断 World（`world_diagnostics[slot]`），由 `break_world_session_drain` 填充；它从不进入 `world_authoritative`。
- 客户端（独立测试客户端与生产客户端）目前不向服务端发送 World 写入；移动只经 BRPI 输入通道。

## 3. 方案

服务端 transport 持有一个 `BreakAuthorityMerge`，权威 World 为 `world_authoritative`，持久 id 由新的 `BreakNetEntityMap` 解析：

- **可委托组件**：对应 `GameClient*`，只登记客户端自己可声明的表现类状态。第一版只登记一个组件：预测槽的客户端视角（新组件 19，`u32` 偏航角，单位 1/65536 圈），校验回调接受任意值（偏航没有越界可能）。位置、速度、生命等仍只由服务端模拟写入，不可委托，与参考中 `GameServer*` 一致。
- **委托对象**：连接 OPEN（`net_world_reconcile_slot` 成功打开）时授予该连接自己的预测槽实体，即参考的 `DelegateAuthorityToClientActor`；CLOSE 时撤销；关卡 REBASELINE 时 reset 后对仍打开的连接重新授予。
- **合并时机**：`net_world_tick_drain` 在 drain 每个连接的入站 World 之后调用 `break_authority_merge_apply`。REJECTED 计入 world stats，并把该连接标记为需要 full（沿用既有 NEED_FULL 路径）。
- **发布**：合并后的组件 19 随权威 World 正常发布给所有连接，于是其它连接能看到该连接的视角，这就是“跨连接共享 World”的第一个实际数据。

## 4. 测试（TDD）

1. `test_core_app_net_transport`：打开连接后该连接拥有自己的槽、不拥有别的槽；入站 World 改写自己槽的组件 19 后合并到权威 World；改写别的槽或不可委托组件不生效；关闭后迟到写入不生效；换关卡后重新授予。先 RED。
2. 独立测试客户端新模式 `world-write`：经真实 TLS/AUTH-v2 发送一个改写自己组件 19 的 BRWD delta，另一个连接随后收到的 World 中该值已改变；改写别人的槽不改变。先 RED。
3. 变异：不授予、授予全部槽、不撤销、不 reset、合并不调用，均应判红。

## 5. 不在本项

生产客户端发送视角、更多可委托组件、可委托 aspect 的配置化、跨进程 World 合并。
