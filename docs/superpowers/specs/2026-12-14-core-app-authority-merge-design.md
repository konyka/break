# core_app 接入权威合并：连接生命周期授予写权限

日期：2026-12-14

状态：设计。对应 CryNetwork 缺口“跨连接共享 World”（`docs/design/online_session_network.md` 2026-12-14 清单）。

## 1. 参考行为

CryENGINE 3.1.2 的客户端写入只经两件事：

- **按 aspect 声明可委托**：CryAction 的上下文构造（`CryAction/Network/` 下的上下文实现，第 175-187 行）把客户端动态、客户端静态、客户端 A..D 四个附加 aspect 与 `Physics` 声明为 `eAF_Delegatable`，对应的服务端 aspect 与 `Script` 不可委托。只有可委托的 aspect 能由拥有权限的客户端写回服务端；角色输入走的就是客户端动态 aspect（`IPlayerInput::INPUT_ASPECT`，`Game/GameDll/IPlayerInput.h:63`）。
- **按实体委托权限**：连接进入关卡时，`AddDelegateAuthorityToClientActor`（同一上下文实现第 456 行，实现在 `CET_NetConfig.cpp:97-132`）调用 `INetContext::DelegateAuthority(actorId, channel)`，把该通道自己的 actor 委托给它。其它实体（关卡几何、别的连接的 actor）不委托，客户端对它们的写入不被接受。断开时通道销毁，委托随之消失。

## 2. Break 现状

- `BreakWorldMerge`（按实体授予连接写权限、只合并登记过的组件、每个值经校验回调、整批原子）与 `BreakAuthorityMerge`（每连接一个槽，open 全有或全无授予、close 撤销、reset 用于换关卡、拒绝计数）已在 `break_ecs_replication` 中交付并测试。
- core_app 服务端每个连接有一个入站诊断 World（`world_diagnostics[slot]`），由 `break_world_session_drain` 填充；它从不进入 `world_authoritative`。
- 客户端（独立测试客户端与生产客户端）目前不向服务端发送 World 写入；移动只经 BRPI 输入通道。

## 3. 方案

服务端 transport 持有一个 `BreakAuthorityMerge`，权威 World 为 `world_authoritative`，持久 id 由新的 `BreakNetEntityMap` 解析：

- **可委托组件**：对应参考的客户端 aspect，只登记客户端自己可声明的表现类状态。第一版只登记一个组件：预测槽的客户端视角（新组件 19，`u32` 偏航角，单位 1/65536 圈），校验回调接受任意值（偏航没有越界可能）。位置、速度、生命等仍只由服务端模拟写入，不可委托，与参考中服务端 aspect 一致。
- **委托对象**：连接 OPEN（`net_world_reconcile_slot` 成功打开）时授予该连接自己的预测槽实体，即参考的 `DelegateAuthorityToClientActor`；CLOSE 时撤销；关卡 REBASELINE 时 reset 后对仍打开的连接重新授予。
- **合并时机**：`net_world_tick_drain` 在 drain 每个连接的入站 World 之后调用 `break_authority_merge_apply`。REJECTED 计入 world stats，并把该连接标记为需要 full（沿用既有 NEED_FULL 路径）。
- **发布**：合并后的组件 19 随权威 World 正常发布给所有连接，于是其它连接能看到该连接的视角，这就是“跨连接共享 World”的第一个实际数据。

## 4. 测试（TDD）

1. `test_core_app_net_transport`：打开连接后该连接拥有自己的槽、不拥有别的槽；入站 World 改写自己槽的组件 19 后合并到权威 World；改写别的槽或不可委托组件不生效；关闭后迟到写入不生效；换关卡后重新授予。先 RED。
2. 独立测试客户端新模式 `world-write`：经真实 TLS/AUTH-v2 发送一个改写自己组件 19 的 BRWD delta，另一个连接随后收到的 World 中该值已改变；改写别人的槽不改变。先 RED。
3. 变异：不授予、授予全部槽、不撤销、不 reset、合并不调用，均应判红。

## 5. 不在本项

