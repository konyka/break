# 角色预测中的空闲步：服务端每 tick 推进与客户端对齐

日期：2026-12-14

状态：设计。对应 `docs/design/client_prediction.md` §13「后续：本地角色预测与回滚重放」中写明的限制。

## 1. 问题

`--prediction --level-users` 服务端在每个 owner tick 都调用 `core_app_level_users_apply()` 推进每个在线角色。某个 tick 该连接的输入队列为空时，意图为 `ax=0, ay=0` 且没有 `CORE_APP_LEVEL_USER_HAS_INPUT`，角色仍然执行一次 `character_update()`（重力、地面吸附、平台继承）。

客户端的 `BreakPrediction` 只在产生输入时推进一步。BRPS 的 tick 是“服务端已提交的最后一个输入 tick”，所以：

- 服务端在两个输入之间执行了 k 个空闲步，客户端预测里没有这 k 步。
- 客户端按输入 tick 比较预测状态和权威状态，空闲步造成的差异被记为预测错误，回滚并重放。

实测（`test_core_app_network_remote_level_user_move`，连续 5 次）：校正 190–201 次，其中 25–26 次判为预测错误，`predict_converged=0`。服务端 trace 中可见 118 个连续空闲步后进入 8 步输入、7–10 步空闲交替。

## 2. 参考行为

CryENGINE 3.1.2（`~/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code/Game/GameDll`）的远端角色输入在服务端由 `CNetPlayerInput` 处理：

- `SetState`/`DoSetState`（`NetPlayerInput.cpp:197-237`）收到输入方面（`INPUT_ASPECT`）后把整份 `SSerializedPlayerInput` 存进 `m_curInput`，并记下 `m_lastUpdate`。
- `PreUpdate`（`NetPlayerInput.cpp:40` 起）在每个 `ENTITY_EVENT_PREPHYSICSUPDATE`（`Player.cpp:419-422`）都把 `m_curInput.deltaMovement` 作为移动请求交给移动控制器。没有新输入的帧重复使用最近一次收到的输入。
- `Update`（`NetPlayerInput.cpp:181-191`）只在 `sv_input_timeout > 0` 且距上次输入超过该毫秒数时把 `deltaMovement` 清零。该 CVar 默认 0（CVar 注册在 `Game/GameDll` 的 CVar 表第 555 行，"Experimental timeout ... to stop interpolating client inputs"），也就是默认从不清零。

所以参考中服务端每帧都推进角色，但空闲帧用的是**最近一次的输入**，不是零输入。Break 现在的空闲步用 `ax=0, ay=0`，与参考不一致：按住 D 横移时，两个输入之间的空闲帧在参考里继续横移，在 Break 里停下（只剩重力）。

## 3. 方案比较

1. **服务端空闲帧沿用最近一次输入（对齐参考），客户端按同样规则补步。** 服务端在没有排队输入的帧用该槽最近一次消费的输入推进；BRPS 携带服务端模拟步序号，客户端在两个输入之间插入同样数量的“重复最近输入”步。行为与参考一致，预测也能对齐。
2. **服务端只在有输入时推进角色。** 步数自然对齐，但空闲时角色不受重力、不随平台移动，偏离参考。不采用。
3. **输入带目标模拟 tick、按 tick 调度。** 需要时钟同步与延迟缓冲，范围大，留作后续。

采用方案 1。`sv_input_timeout` 的清零规则作为可选项保留（默认 0，即不清零），与参考一致。

## 4. 线格式

BRPS 升为版本 2，头部从 20 字节变为 28 字节：

```
"BRPS" | u8 version = 2 | u8 reserved = 0 | u16 reserved = 0
| u64 tick | u64 sim_step | u32 state_size | state_size bytes
```

- `tick`：语义不变，服务端已提交的最后一个输入 tick。
- `sim_step`：该槽角色自加入以来服务端执行 `character_update()` 的次数。同一个 `tick` 的重复发送可以有不同的 `sim_step`。
- 版本 1 的快照仍可解码（`sim_step` 视为 0），供普通整数 `--prediction` 路径和旧测试客户端；角色路径只发版本 2。两个版本都保持“只接受一种编码”的严格解码。

## 5. 服务端

- `CoreAppLevelUserSlot` 增加 `u64 steps` 与最近一次消费的输入（`ax/ay`），加入与离开时清零。
- `core_app_level_users_apply`：意图带 `HAS_INPUT` 时用其输入并记为最近输入；不带时用最近输入。每次 `character_update()` 后 `steps` 加 1。
- 回放文件（`--level-users-replay`）记录的是每帧的 `has_input` 与 `ax/ay`，新规则下无输入帧的 `ax/ay` 记为实际使用的最近输入，使回放与在线一致。
- 发送 BRPS 时带上该槽的 `steps`。提交规则不变：只有 CoreAppThread 已执行的步出现在快照里。

