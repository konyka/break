# core_app 跨进程身份目录：槽号按设备身份固定（设计）

状态：已实现（2026-11-30）。先设计后实现，实现采用 TDD。

## 1. 背景

每个连接在 `CONNECTION_OPENED` 时按最低空闲槽分配槽号，设备的 `key_id` 要到 AUTH v2 完成后才知道，因此同一设备断开后重连通常得到另一个槽。`docs/cross_engine/missing_capabilities.md` 把「跨进程身份目录」与「槽号不按 `key_id` 固定」列为未交付。槽号决定预测槽实体编号、level users 角色所属槽以及各调试输出，身份漂移会让重连表现为「旧用户消失、新用户出现」。

## 2. 目标与非目标

目标：

1. 同一 `key_id` 的设备在同一服务端进程内重连时，重新得到它上次使用的槽号，只要该槽当前空闲。
2. 迁移在认证完成时发生：新连接先按现行规则占一个槽，认证后若目录中记录了该 `key_id` 的空闲槽，则把这条连接的全部每槽状态迁移过去，而不是保留两份状态。
3. 目录只保存在内存中（`slot_key_ids` 在槽释放后保留，不再清零），断开连接不会擦除；进程重启后目录消失，这是本切片的明确边界。
4. 未发生重连时行为与现在完全一致；`--prediction-anonymous` 下目录照常工作（组件 10 仍不发布）。

非目标：

- 不做跨进程（多服务端实例）的目录共享或磁盘持久化：那需要目录服务或文件协议，是后续切片。
- 不做「占用中的槽被另一连接抢占」：目录槽被占用时不迁移，新连接保持现行分配。

## 3. 设计

### 3.1 目录

`slot_key_ids` 兼任目录：`net_release_slot` 不再清零它（组件 10 只在槽已打开且已认证时发布，所以空闲槽不会泄露旧身份）。整体销毁时的清零不变。

### 3.2 迁移

`net_sync_sessions` 之后执行一次扫描：对每个已认证且未关闭的槽 `i`，若其 `slot_key_ids[i]` 与某个空闲槽 `j`（`keys[j] == 0`）的目录相同且 `i != j`，则调用 `net_slot_move(t, i, j)`，把连接迁到 `j`。

`net_slot_move` 迁移所有按槽索引的状态（连接 key、认证/欢迎/closing、session id、voice、physics baseline、clock、aspect、world、预测体与已发 tick、level user FIFO 与状态），目标槽保留 `key_id`，源槽目录清零、其余字段复位为空闲。含堆指针的字段（`voice_receivers`、`world_diagnostics`、`world_pending_diagnostics`、`physics_baselines`、`aspect_scopes/aoi`）按所有权转移处理：赋值后源槽清零，不重复释放。`world_prediction_slots`（槽→实体映射）不迁移，因为实体属于槽本身；`prediction_interest` 是每次发布时重置的临时上下文，不迁移。

### 3.3 不变量

- 迁移后 `net_slot_find(key)` 返回目标槽；源槽与从未使用过的空闲槽等价（除目录清零）。
- 预测体、level user 角色与 World 组件在目标槽上连续：客户端看到的是同一个槽实体，而不是一次删除加一次创建。
- 目录匹配要求 `key_id` 非全零；全零（例如 PSK 模式下无法区分设备）不参与迁移。

## 4. 测试

- 进程内（RingClient 两设备 keyring）：A 认证后断开，B 认证占据另一槽，A 重连后回到原槽；B 的槽不变。
- 迁移后预测体位置、level user 状态、World 组件与认证状态在目标槽正确，源槽不再持有该连接。
- 目录槽被占用时不迁移；全零 `key_id` 不迁移。
- 现有场景（单连接、双连接、interest、level users）全部保持通过。

## 5. 假设

1. 「跨进程身份目录」在本切片中指「进程重启前有效的身份目录」，持久化与多实例共享另列。
2. 迁移是服务端内部操作，客户端无需新协议。

## 6. 实现修正（2026-11-30）：目录与当前身份分离

实现时发现 §3.1 用 `slot_key_ids` 兼任目录会被暂用者覆盖。最终方案：独立 `identity_directory` 数组记录每个槽最后认证的身份（未认证槽的释放不更新），`slot_key_ids` 只表示当前连接身份，释放时先记录再清零。`net_slot_move` 不搬运目录，所以设备路过别人的旧槽不会擦除原主记录；正常断开时目录记为该槽最后的身份。


## 7. 独立评审修正（2026-12-01）：可复用槽与严格持久化

「空闲槽」不再只表示 `keys[slot] == 0`。正常分配与身份回收共用 `net_slot_reusable`：连接键为零之外，还要求 World 已关闭、transition kind/key 均为零且 admission 不 pending。目录匹配成功但旧槽仍在异步关闭时，新连接留在当前槽，后续同步再尝试迁移；`net_slot_move` 的堆所有权转移因此不会覆盖尚未释放的 diagnostics 或 transition。

磁盘格式按完整文件验证：精确头部、每行唯一槽号与恰好 16 个 hex 字符，重复槽、额外字段、非法 hex、超长或截断行、读取和关闭错误都拒绝。加载先写临时数组，全部合法后一次性替换；只有 `ENOENT` 按首次运行处理。保存检查 open/write/commit，并通过 `event=identity_directory_save` 区分失败、完整成功和 rename 后持久性未知。普通构建与 ASan 的 125 项 transport 测试专项覆盖六类坏文件、`ENOENT`/`ENOTDIR`、commit 失败及槽生命周期；pending-close 用例还验证了撤销共用条件后会重新判红。读取/`fclose`、atomic open/write 与 durability-unknown 分支经独立代码复审确认，尚未逐阶段故障注入；文档不把代码审查等同于这些分支的实测覆盖。


## 8. 审查修正（2026-12-01）：迁移时机、重复保存与 destroy 保存

§2 目标 3、非目标中的「不做磁盘持久化」、§3.2 与 §5.1 已被 §7 与本节取代。

- **迁移只发生在认证之后**：认证时置 `reclaim_pending`，只有 pending 的连接参与迁移。迁移完成、目录里没有这个 `key_id`、或当前槽的目录已经是自己时清掉 pending；目录里记录的槽都忙时保留 pending，等空闲后再迁。此前每次同步都扫描所有已认证连接，同一 `key_id` 的两条连接（共享 psk-env 时所有设备都是同一个 `key_id`）中一条断开后，另一条会在会话中途被挪到断开者的槽；目录在两个槽都记了同一 key 时，重连还会被挪到另一个槽。`identity_directory_moves_only_after_authentication` 覆盖这两种情况。
- **内容未变不重写**：保存前与上次提交成功（含持久性未知）的内容比较，相同就跳过，不再每 60 tick 写一次磁盘、输出一行 trace。`identity_directory_skips_an_unchanged_save` 验证 125 tick 内只保存一次。
- **destroy 时再保存一次**：start 成功过的 transport 在 destroy 开头保存目录，不足 60 tick 的会话也能留下记录（`identity_directory_is_saved_on_destroy`）。
- **匿名模式的可关联性**：`--prediction-anonymous` 不发布组件 10，但目录让同一设备在各次会话中（启用目录文件时跨重启）回到同一个槽实体编号，其他连接可以据此把这些会话关联起来。
- **补充坏文件用例**：`identity_directory_refuses_bad_slots_prefixes_and_hex` 覆盖槽号 9、空行、负号、前导空格、加号、短 hex、非 hex 字符和缺少头部。