生产客户端发送视角、更多可委托组件、可委托 aspect 的配置化、跨进程 World 合并。

## 6. 交付状态（2026-12-14）

- 服务端：`--world-client-view` 授予每个连接自己的槽、合并组件 19、关闭撤销、换关卡重新授予，transport 单元测试与变异见 `ecs_snapshot_replication_aoi.md` 同日补充。
- 两进程回路：独立测试客户端 `world-client-view` 经 TLS 写自己的视角，另一个连接收到；写别人的槽不生效（`test_core_app_network_world_client_view`）。
- 生产客户端发送视角：未做。生产客户端目前没有视角输入，移动一律以 `camera_yaw = 0` 计算（`core_app_simulation.c` 的 `break_kernel_move_wish` 调用），要先加入鼠标或手柄的视角动作，再由客户端把它写进自己槽的组件 19 并发送 BRWD。

## 7. 生产客户端视角输入（下一步的规格）

参考的鼠标视角（`Game/GameDll/PlayerInput.cpp`）：

- 动作 `rotateyaw`（鼠标 x，在 `Game/GameDll` 的动作声明表第 14 行）由 `OnActionRotateYaw`（第 1040 行）处理：`m_deltaRotation.z -= value`，即鼠标向右移动使偏航减小。手柄 `xi_rotateyaw`（第 1453 行）经 `MapControllerValue` 映射，并有 0.003 的死区。
- 每帧把累积的增量乘以 `mouseSensitivity = 0.00333 * max(0.01, cl_sensitivity)`（第 581、612 行），`cl_sensitivity` 默认 45（CVar 注册在 `Game/GameDll` 的 CVar 表第 100 行），结果以弧度加到视角上，然后清零增量。

Break 的对应做法：

- core_app 动作表新增 `rotate_yaw`，默认绑定 `mouse_axis 0`（scale -1）。scenario 已支持 `mouse_move`（不足时补上）。
- 生产客户端每个快照帧把 `rotate_yaw` 的值乘以 `0.00333 × 45` 弧度加到本地偏航，换算成 1/65536 圈的 `u32` 写入自己槽的组件 19（需要服务端 `--world-client-view`，客户端相应开关），并以 BRWD delta 发给服务端。
- 测试：动作绑定单元测试（默认绑定与 scale）、客户端偏航累积的单元测试、`--connect --world-client-view` 两进程回路（服务端 trace `merged>=1`，另一个连接看到非零视角）。

## 8. 进度与下一步的具体任务（2026-12-14）

已交付（均在 master）：`rotate_yaw` 动作与不夹取的 `delta`（`c926b931`）、scenario `mouse-move`（`0999672f`）、客户端偏航积分 `core_app_remote_input_view_yaw`（`72b492a0`）。

剩余一项：生产客户端发送视角。任务拆分如下，每步先写失败的测试：

1. **CLI**：`--connect` 接受 `--world-client-view`（目前 main.c 把它列为服务端专用并拒绝），`CoreAppRemoteConfig.world_client_view` 为真时客户端 World 注册组件 19。合同测试先 RED。
2. **找自己的槽**：客户端在 World 中按组件 10（自己的 key id）找到自己的预测槽（与 `test_core_app_net_client` 的 `world_slot_find_own` 相同规则）。单元测试先 RED。
3. **发送**：每次 `remote_drain_world` 提交新的 presentation 之后，若视角与上次发送不同，把 presentation 深拷贝、写入自己槽的组件 19，按测试客户端 `world_encode_full` 的做法编码 BRWD full（记录 CREATE 与 COMPONENT_ADD），以 64 字节分片（服务端上限 64×64）经 `BREAK_NET_MESSAGE_ID_WORLD_DELTA` 发出；统计 `view_sent`。单元测试覆盖“视角不变不发”。
4. **回路**：`test_core_app_network_remote_client_view`：服务端 `--prediction --world-replication --world-client-view`，生产客户端 `--connect --world-client-view --scenario`（含 `mouse-move`），独立测试客户端作为第二个连接读 World；断言服务端 `network_client_view_stats merged>=1 rejected=0`，第二个连接看到生产客户端槽的组件 19 非零且等于客户端 trace 中报告的偏航。变异：不发送、写到别的槽，均应 RED。