## 6. 客户端

- 预测器的步改为“服务端模拟步”。客户端从每个快照得到 `(tick, sim_step, state)`，记下输入 tick 与模拟步的对应关系。
- 预测时，每当产生新输入就推进一步；在下一个快照到来前，客户端按自己的帧再推进“重复最近输入”的步。校正时从 `(sim_step, state)` 起，按已知的“哪些步消费了哪个输入、其余步重复最近输入”重放。
- `predict_converged` 期望在回路中大于 0；`predict_corrections` 期望显著下降。

## 7. 测试（TDD）

1. `test_core_app_runtime`：无输入帧沿用最近输入（横移继续）；加入时最近输入为零；`steps` 每步加 1，加入/离开清零。先 RED。
2. `test_break_prediction_wire`：版本 2 布局与往返；版本 1 仍可解码且 `sim_step=0`；版本 2 畸形形态拒绝。先 RED。
3. `test_core_app_net_transport`：角色快照带真实 `steps`，同 tick 重发时 `steps` 递增。先 RED。
4. 回路 `test_core_app_network_remote_level_user_move`：`predict_converged >= 1`，预测错误低于当前值（25–26）。先 RED。
5. 变异：空闲帧改回零输入、`sim_step` 写成 tick、不递增 `steps`、客户端不补步，均应判红。

## 8. 不在本项

定时输入调度、`sv_input_timeout` 以外的输入插值、跳跃与载具中的角色、同一连接多个角色、表现层画出预测位置。

## 9. 第 4 步后半的细化（2026-12-14）

第 1–3 步和第 4 步前半交付后的实测：约 200 次校正中 168–182 次“步数对齐”（两次校正之间服务端没有空闲帧），全部逐字节一致；其余 25–27 次预测错误都出现在空闲帧之后。空闲帧来自客户端窗口：未确认输入达到 8 个时客户端停止产生输入，服务端队列排空后继续用最近输入推进。最终位置与服务端相同（5 次 21.6–22.9），即校正后能追上。

客户端补步的做法：

- `BreakPrediction` 的“tick”改由客户端解释为服务端模拟步。客户端维护“输入 tick → 模拟步”映射（快照给出最后一个已确认输入 tick 与 `sim_step`），未确认输入按“每帧一步、窗口满的帧重复最近输入”编入预测器。也就是说，客户端在窗口满、不产生新输入的帧也向预测器推进一步，输入为最近一次的输入，与服务端规则相同。
- 校正时以 `sim_step` 作为预测器的 tick；预测器丢弃不超过该步的条目，从权威状态重放其余步。
- 这样预测器的条目数与服务端步数一致，窗口满的帧不再造成错位。窗口上限仍是 8（发送给服务端的未确认输入），预测器容量需覆盖窗口满期间累积的步，取 64，超出则计 `predict_failures` 并等待下一次校正重新同步。

验收：回路中 `predict_corrections` 显著低于 25，`predict_converged >= 1`。

### 9.1 第一次实现尝试的结果（未合入）

按上述做法把远端客户端的预测器改为按服务端模拟步计数（窗口满的帧推进一步“重复最近输入”，校正时按“最近确认输入的客户端步 + 服务端步差”定位），回路 3 次实测：预测错误降到 16–20 次（原 25–27），对齐校正仍全部一致，但出现 3–34 次 `predict_failures`，`predict_converged` 仍为 0。

失败原因：空闲步使用 `last_input_tick + 1` 的碰撞上下文，而服务端只对已消费输入的下一个 tick 发 BRCC，窗口满期间对应上下文常常尚未到达，步进拒绝执行。预测错误没有降到 0 的原因：客户端每帧产生的空闲步数与服务端实际空闲帧数并不相等。服务端的空闲帧数取决于它自己的 tick 与输入到达时刻，客户端在窗口满时按自己的帧计数，两者没有共同的时钟。

结论：在没有共享模拟时钟的前提下，“客户端按自己的帧补空闲步”只能近似。要逐步对齐，需要设计第 3 节中的方案 3（输入携带目标模拟步、服务端按步调度），或服务端在 BRPS 中给出每个已确认输入被消费时的模拟步，客户端只在两个已知步之间插入已知数量的空闲步（校正时精确，预测时仍是估计）。该尝试已撤回，master 保持第 4 步前半的行为。