## 9. 视角驱动移动方向（后续规格）

参考的移动方向（`Game/GameDll/PlayerInput.cpp:834-836` 与 `NetPlayerInput.cpp:49-53`）：

- 客户端在 `CPlayerInput::GetState` 中把本地摇杆/按键得到的移动 `m_filteredDeltaMovement` 乘以自身的基准旋转 `worldRot`，得到**世界坐标**的 `deltaMovement`（保持原长度）写进输入 aspect。
- 服务端 `CNetPlayerInput::PreUpdate` 用自己的基准旋转的逆把它转回本地坐标，再交给移动控制器。

也就是说，视角对移动的影响在客户端就已经体现在发送的输入里，输入格式本身不带偏航。

Break 现状：BRPI 输入是 `ax, ay, az`（以 1/8 为单位的本地 strafe/forward），服务端与客户端预测都以 `camera_yaw = 0` 调用 `break_kernel_move_wish`。

对应做法：客户端在 `core_app_remote_input_move` 中按本地视角偏航把 `(strafe, forward)` 旋转到世界坐标后再量化发送，服务端与预测保持 `camera_yaw = 0`（世界坐标输入）。量化到 1/8 会让斜向的长度略有误差，参考同样在客户端“保持原长度”，所以先对向量长度做与参考一致的归一化再量化。

测试：`core_app_remote_input_move` 在偏航 π/2 时把前进变为 +X 方向（单元测试）；回路中客户端转向后按 W，服务端角色沿新方向移动。


## 10. 视角俯仰的发送（规格，2026-12-14）

参考做法：客户端每帧在输入 aspect（`eEA_GameClientDynamic`）里发送 `SSerializedPlayerInput.lookDirection`（`IPlayerInput.h:15`，`'dir0'` 序列化策略），即眼睛方向的单位向量（`PlayerInput.cpp:842` 取 `movementState.eyeDirection`），同时包含偏航与俯仰。服务端 `CNetPlayerInput` 把它用于视线目标与射线（`NetPlayerInput.cpp:56-70`）。俯仰限制在客户端的 `CPlayerRotation::ClampAngles` 里施加，服务端不再夹取。

Break 已有：组件 19 = `u32` 偏航（1/65536 圈），客户端本地俯仰 `core_app_remote_input_view_pitch`（弧度，±80° 夹取，`cl.invert_mouse` 取反）。

对应做法（保持组件 19 不变，已有回路与断言不动）：

- 新可委托组件 20：`i32` 俯仰，单位 1/65536 圈，正值向上看。客户端把弧度换算为 `round(pitch / 2π × 65536)`（±80° 对应 ±14564）。
- 客户端与偏航在同一次 `remote_send_view` 中写入自己槽的组件 19 与 20，任一变化即发送；`view_pitch` 写进客户端 trace。
- 服务端授权合并把组件 20 加入可委托集合。校验回调拒绝 |值| > 14564 的写入（REJECTED，计入 `client_view_rejected`）。参考服务端不夹取，这是 Break 因权威合并加的输入校验，记为与参考的差异。
- 服务端 trace `event=network_client_view slot=N yaw=Y pitch=P`。

测试（先 RED）：

1. transport 单元测试：合并接受自己槽的组件 20；越界值 REJECTED；别的槽不生效。
2. remote 单元/回路：`test_core_app_network_remote_client_view` 的 scenario 增加 `mouse-move 0 -2`，断言客户端 `view_pitch` 与服务端 `slot=0 ... pitch=` 相同且等于换算值。
3. 变异：校验不检查越界、客户端不写组件 20，均应 RED。

不在本项：服务端用视角方向结算开火（`items_weapons.md` 的瞄准仍是 origin/direction 请求），姿态相关的俯仰限制。

交付状态（2026-12-14）：已按本节实现，测试与变异见 `ecs_snapshot_replication_aoi.md` 同日“客户端视角俯仰（组件 20）”。
