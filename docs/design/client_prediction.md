# 客户端预测与服务端校正（`break_prediction`）

状态：2026-11-27 交付第一块；2026-12-10 增加 tick-aware 回调、真实角色碰撞上下文步进与独立 Snowflake 客户端校正回放；2026-12-17 增加原子重复步插入，并在生产 level-users 客户端按 BRPS v2 的服务端模拟步校正及执行有界完成排空。`missing_capabilities.md` 对账列表把「预测与回滚」列为未实现。本文件交付其中与传输无关的核心：一个纯 C、确定性的预测器，负责在客户端立即应用本地输入，并在服务端快照到达时回滚和重放。生产角色的本地预测与校正已经接入，预测位置也已进入独立的 prediction presentation mirror 和只读 API。当前 `--connect` 没有 render loop；进入该镜像不等于屏幕或 GPU 渲染，实际远端渲染仍是后续工作。

源码：`engine/src/network/break_prediction.{h,c}`。测试：`engine/tests/test_break_prediction.c`（19 例）。

## 1. 模型

- 状态和输入都是调用方定义的定长字节块。调用方提供 `step(user, state, input, out_state)`，推进一个 tick；需要碰撞历史等 tick 相关状态时，可改为提供 `step_tick(user, tick, state, input, out_state)`。后者优先，两者不能同时为 NULL。回调必须是确定性的，并且写满 `out_state` 的每个字节，因为状态比较用的是 `memcmp`，结构体的填充字节也要写。
- 预测器从一个已确认的 `(tick, state)` 开始。`apply_input(tick, input)` 只接受下一个 tick（`predicted_tick + 1`），立即在预测状态上运行所配置的回调，并保留这个输入，直到某个快照覆盖它。tick-aware 回调在立即应用时收到该输入的显式 tick，在回放时收到每个 pending 输入自己的 tick，而不是统一收到快照 tick。
- 角色适配器 `core_app_character_prediction_step_tick` 接收 76 字节 BRLC 与 12 字节输入，在真实 BRCC 回放 World 上调用 `break_kernel_move_wish()` 和 `character_update()`。状态指纹先与该状态所属的前一输入 tick 历史核对，再选择当前输入 tick 的执行上下文；tick 1 使用首个出生上下文。每步 reset/apply，失败不提交输出。
- 服务端始终是权威。`reconcile(tick, state)` 收到服务端在某个 tick 之后的真实状态，按以下规则处理：
  - `tick` 小于已确认的 tick：返回 STALE，什么都不变。快照迟到或乱序都走这条路径。
  - `tick` 在已确认 tick 和最新预测 tick 之间（含两端）：丢掉该快照覆盖的输入，把快照和客户端当时对该 tick 的预测逐字节比较。相同就不重算；不同则回滚到快照，用客户端自己的 `step` 重放剩余输入。重复收到已确认 tick 的快照也按这条规则处理，因此服务端可以对同一 tick 再次纠正。
  - `tick` 超过最新预测 tick：说明服务端运行了客户端没有输入的 tick，这是一次 resync，丢弃所有待确认输入，从快照处继续预测。

## 2. 存储与失败语义

- 待确认输入放在大小为 `capacity` 的环形缓冲区里，每个输入旁边存着运行它之后的预测状态，所以判断是否预测错误不需要重算。预测状态就是最新输入那一格的状态，没有待确认输入时就是已确认状态。
- 重放先写入同样大小的 scratch 环，所有 `step` 都成功后才拷回。任何一次 `step` 返回 false，`apply_input` 或 `reconcile` 都返回 FAILED，预测器保持调用前的状态，同一快照之后还可以重试。
- 内存为 `2 * capacity * state_size + capacity * input_size + state_size`，在 `create` 时一次分配。上限：状态 16 KiB、输入 4 KiB、容量 1024，最大约 36 MiB。
- 环满（`capacity` 个输入都在等确认）时 `apply_input` 返回 FULL，不改变任何东西。调用方应该降低输入频率，或者等确认。
- `pending_input(i)` 按从旧到新的顺序列出待确认输入及其 tick，供调用方重发服务端可能没收到的输入。
- `insert_steps(index, count, input)` 在 pending entry `index` 前插入 `count` 份输入字节相同的重复步，后续已有项的 tick 和状态一起后移。插入项也出现在 `pending_input` 枚举中；环形物理槽回绕不改变逻辑顺序。所有受影响状态先在 scratch 中计算，全部回调成功后才倒序移动旧输入、写入重复输入、提交状态并发布新 count；任何失败都保持预测器和统计不变。`stats.inputs` 仍只统计真实 `apply_input`，不统计插入的重复步。
- 统计：接受的输入、接受的快照、回滚次数、resync 次数、重放输入总数、STALE 次数。

单线程拥有者，不加锁，与仓库其他网络构件一致。

## 3. 测试与变异

首批 14 例以未定义函数链接失败为 RED；2026-12-10 新增 2 例，覆盖 apply/replay 的实际 tick 序列与 tick-aware 回放失败原子性；2026-12-17 新增 3 例，覆盖重复步插入、参数/容量原子性以及插入步和移位步失败回滚。当前共 19 例：
- 输入立即生效；快照与预测一致时只丢弃已覆盖输入、不调用 `step`。
- 预测错误时回滚并重放，重放使用客户端自己的规则；快照正好是最新 tick 时不重放、直接采用服务端状态。
- 快照超过预测（含恰好多一个 tick）时 resync；旧快照 STALE 且不改变任何东西；重复的已确认 tick 作为纠正接受。
- tick 必须连续、容量限制与环回绕、待确认输入按顺序列出。
- 失败的 `step` 不改变预测器，修好后同一快照可以重放成功。
- 参数校验和上限值可用；初始状态被拷贝。
- 只有最后一个字节不同也算预测错误。
- 随机性质测试：400 个 tick，服务端随机加阻力，快照随机迟到、乱序、重复。每一步都检查「预测状态 = 已确认快照 + 客户端重放」，最后一个快照之后双方逐字节一致。

32 项变异判红。首轮 3 项存活：resync 边界差一、resync 时 head 不归零、只比较前 `state_size - 1` 个字节。补「恰好多一个 tick 的 resync」和「最后一个字节不同」两例后都判红。

验证：normal / ASan+UBSan（含 leak 检测）/ TSan 下 14/14；Windows 实机 MSVC（`/W4 /WX`）14/14；`build-current-vk` 非 fuzz 全量 461/461，fuzz 23/23。

## 4. 未交付

- 发送通道：已交付。两种报文登记为 `break_net` 消息（第 7 节），服务端的会话层收发由 `break_prediction_session` 完成（第 8 节）。
- 接入 World/ECS：已交付到组件这一层。预测器可以绑定到 ECS World 中一个实体的一个组件，服务端也可以用同一个 step 推进权威组件（第 9 节）。还没有接到 `break_ecs_replication` 的快照/增量流和 `core_app`。
- 插值与平滑：其他实体的快照插值已由 `break_snapshot_interp` 交付（第 6 节）；本地实体在校正后的状态跳变仍立即生效，平滑留给表现层。
- 服务端的延迟补偿（回溯命中判定）：已由 `break_lag_compensation` 交付，见 `docs/design/lag_compensation.md`。

## 5. Wire 格式与服务端输入收件箱（`break_prediction_wire`）

源码：`engine/src/network/break_prediction_wire.{h,c}`。测试：`engine/tests/test_break_prediction_wire.c`（9 例）、`engine/tests/fuzz_prediction_wire.c`。

**输入批次**（客户端到服务端，小端）：`"BRPI"`、u8 版本 1、u8 数量（1..32）、u16 输入大小、u64 第一个 tick，然后是按 tick 从旧到新排列的输入。客户端每次发送最旧的至多 32 个待确认输入，所以丢一个报文没有代价，只要后面还有批次到达即可。发最旧的而不是最新的，是因为服务端必须按 tick 顺序应用，跳过缺口的输入反正用不上。

**快照**（服务端到客户端）：`"BRPS"`、u8 版本 1、三个保留字节（必须为 0）、u64 tick、u32 状态大小，然后是状态字节。tick 是服务端最后应用的输入 tick，客户端把它原样交给 `break_prediction_reconcile`。

**解码规则**：两种报文都是不可信输入。解码器只接受唯一一种编码，以下情况都返回 INVALID 并清零输出：
- 魔数或版本错误、保留字段非 0。
- 大小与接收方配置不一致。
- 数量为 0 或超过 32、第一个 tick 为 0 或最后一个 tick 会溢出。
- 缓冲区过短，或带有尾随字节。

解码出的指针指向输入缓冲区，不复制。

**服务端收件箱** `BreakPredictionInbox` 记录服务端期待的下一个 tick。`inbox_accept` 对批次中 tick 等于期待值的输入依次调用模拟的 `apply`。无论批次怎样乱序、重复或重叠，每个输入都恰好应用一次，并且按顺序。
- 批次从期待值之后开始（中间有缺口）：整批不应用，计入 `gaps`，等后续批次补上。
- `apply` 返回 false：停在该输入，返回 FAILED，下一次从这里继续。

**测试**：报文布局逐字节固定；批次往返并在待确认过多时发最旧的 32 个；容量不足时返回 FULL 并给出大小、不写字节；两种报文的逐截断（每个截断放进大小恰好的堆块）、尾随字节和每个字段的畸形值；收件箱的去重、重叠、缺口和 `apply` 拒绝。

端到端用例：一个会预测的客户端与一个带阻力（客户端不知道）的权威服务端，经过一个丢 30%、延迟 0..3 tick、会重复和乱序的信道运行 600 tick。检查以下几点：
- 服务端恰好按顺序应用 600 个输入，确实收到过重复批次。
- 客户端确实发生过预测错误，并且从未触发 resync。
- 信道排空后，客户端的预测状态与服务端逐字节一致。

**变异**：31 项。首轮 6 项存活：编码容量差一、数量上限、输入大小字段、快照大小字段、缺口判断差一、快照状态大小上限。补边界用例后都判红，第二轮又补了输入大小上限一例。1 项等价变异：`end <= next_tick` 改成 `<`，相等时走通用路径，结果同样是全部计为重复、不应用。

**fuzz**：`fuzz_prediction_wire`（smoke 种子 89，进 CI 三处 fuzz 构建列表）。种子取库自身编码的 3 输入和 40 输入批次，以及一个快照；变异包括字节翻转、插入、删除、截断，以及覆写 tick、数量和大小字段的极值。不变量：
- 不越界。
- 拒绝时输出为零。
- 接受的批次长度恰好、指针在输入内。
- 接受的快照重新编码后逐字节相同。
- 收件箱按严格 tick 顺序应用，且不超过批次数量。

种子 89 和 113 各 200000 次在 ASan+UBSan+leak 下干净。负向对照 4 项均判红：批次长度只查下限、快照长度只查下限（heap-buffer-overflow）、不查保留字节、去掉缺口判断。

**验证**：normal / ASan+UBSan / TSan 下 `test_break_prediction` 14/14、`test_break_prediction_wire` 9/9。Windows 实机 MSVC（`/W4 /WX`）14/14、9/9，fuzz 20000 次干净；首次在实机上编译时 C4310（常量截断转换）报错，已改为先赋给 `u32` 再截断。`build-current-vk` 非 fuzz 全量 462/462，fuzz 24/24。

## 6. 远端实体的快照插值（`break_snapshot_interp`）

源码：`engine/src/network/break_snapshot_interp.{h,c}`。测试：`engine/tests/test_break_snapshot_interp.c`（12 例）。

预测只用于本地实体。其他实体的快照按固定 tick 频率到达，但会迟到、不均匀，偶尔乱序；收到一帧画一帧会让它们抖动。做法是按「估计的服务端时间减去插值延迟」渲染，在这个时刻前后的两个快照之间混合：位置线性插值，朝向用四元数 slerp 并取较短的弧。

- 每个实体一个 `BreakSnapshotInterp`，最多保存 32 个快照，按 tick 排序。重复 tick 返回 DUPLICATE；缓冲区满时丢掉最旧的，但比最旧的还旧的快照返回 TOO_OLD。输入的四元数会被归一化，零四元数和非有限值被拒绝。
- `sample(render_tick)` 接受小数 tick：
  - 在两个快照之间：插值（INTERPOLATED）。
  - 超过最新快照：沿最后一段速度外推，最多 `max_extrapolate_ticks` 个 tick，之后停在外推终点（EXTRAPOLATED，然后 HELD）。只有一个快照、外推关闭，或最后一段本身是传送，都直接停在最新快照。这样丢一个包时实体不会立刻冻住，长时间断线时也不会一直飞出去。
  - 早于最旧快照：停在最旧快照（HELD）。
- 两个快照之间的间隔超过 `max_gap_ticks` 时不混合，视为传送或离开视野：渲染时间到达较新的快照之前一直显示较旧的那个，恰好等于上限时仍然混合。
- `discard_before(tick)` 丢掉更旧的快照，但保留 `tick` 之前最新的一个，后续采样仍需要用它混合。
- 两个朝向几乎相同时改用归一化线性插值，避免除以接近 0 的 sin。

**测试**：线性插值与端点；slerp 的中点和四分之一点、取反的四元数走同一条较短弧、几乎相同的朝向不产生 NaN；归一化与拒绝；乱序到达后排序、重复；外推、外推上限、外推关闭、单个快照；传送后不外推；超过间隔上限不混合而恰好等于上限仍混合；早于最旧快照；满缓冲区丢最旧、拒绝更旧、之后仍可插入中间的 tick；`discard_before` 的保留规则、恰好落在 tick 上、NaN 不丢任何快照；参数校验。随机性质测试：200 个 tick，25% 丢包，随机迟到最多 3 个 tick，每次采样检查朝向是单位四元数，并在两个已到达快照之间与直接计算的线性插值比较。

**变异**：31 项。首轮 6 项存活：
- slerp 的第一个权重写错：中点处两个权重相等，所以中点测试看不出来；补四分之一点后判红。
- `discard_before` 的比较 `<=` 改成 `<`：补「恰好落在 tick 上」一例后判红。
- 与第一个快照比较时 `<=` 改成 `<`，以及这一分支里「恰好在第一个快照上并且可以混合」的两项特判：这段特判没有可观察的效果，因为插值路径在 t=0 时给出同样的位姿，只是结果码不同。删掉特判，改为只在严格早于第一个快照时返回 HELD；其余情况交给插值路径。
- `discard_before` 对 NaN 的检查：NaN 比较恒为假，本来就不会丢弃任何快照，删掉该检查并在注释里写明，补一例固定这一行为。

另外 3 项（满缓冲时插入点不前移、丢最旧时不前移、只有一个快照仍外推）在测试中以失败或 ASan 越界判红。

**验证**：normal / ASan+UBSan / TSan 下 12/12；Windows 实机 MSVC（`/W4 /WX`）12/12；`build-current-vk` 非 fuzz 全量 464/464，fuzz 24/24。`test_repo_naming_contract` 首次运行时抓到头文件注释中的禁用词，已改正。

## 7. 在 `break_net` 消息注册表中登记

两种报文登记为 `break_net` 的正式消息，信封层会先按上限拒绝过大的载荷，再交给解码器：

| 消息 | id | 方向 | 版本 | 载荷上限 | 阶段 | 重复策略 |
| --- | --- | --- | --- | --- | --- | --- |
| `BREAK_NET_MESSAGE_ID_PREDICTION_INPUT` | `0x400c` | 对端到服务端 | 1..1 | 64 KiB | AUTHENTICATED | IDEMPOTENT |
| `BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT` | `0x400d` | 服务端到对端 | 1..1 | 28 + 16 KiB | AUTHENTICATED | IDEMPOTENT |

重复策略取 IDEMPOTENT，因为批次按设计会重叠和重发，由服务端的收件箱去重。

**修正一个上限问题**：登记时测试发现，原先的批次上限是 32 个输入，每个最多 4096 字节，合计 131 KiB，超过了信封 64 KiB 的载荷上限，这样的批次根本发不出去。现在批次总长（含头部）上限为 `BREAK_PREDICTION_WIRE_MAX_INPUT_MESSAGE` = 64 KiB：
- 编码端在 32 个和「能装进 64 KiB 的个数」中取较小者。例如 4096 字节的输入每批 15 个。
- 解码端拒绝超过 64 KiB 的批次，即使数量和长度一致也拒绝。

注册表的上限与这个值一致，所以信封层和解码器对「最大的合法批次」给出同一个答案。

**测试**：
- `test_break_session` 检查两条消息的 id、上限、版本、阶段和重复策略，并检查上限等于解码器能接受的最大报文。信封编码时，恰好等于上限的载荷可以编码，多 1 字节返回 OVER_LIMIT。注册表总数从 31/32 变为 33/34。
- `test_break_prediction_wire` 新增「大输入的批次装进一个信封」一例：20 个 4096 字节输入每批发 15 个；16 个时数量和长度一致，但超过 64 KiB，被拒绝。
- 两项变异（编码端不按 64 KiB 截断、解码端不查总长）都判红。
- `fuzz_prediction_wire` 种子 89 跑 200000 次干净。

**验证**：
- Snowflake 构建（ASan+UBSan）下 `test_break_session` 43/43，`-L network` 28/28，`-L "snowflake|editor"` 33/33。
- `build-current-vk` 非 fuzz 全量 464/464，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，`test_break_prediction_wire` 10/10，网络、预测、会话、World 相关测试全部通过。

本提交自身的远端工作流结果不在此预写。

## 8. 会话层接线（`break_prediction_session`）

`engine/src/network/break_prediction_session.{h,c}` 把服务端的输入收件箱和快照发送接到 `break_net` 会话管理器与 reactor 上，编入 `break_net`（只在 `BREAK_ENABLE_SNOWFLAKE=ON` 时构建）。

- **连接**：每个打开的连接占一个槽，槽里有一个 `break_prediction_inbox` 和一个拒绝计数。`open(conn, first_tick)` 从 `first_tick` 开始收输入；`first_tick` 为 0、连接已打开、槽已满都返回 false。`close` 释放槽，重新打开的连接从新的起点开始。槽数为 1..4096。
- **接收**：`attach(session, manager)` 为 `0x400c` 注册 handler。handler 解码批次，把每个新输入按 tick 顺序交给调用方的 `apply` 一次，并附带连接号。重复和缺口计入统计。
- **失败语义**：批次解码失败、或者来自没有打开的连接，handler 返回 false。会话管理器把它记为 HANDLER_FAILED，但对非认证消息不会关闭会话；本模块把它计入该连接的 `rejected()`。是否断开持续发坏批次的对端，由调用方根据 `rejected()` 决定。`apply` 返回 false 时批次停在该输入，handler 同样失败，下一个批次从同一 tick 继续。
- **发送**：`send_snapshot(conn, state)` 用该连接收件箱的最后 tick 编码快照，经 `break_net_reactor_send` 以 `0x400d`、版本 `BREAK_PREDICTION_WIRE_VERSION` 发出。`send_snapshot_at(conn, committed_tick, state)` 用于角色等入队后延迟执行的场景：允许初始 tick 0 和同 tick 的内容更新，但拒绝超过 inbox-last-tick 的确认、未知连接和 NULL。没有 reactor（只收模式）时两者都返回 `BREAK_NET_SEND_INVALID`。
- **线程**：所有调用都在轮询会话管理器的逻辑线程上进行，本模块不加线程、锁或原子操作。

**测试**：`test_break_prediction_session` 9 例，先以链接失败为 RED。测试用 Snowflake 的回环 reactor 和真实会话管理器，把会话推进到已认证状态后投递 `MESSAGE_RECEIVED` 事件；出站快照用 `break_net_reactor_poll_outbound_for_test` 取出后再解码比对。覆盖两个连接各自按序应用、重叠批次去重、缺口、坏批次和未打开连接的拒绝、apply 中途失败后续传、快照携带最后 tick、显式初始 tick 0、同 tick 状态更新、超过 inbox-last-tick 的拒绝、输入长度与配置不符时拒绝、只收模式不能发送、开关连接与上限、配置校验。

**变异**：25 项。其中「`find` 不检查槽是否在用」一项起初存活，补上「新建会话对连接 0 查不到」的断言后判红。「`send_snapshot` 不检查 reactor 为 NULL」是等价变异：`break_net_reactor_send_correlated` 对 NULL reactor 同样返回 `BREAK_NET_SEND_INVALID`。这个检查仍然保留，让只收模式的语义不依赖下层实现。其余全部判红。

**验证**：
- Snowflake ASan+UBSan 构建 8/8 无泄漏，`-L "network|snowflake|editor|session"` 59/59。
- TSan 构建 8/8；`-L "network|snowflake|session"` 32/33，唯一失败是 `test_core_app_network_offline`，即本机 Fedora 上已记录的 Lua longjmp CHECK 环境问题，与本改动无关。
- `build-current-vk` 非 fuzz 全量 464/464，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，相关测试 24/24。Windows 构建没有开 Snowflake，所以本模块不在其中编译。

仍未交付：把预测接入 World/ECS。组件层的绑定见第 9 节。

本提交自身的远端工作流结果不在此预写。

## 9. 绑定到 ECS World 的组件（`break_prediction_world`）

`engine/src/network/break_prediction_world.{h,c}` 把预测器的状态绑定到 ECS World 里一个实体的一个组件上。状态就是这个组件的字节，`state_size` 取组件注册时的大小。这个模块不依赖 Snowflake。

- **客户端**：`break_prediction_world_create` 读取实体当前的组件值作为已确认状态，并创建一个预测器。每次 `apply_input` 或 `reconcile` 成功后，都把预测状态写回组件，读 World 的系统看到的就是预测结果。预测器是唯一的事实来源：在它之外对组件的修改，会被下一次成功调用覆盖。失败的调用不写组件，所以这种修改在失败调用之后仍然保留。
- **服务端**：`break_prediction_world_step_authoritative(world, entity, component, step, user, input)` 用同一个 step 函数推进权威 World 里的组件，可以直接放在 `break_prediction_session` 的 apply 回调中。两边运行同一个确定性 step，快照才能对上。step 返回 false 时组件不变，结果为 FAILED。
- **实体或组件消失**：实体被销毁、组件被移除时，调用返回 INVALID，不运行 step，预测器也不前进。`reconcile` 在任何非 OK 结果下都会把 report 清零。
- **校验**：组件 id 越界、实体不存在、实体没有该组件，都由 `world_get_component` 返回 NULL 判定，组件大小只在它成功后才读取。ECS 允许实体挂一个从未注册过的组件 id，此时大小为 0。客户端靠 `break_prediction_create` 的 state_size 检查拒绝这种情况，服务端单独检查。组件大于 `BREAK_PREDICTION_MAX_STATE_BYTES` 时两边都拒绝；恰好等于上限时可以使用。
- World 是借用的，必须比绑定活得久。所有调用都在拥有者线程上进行，本模块不加线程、锁或原子操作。

**测试**：`test_break_prediction_world` 9 例，先以链接失败为 RED。覆盖：
- 组件跟随预测。
- 校正后组件改写为重放结果。
- 外部修改被覆盖，失败调用不写组件。
- 失败时预测器和组件都不变。
- 实体销毁、组件移除时拒绝且不前进。
- 创建参数校验，包括未注册、大小为 0 和超过上限的组件。
- 最大状态大小在两端都可用。
- 服务端权威 step。
- 客户端和服务端两个 World 用相同输入运行 60 tick：服务端在 tick 30 自行移动实体，客户端随机收到晚 3 tick 的快照。期间确实出现分歧和校正，最后一次快照后客户端组件与服务端当前值相等。

**变异**：27 项，26 项判红。存活的是去掉 `create` 中 `!initial` 检查。有这个检查，实体没有组件时返回 INVALID；去掉后读取越界的组件大小，再由 `break_prediction_create` 因 `initial_state` 为 NULL 返回 INVALID，结果相同。所以这是等价变异，但检查必须保留：它挡住了越界读取 `component_sizes`。初版另有几项存活：重复的 `world_entity_exists` 检查和独立的组件 id 边界检查，前者与 `world_get_component` 的校验重复，已删除；把读取大小移到 `world_get_component` 成功之后，后者也随之删除。另外补了输入大小断言，以及最大状态大小一例。

**验证**：
- normal、ASan+UBSan、TSan 下 9/9。
- `build-current-vk` 非 fuzz 全量 465/465，fuzz 24/24。
- Windows 实机 MSVC 全量构建通过，本测试 9/9，相关测试 25/25。

### 9.1 从复制镜像 World 校正

客户端收到的服务端状态通常是 `break_world_session_drain` 应用到镜像 World 的增量。`break_prediction_world_reconcile_from_world(pw, mirror, mirror_entity, tick, report)` 读取镜像 World 里对应实体的同一个组件，把它作为 `tick` 的服务端状态进行校正，`tick` 取已应用增量的目标 tick。它只读镜像，不写镜像。镜像实体不存在、没有该组件，或组件大小与绑定不同时返回 INVALID。

**预测不能写进镜像 World。** 增量只能应用到与其基准快照完全相同的 World 上（`world_matches_snapshot` 逐字节比较）。预测值一旦写进镜像，服务端的下一个增量就会因 `BREAK_DELTA_BASE_MISMATCH` 应用失败。因此客户端要用两个 World：镜像 World 只接收增量，表现 World 绑定预测。两边的实体编号可以不同，调用时分别传入。

**测试**（`test_break_prediction_world` 增加 3 例，共 12 例，先以链接失败为 RED）：
- 端到端：服务端 World 逐 tick 推进，第 20 tick 自行移动实体。每隔随机若干 tick，用 `break_world_snapshot_build` 和 `break_world_delta_diff` 产生增量，客户端应用到镜像 World，再从镜像校正表现 World。期间至少有一次误预测，最后表现 World、镜像 World 和服务端三者相等。状态与基准相同时，增量返回 `BREAK_DELTA_ALREADY_APPLIED`，测试也接受这种情况。
- 反例：把预测绑定到镜像 World 本身，下一个增量返回 `BREAK_DELTA_BASE_MISMATCH`。这条测试把上面的限制固定下来。
- 镜像实体校验：没有组件、组件大小不同、镜像为 NULL、实体已销毁，都返回 INVALID 且 report 清零；镜像实体编号与绑定实体不同时也能正确校正。

**变异**：8 项，7 项判红。存活的是去掉 `!state` 检查：此时 NULL 的 state 交给 `break_prediction_reconcile`，同样返回 INVALID，属于等价变异。检查仍保留，因为后面的大小比较要读 `component_sizes`。

**验证**：normal、ASan+UBSan、TSan 下 12/12；`build-current-vk` 非 fuzz 465/465，fuzz 24/24；Windows 实机 MSVC 全量构建通过，本测试 12/12，相关测试 25/25。

仍未交付：
- `core_app` 服务端已启用（`--prediction`，见 `docs/design/core_app_integration.md` 2026-11-27 补充），驱动的是每个连接一个、不属于关卡的物体。客户端侧的镜像 World 与表现 World 接线，以及改用关卡中真实的用户实体，仍未完成。
- 预测之外，表现 World 中其他远端实体的同步，由调用方结合 `break_snapshot_interp` 完成。

本提交自身的远端工作流结果不在此预写。

## 10. 角色回放的 canonical 碰撞上下文基础（2026-12-09）

`physics_replay_context.{h,c}` 新增 BRCC/v1：48 字节头、每个刚体 181 字节、最多 32 个刚体，payload 上限 5840。所有字段按 little-endian 显式编码，包含 `spawn_pos`、过滤、shape、朝向和生命周期；不使用结构体 padding、进程指针或 `physics_snapshot_save()` 的 ABI 内容。registry 新项为 `0x4022`，crypto 开/关数量为 39/36。

- **严格 codec**：截断、尾随、非法版本/bool/shape、非有限浮点、负几何尺寸、保留位和错误指纹均拒绝；输出失败原子。独立手写 golden 覆盖全部字段。
- **历史**：按 level、effective input tick 和 revision 保存完整 canonical 内容。重复幂等，同 tick 高 revision 替换，旧 level/低 revision 不改历史；满容量不覆盖。裁剪保留确认 tick 所需的最新前驱，不能把所有旧项一概删除。
- **本地应用**：活动与 spare `PhysicsWorld` 预先创建，完整构建并刷新 BVH 后才交换；非法内容、超容量、旧 level 和错误 revision 不改变活动 world。墙加入、存在和 park 后，真实 `character_update()` 与直接权威世界的结果一致。
- **生产发布（Task 3）**：`core_app_prediction_context` 已在 level-users 组合中接入真实 `CoreLevel.physics`、认证/欢迎门禁、prediction inbox 的每连接下一输入 tick 与 reactor。canonical 内容共享 revision，OVERLOAD 保留每连接原 pending 字节；close/reset 清理对应状态，旧 level 销毁前解绑。未启用该组合时没有驱动或新 trace。
- **真实闭环（Task 4）**：独立 `test_core_app_net_client prediction-context` 经 TLS/AUTH-v2 接收并保存 BRCC，收包不改活动 world；只有显式选择输入 tick 才应用。实测旧前驱 tick 1/revision 2、载具变化后 tick 9/revision 3，两个 session 共 applied=3、protocol_errors=0、stale_rejected=2；旧 revision 与旧 session 的拒绝分别验证。
- **范围**：这是独立测试客户端的碰撞上下文闭环，不是完整生产客户端，也未启用真实角色预测。后续规格是 `docs/superpowers/specs/2026-12-09-prediction-replay-context-design.md`；tick-aware 回调属于后续角色切片，不在本项添加未使用接口。

实测 `test_physics_replay_context` **9/9**、`test_core_app_prediction_context` **5/5**；Task 3 五项 focused CTest **5/5 PASS**，transport 为 **159/159**。Task 4 新旧场景与 CI 语义 **5/5 PASS**，macOS Snowflake 选择式本地注册为 **26** 项。忽略内容变化、收包即应用、绕过旧 session 门禁及前述 codec/历史/发布变异均实际判红后恢复。本项不宣称完整普通回归、远端 CI、跨机或全模块 CryENGINE parity。

## 11. 真实角色预测、校正与回放（2026-12-10）

`core_app_character_prediction` 将完整 `CharacterController` 编为 76 字节 BRLC/v1，并经 `BreakPrediction.step_tick` 在实际输入 tick 的 BRCC 回放 World 上执行真实 `break_kernel_move_wish()` 与 `character_update()`。服务端只确认 CoreAppThread 实际消费的输入，支持真实出生 tick 0 和同 tick 内容变化。

独立 `test_core_app_net_client character-prediction` 使用固定 Snowflake、TLS/AUTH-v2、真实 World full、BRCC 与 BRPS。slot 来自当前认证 key 的 World identity；快照严格解码，并在 session/level、历史和指纹匹配后才 reconcile。初始 tick 0 只允许当前 session/level 的首个 effective-tick-1 出生上下文；其他 tick 的执行环境仍按实际输入 tick 选择。快照指纹由 `snapshot_tick+1` 的已收状态后上下文验证，上下文未到时保留 pending，不把未来 World 提前用于角色步进。

真实场景先以不同本地出生位置应用两个输入，再接受权威基线。实测 `inputs=2 corrections=18 replayed=36 protocol_errors=0 stale_rejected=0 session_changes=0 mispredicted=1 converged=1`；最终表现与最新服务器 BRLC 逐字节相同。错误指纹在 reconcile 前拒绝；忽略指纹或直接替换预测器而不回放均实际判红。

`world-level-users` 与 `prediction-context` 已迁移到同一真实角色辅助层，不再把 76 字节状态交给旧 24 字节解码。World 移动/落地、真实墙/载具、旧 revision、重连与旧 session 拒绝仍验证。真实 idle 的同 tick 更新在 pending 输入存在时可产生合法 correction，因此旧整数路径的“零误预测”不再作为角色正确性的判据；改为要求全部确认、protocol_errors=0 和最终逐字节收敛，不隐藏实际 correction 数。

新回路、两个迁移场景、普通 prediction、combat 和 CI 执行语义 **6/6 PASS**；macOS Snowflake 同一选择式本地注册 **27** 项。这里仍不是完整生产客户端、共享 live World 或全模块 CryENGINE parity；远端 CI、实体平台和跨机仍 NOT RUN。

## 补充（2026-12-10）：生产只读 World 接收器与预测边界

`core_app --connect` 现已让发布二进制直接接收权威 World：固定 Snowflake、显式 CA、TLS、AUTH-v2、SESW、CSNP、BRFG/BRWD/BRWC，支持同连接换代。正式组件拥有独立客户端 World，先 drain 到 staging、验证 target 后原子提交 presentation，再发控制；它不是共享 live World，也不接受对端写入服务端 simulation。

该入口目前不发送 BRPI，也不把 BRCC/BRLC 接入生产角色预测。已有 `test_core_app_network_character_prediction` 仍证明独立测试客户端的真实校正与回放，但发布客户端的预测输入、生产角色表现和完整游戏循环仍是后续工作。新回路的生产进程实测为 level 2、applied=46、rebased=1、acks=46、errors=0；联合回归 11/11，无远端 CI 或跨机结论。

## 12. 预测重连测试的旧关卡终点竞态（2026-12-11）

`test_core_app_network_prediction_context` 的旧 `core_app_prediction_context.scenario` 在 90 tick 退出；并行运行曾让第二个 TCP/TLS 连接打开后尚未认证就遇到关卡停止，客户端在 CHALLENGE 前收到 EOF。保留现场为 `build-baseline/inflight-final/prediction-registered-28.log` 及其 `prediction/network.trace`，其中 `opened=2 authenticated=1`，最后输出 frame=89。这是测试场景终点与重连步骤的竞态，不据此宣称生产预测算法已修复。

回归现在通过 `CORE_APP_TEST_RECONNECT_SERVER_TRACE` 指向真实 server trace，在关闭首连接前等待实际 level-1 frame=90；发现 `runtime_stopped` 立即失败，不使用固定 sleep。旧短场景在 `prediction-boundary-red.log` 中实际失败于 `prediction_context_reconnect_fixture_boundary`。修正后 scenario 保留全部输入/载具事件和 revision/session 断言，只把 quit 延至 1500，并将该用例的 network poll 改为 1 ms，避免结束后空转。环境变量在 driver 的 `execute_process` 后清除，不泄漏给其它模式。

修正后的串行/并行证据为 `bounded-close-green.log`（3/3）与 `bounded-close-stress.log`（60 轮并行全通过）；含本项的 focused 为 19/19，ASan+UBSan/LSan 包含本项共 16/16。生产 TSan 的 Lua `longjmp` 边界不变，仍不把生产全进程 TSan 记为已运行。首轮全量另一个 `protocol_errors=1` 形态在新边界下未复现，不把未复现等同于独立根因已证明。

后续第二轮全量仍有本项一次失败（`13-full-ctest-after-fix.log`），定向压力随后复现。定位为已确认同 tick 的内容更新需要等待匹配 revision，不能在旧同 tick 上下文指纹不匹配时立即校正或丢 pending。真实 canonical 同 tick 回归先 RED 后 GREEN，见 `prediction-same-tick-{red,green}.log`。

旧 tick 应用的后续失败不是单一历史丢失：`16-old-tick-diagnostic.log` 同时证明 history_select=OK、old/selected revision 都为 2、指纹相同，而活动 World 已是 revision 4。测试先 reset 到 fresh World，再验证旧 tick、变化 tick和旧 revision 原子拒绝，未放宽 STALE 规则。固定 tick 1 还可能已被合法裁剪，因此显式应用前会选择实际仍保留、早于变化点的历史项，深拷贝 canonical 内容并验证其 revision 更旧；初始 body/vehicle 检查不删除。曾假设的历史容量修正及其重写夹具已完整撤回，不是交付内容。`prediction-fresh-world-green.log` 与 `prediction-retained-old-green.log` 为相应修正后的预测回路 **2/2 PASS**。这些只修改独立测试客户端，不代表生产预测已接线或完整 CryENGINE parity。


最终代码提交 `d6f96c74eceff505a466939f5fb1e6e3637578fa` 仍只含测试客户端、测试驱动和场景。完整普通构建及未过滤全量实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**，见 `build-baseline/inflight-final/20-full-final-code.log`；最新独立 scoped 复审 **Ready=Yes，零 findings**。生产预测接线和生产 full-process TSan 不在本项交付范围。首轮验证提交 `1523f33649054c2918113fad1d56277909e44304` 的三项最终 HEAD 合同 **3/3 PASS（185.70 秒）**，随后已普通 fast-forward 到该 SHA；Actions **NOT RUN**，PR=`[]`。最终状态提交不预写自身 SHA，仍需在其自身 HEAD 重跑同一合同。

## 13. 生产客户端发送移动输入（2026-12-13）

`core_app --connect HOST:PORT --world-replication --level-users --scenario PATH` 现在可以接 `--prediction --level-users` 服务端：

- World 接收注册该服务端的预测槽组件 7..18，因此 schema hash 一致，能应用 World。此前生产客户端只注册 1..6，对这种服务端一个 World 包都应用不了，却仍以 0 退出（`applied=0`）。
- 每个新的 CSNP 产生一条移动输入（`core_app_remote_input_move`，见 `input_extended.md` "Remote movement input"），输入 tick 从 1 开始按产生顺序编号。未确认的输入保留在窗口里，每批全部重发。BRPS 快照给出服务端已应用的最后输入 tick，客户端丢掉不超过它的部分。窗口上限是 `CORE_APP_LEVEL_USERS_MAX`（8），等于服务端每连接的输入队列长度；窗口满时这一帧不产生新输入，计入 `move_window_full`。BRPS 的 tick 超过已产生的最后 tick 算协议错误。
- 第一版用 `BREAK_PREDICTION_WIRE_MAX_BATCH`（32）做窗口。服务端队列满后 `net_prediction_apply` 返回 false，inbox 停在原 tick，`apply_failed` 一路增长，实测 250 帧只应用 73–95 个输入。窗口改为 8 以后 `apply_failed=0`。
- 新增 `break_prediction_wire_encode_batch`，供没有预测器的发送方编码连续输入，字节与 `encode_inputs` 相同。

这一步只发送输入并跟踪确认，还**没有**本地角色预测、回滚重放或表现。客户端解码 BRPS 角色状态是后续补上的，见下文“后续：解码权威角色状态”。服务端按自己的帧推进输入队列，每帧最多消费一个，所以输入 tick 与服务端帧不一一对应。

证据为 **unit + 真实两进程 loopback**：
- `an_explicit_batch_matches_the_predictor_encoding` 先编译失败 RED，`test_break_prediction_wire` 11/11。
- `test_core_app_network_remote_level_user_move`：生产服务端与生产客户端两进程。客户端第 150–400 帧按住 D。断言客户端 World 应用了 10 个实体且 errors=0，确认 tick 不超过产生 tick；服务端 `apply_failed=0`、`rejected=0`，至少 8 次 `ax=8` 被应用，x 增大，且只出现 `ax=0/8`。连续 3 次通过，实测 strafes 117–126，x 从 0.9 增到 10.8–11.6。
- 三项有效变异 RED：不注册槽组件、不发送、不丢弃已确认输入。去掉调用的那一版因函数未使用导致编译失败，不计入，改为提前返回后 RED。
- CLI 合同：`--connect --level-users` 允许，`--connect --level-users --prediction` 仍拒绝。CI Snowflake 选择 57→58，合同先改，实际 RED 后再改 `ci.yml`。

### 后续：解码权威角色状态

客户端现在用 `core_app_character_prediction_decode` 解码每个 BRPS 的 76 字节角色状态，解码失败算协议错误。它保留确认 tick 不倒退的最新状态，作为 `move_acked_tick` 对应的权威位置，写进 `network_client_stats` 的 `move_character_valid/x/y/z`。`core_app_remote` 因此链接 `core_app_character_prediction`。`test_core_app_remote_driver` 的链接顺序也补上了 `core_app_character_prediction engine`，否则静态库里的物理符号无法解析。

真实回路新增两项断言：客户端最终的 x 大于 5，并且与服务端 trace 里该 level user 的某个 x 逐字相同。连续 3 次实测 client_x 等于服务端最终 x（11.02–11.36）。变异（把 x 写成 z）RED 后恢复。本地预测与回滚仍未接入。

### 后续：接收碰撞上下文并核对指纹

生产客户端现在收下 BRCC（`BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT`），放进当前关卡的 `PhysicsReplayContextHistory`（容量 64）。规则如下：

- 别的关卡的上下文忽略。解码失败或破坏历史顺序算协议错误。
- 历史满时先丢掉早于"最新确认 tick + 1"的条目，再追加。
- 关卡变化时清空历史。

每个被采用的 BRPS 角色状态都要与对应上下文核对碰撞指纹。输入 tick T 之后的状态是在 tick T+1 的上下文里推进出来的（与独立测试客户端的 `context_tick` 规则一致），所以核对的是那个上下文。结果分三种计数：相等计 `move_context_matched`，不等计 `move_context_mismatched`，上下文还没到计 `move_context_pending`。这正是本地预测推进时要用的上下文。

真实回路断言 matched ≥ 1、mismatched = 0，服务端 `send_failed=0`。连续 3 次 matched 为 444–458，mismatched 为 0。两项有效变异 RED：指纹比较错位、不接收 BRCC。直接把分支改成 return 的那一版因函数未使用编译失败，不计入。本地预测与回滚仍未接入。
### 后续：本地角色预测与回滚重放

生产客户端现在用 `BreakPrediction` 在本地预测自己的角色，步进函数与独立测试客户端相同（`core_app_character_prediction_step_tick`），回放 World 是上面保存的 BRCC 历史。

- **建立**：第一个指纹匹配的 BRPS 状态在它的 tick 上建立预测器，随后把仍未确认的输入逐个预测上去。关卡变化时销毁预测器，下一个匹配状态重新建立。
- **预测**：每产生一条移动输入就立即预测一步（`predict_inputs`）。tick 不连续或步进失败计入 `predict_failures`，输入照常发给服务端。
- **校正**：之后每个指纹匹配的 BRPS 调用 `break_prediction_reconcile`。预测错误计 `predict_corrections`，重放的输入数计 `predict_replayed`；校正后没有未确认输入、且预测状态与服务端逐字节相同时计 `predict_converged`。
- **同 tick 重发不重放（这一阶段的历史策略）**：服务端每个 owner tick 都会重发当前已提交 tick 的状态。服务端在没有输入的 tick 也推进角色，所以同一个 tick 的状态会一直变。如果每次都校正并重放最多 8 个未确认输入，客户端会因此每秒做上千次物理步进。第一版正是这样，实测约 475 次校正里 458 次判为预测错误，客户端跟不上 headless 服务端，确认 tick 停在 25 左右，回路稳定失败（10/10）。这一阶段只要还有未确认输入，就跳过与已确认 tick 相同的状态，计入 `predict_deferred`：下一个被确认的 tick 会取代它。没有未确认输入时照常应用，空闲漂移仍会收敛。最终服务端步算法已移除该 defer 路径，见第 14 节。
- 统计行新增 `predict_valid/inputs/reconciles/corrections/replayed/converged/failures/deferred/x`。

真实回路新增断言：`predict_inputs` 等于产生的输入数，`predict_reconciles` 不少于确认 tick，`predict_failures=0`，预测的 x 大于 5。连续 10 次通过，实测输入 207–209、校正 199–201、预测错误 22–26、跳过 247–299，预测 x 与服务端最终 x 相同（9.91–11.78）。ASan 构建 3/3。三项变异 RED：不跳过同 tick 重发、不做本地预测、不校正。

这一阶段的限制：服务端在没有输入的 tick 也推进角色，而客户端只在自己有输入时预测一步，两边的步数不同，所以只要有未确认输入，就会出现预测错误。当时 `predict_converged` 在本回路里仍是 0。让客户端按服务端的 tick 预测，需要服务端告诉客户端每个 tick 吃掉了哪个输入，这是后续工作。表现层仍显示权威位置，没有把预测位置画到屏幕上。

### 后续：空闲帧沿用最近一次输入（2026-12-14，第 1 步）

设计：`docs/superpowers/specs/2026-12-14-character-prediction-idle-steps-design.md`。

参考 CryENGINE 3.1.2 的 `CNetPlayerInput` 在每个 `ENTITY_EVENT_PREPHYSICSUPDATE` 都用当前输入推进远端角色（`NetPlayerInput.cpp:40`、`Player.cpp:419-422`），没有新输入的帧沿用最近一次收到的输入；只有 `sv_input_timeout > 0` 且超时时才清零，该 CVar 默认 0（`NetPlayerInput.cpp:181-191`；CVar 注册在 `Game/GameDll` 的 CVar 表第 555 行）。Break 此前在没有排队输入的 tick 用 `ax=0, ay=0` 推进角色，与参考不一致。

`core_app_level_users_apply` 现在为每个槽保存最近一次消费的输入（`last_ax/last_ay`），不带 `HAS_INPUT` 的意图沿用它，加入时为零；每次 `character_update()` 后 `steps` 加 1，加入时清零。`CoreAppLevelUserEvents.applied` 仍是原样的意图（录制文件写的就是它，回放不变），实际使用的输入放在新的 `stepped_ax/stepped_ay`，`event=level_user` trace 打印的是后者。

新测试 `level_users_idle_frames_reuse_the_last_input`、`level_users_rejoin_resets_steps_and_last_input` 先编译失败为 RED，实现后 `test_core_app_runtime` 104/104；level-user、prediction、core_app network/transport/runtime/remote/lifecycle 相关 85/85。回路中的 `predict_converged` 仍为 0，因为客户端还没有补上空闲步，这是第 2–4 步（BRPS v2 携带模拟步、服务端发送、客户端补步）。

### 后续：带模拟步的 BRPS（2026-12-14，第 2 步）

`break_prediction_wire_encode_snapshot_steps(tick, sim_step, ...)` 编码负载版本 2 的 BRPS：`"BRPS" | u8 2 | u8 0 | u16 0 | u64 tick | u64 sim_step | u32 state_size | state`，头 28 字节。`sim_step` 是服务端对该状态执行的模拟步数，包括没有新输入的步。`break_prediction_wire_decode_snapshot` 同时接受版本 1 与版本 2，`BreakPredictionSnapshot` 新增 `sim_step`，版本 1 解码为 0。envelope 的协议版本对两种负载都保持 `BREAK_PREDICTION_WIRE_VERSION`（BRPI 仍是版本 1），所以不需要新的消息 id。注册表的 BRPS 载荷上限为 `28 + 16 KiB`（`BREAK_NET_PREDICTION_SNAPSHOT_MAX_PAYLOAD`），按版本 2 的头计算；原先的 `20 + 16 KiB` 只够版本 1，状态大于 16 KiB - 8 字节的版本 2 快照会被信封层拒绝。回归测试 `default_registry_accepts_largest_stepped_prediction_snapshot`。

两种版本都只接受一种编码：截断、尾随字节、长度字段不符、保留位非零、未知版本、版本 2 用版本 1 的长度、版本 1 用版本 2 的长度均为 INVALID，输出清零。新测试 `a_stepped_snapshot_has_the_documented_layout_and_round_trips`、`malformed_stepped_snapshots_are_rejected` 先编译失败为 RED，`test_break_prediction_wire` 13/13，prediction/level-user/remote 相关 41/41。四项变异（`sim_step` 从 tick 偏移读、长度字段偏移固定为版本 1、编码写 tick 代替 `sim_step`、不查保留位）均 RED。服务端发送与客户端补步是第 3、4 步。

### 后续：服务端发送带模拟步的角色快照（2026-12-14，第 3 步）

`break_prediction_session_send_snapshot_stepped(session, conn, committed_tick, sim_step, state)` 与 `send_snapshot_at` 规则相同（tick 不得超过收件箱最后 tick，连接必须已打开，state 非空），只是发出负载版本 2 的 BRPS；发送缓冲按版本 2 的大小分配。`net_character_prediction` 改用它，`sim_step` 取该槽的 `CoreAppLevelUserSlot.steps`。

测试：`stepped_snapshot_carries_the_simulation_step`（`test_break_prediction_session` 10/10）先编译失败为 RED；`level_users_character_snapshots_follow_committed_ticks` 现在要求每个角色快照为版本 2 长度、`sim_step` 等于槽的步数，并新增一个空闲帧：同一个已提交 tick 重发时 `sim_step` 从 3 变成 4。实现前该用例 RED，实现后 `test_core_app_net_transport` 171/171。把 `sim_step` 写成已提交 tick 的变异 RED。

两个客户端都用共享解码器，版本 2 透明可解；prediction/level-user/remote/core_app network/transport 相关 72/72。客户端还没有使用 `sim_step`，回路的 `predict_converged` 仍为 0，这是第 4 步。

### 后续：客户端按模拟步核对预测（2026-12-14，第 4 步的前半）

远端客户端从每个 BRPS 读出 `sim_step`，记下上一次校正时的值。一次校正如果确认了 n 个输入、而服务端在这期间正好也只走了 n 步（`sim_step` 差等于 tick 差），说明这段时间里没有空闲帧，客户端与服务端在同一个碰撞上下文上执行了完全相同的步，预测必须逐字节一致。这类校正计入 `predict_aligned`，其中仍判为预测错误的计入 `predict_aligned_mispredicted`。

回路断言 `predict_aligned >= 1` 且 `predict_aligned_mispredicted = 0`。连续 5 次通过，`predict_aligned` 为 168–182（总校正约 190–200）。变异：客户端预测把横移量减半（`ax / 16`）后 131 次对齐校正中 82 次判错，回路 RED。

回路另断言按住 D 期间服务端 slot 0 的 `ax=8` 帧是连续的一段：空闲帧沿用最近输入，所以横移不会被零输入帧打断。把服务端改回空闲帧用零输入后，横移断成 16 段，回路 RED（第 1 步的单元测试之外，回路也能抓到这一回退）。

剩下的 25–27 次预测错误全部发生在客户端窗口满（8 个未确认输入）而停止产生输入、服务端继续用最近输入推进的空闲帧之后。要让这部分也收敛，客户端需要在预测里插入同样数量的“重复最近输入”步，这需要 `BreakPrediction` 支持预测步与输入 tick 不一一对应，是第 4 步的后半。`predict_converged` 仍为 0。

## 14. 生产客户端按服务端模拟步校正（2026-12-17，当前行为）

本节是第 13 节各阶段的最终接线记录，前文保留当时的失败和证据边界。2026-12-14 设计 §9.1 还记录过一次被丢弃的尝试：客户端在本地窗口满时按自己的帧数补空闲步，预测错误由 25–27 降至 16–20，却出现 3–34 次 `predict_failures`，`predict_converged` 仍为 0。客户端与服务端帧数不是共享时钟，本地猜测还会选择尚未收到的碰撞上下文，因此最终实现只插入 BRPS 实际报告的服务端步，不再使用本地 idle 计数。

### 14.1 原子重复步与三个 tick 坐标

`break_prediction_insert_steps` 在指定 pending 位置插入任意数量的重复步，重复输入的完整字节也写入 pending 环，而不是只重算状态。旧输入倒序后移，受影响后缀全部在 scratch 成功后一次性提交；插入和移位覆盖物理环回绕。调用方可以直接把 `pending_input` 返回的 borrowed 指针作为插入源：参数/shape/index/capacity 全部验证后，实现先把 `input_size` 字节保存到有界 `BREAK_PREDICTION_MAX_INPUT_BYTES`（4096）本地存储，再让插入回调和最终重复字节提交都读取这份保存值，避免环移动覆盖 alias 源。INVALID/FULL 不读取源，FAILED 仍在任何环/state 提交前返回，且不分配新内存。回调失败、参数错误或容量不足不会留下部分输入、状态、count 或统计变化。插入项可由 `pending_input` 枚举，`stats.inputs` 仍只计算真实 `apply_input`。

生产 `core_app_remote` 的预测器 tick 现在表示服务端 `sim_step`，不再表示输入 tick。它同时保存两个确认坐标：

- `P`：最后确认的 BRPI 输入 tick；
- `Q`：最后确认的服务端模拟步，也是预测器的 confirmed tick。

另需区分碰撞上下文 tick：真实输入 `T` 在预测的下一模拟步 `predicted_tick + 1` 应用，其元数据为 `{sim_step, T+1}`；在最后消费输入 `P` 之后插入的重复步使用 `P+1`。容量 64 的 modulo 元数据同时保存绝对模拟步，回调先核对绝对步再选择上下文，避免环槽复用误配。真实输入应用失败恢复对应槽；远程插入备份并在失败时恢复完整元数据双数组。确定性自测中的 `P=1,Q=7,T=2,S=9` 因而已知必须依次记录 idle `(8,2)` 和移位真实输入 `(9,3)`，不能用 `T+1` 代替 idle 的 `P+1`。

### 14.2 BRPS `(T,S,state)` 的精确分支

只有通过既有关卡/session/指纹检查的 BRPS 才进入此状态机：

1. **同输入 `T == P`**：在 `S >= Q` 时插入 `S-Q` 份最后确认输入，位置为首个 pending entry 之前，上下文为 `P+1`；`S-Q=0` 时不插入。随后以 `S` 调用 `break_prediction_reconcile`。旧的“有 pending 就跳过同输入快照并增加 `predict_deferred`”路径已移除。
2. **确认一个新输入 `T == P+1`**：除 `S >= Q+1`、BRPI pre-ack 窗口首项为 `T` 和 predictor pending 非空外，还必须证明 **predictor entry 0 就是输入 `T`**：其模拟步为 `Q+1`，该绝对步的元数据槽仍匹配且上下文为 `T+1`，entry 字节与 pre-ack `move_inputs[0]` 完全相同。缺少 entry、绝对步/上下文不符或字节不符都不得进入精确分支，而是 reset 到 `(T,S,state)`，只回放输入 tick `>T` 的项，不给 exact reconcile/correction/convergence credit。通过全部检查后，先保存将被消费的真实输入字节，在该真实输入前插入 `S-Q-1` 份输入 `P` 的重复步，上下文仍为 `P+1`，再以 `S` 校正。只有校正成功才把保存的字节采用为新的最后确认输入；更晚的真实输入保留，并随移位后的模拟步和各自 `input_tick+1` 上下文重放/等待。
3. **模拟步倒退 `S < Q`**：增加 `predict_failures` 并保留当前 `(P,Q)`、完整预测历史和较新的状态，不从旧模拟步重建，也不重复插入。
4. **其它无法证明的映射**：输入 tick 跳变、预期的真实输入缺失、最后确认输入字节不可用、`idle > UINT32_MAX`、容量/上下文/步进失败或 reconcile 非 OK，都进入权威 reset，而不是猜测时序或重复插入。

权威 reset 以最新 `(T,S,state)` 建立容量 64 的预测器，恢复 pre-ack 窗口中输入 `T` 的字节（tick 0 使用有效零输入），并且只按原 BRPI 顺序回放**输入 tick 严格大于 `T`** 的项。回放从 `S+1` 连续分配模拟步，各自使用 `input_tick+1` 上下文；`<=T` 的已确认输入绝不因外层尚未执行 post-snapshot drop 而被重放。回放失败计 `predict_failures`，保留有效权威基线/已成功前缀且不丢 wire 输入；创建分配失败返回 OOM。由时序/历史不可证明触发的 reset 才增加 `predict_timing_resyncs`，初始建立不增加。

### 14.3 完成排空与计数口径

活动 scenario 的 pump 仍在每个新 CSNP 至多产生一个真实移动输入，BRPI 窗口仍为 8，确认后继续重发整个未确认窗口。仅当 `core_app_remote_input_done`（包括既有 fire ACK 完成条件）为真时，level-users 客户端进入完成排空：

- 停止产生新移动输入，不因排空增加 `move_window_full`；继续按原 CSNP 节奏重发剩余窗口，窗口为空后不发送空批次。
- 正常退出与既有 EOF-to-OK 转换都要求 `move_last_tick == move_acked_tick`、wire pending 为 0、predictor pending 为 0。非零输入场景不能以 NULL predictor 通过；真正零输入场景可以。
- 等待复用既有 quit `io_timeout_ms`。超时保持 `BREAK_RUNTIME_TIMEOUT`，未完成排空的提前 EOF 仍是错误。其它 scenario 的完成/EOF 分支不变。

`predict_idle_steps` 只在精确 reconcile 成功后累计本次实际插入的服务端重复步；`predict_timing_resyncs` 只计上述权威时序回退。`predict_inputs` 仍只对应真实输入，`predict_deferred` 为 trace 兼容保留但新路径不再增加。`predict_corrections/replayed` 直接来自实际 reconcile 报告；`predict_aligned` 系列仍使用无 idle 的步差公式。`predict_converged` 只在普通成功 reconcile 后、predictor pending 为 0 且预测状态与接受的 76 字节状态完全一致时增加，不在 reset 建立权威状态时伪造一次收敛。

BRPI/BRPS 字节、消息 id、registry、八输入窗口、resend 和 post-snapshot wire acknowledgement/drop 顺序未改；Snowflake 源码及 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 未改。

### 14.4 初步实现、任务评审与阶段实测

实现为 Task 1 `4b0a0cd0be72d9356d51d48f3c381158237b8d9a`、真实插入回绕修正 `f7b4ee1bd17c7246137bb142cbe797ea742c0f92`，Task 2 `5e7b6bd607e7130493e6a9ff75da823bee713517`、NULL guard/元数据回滚修正 `973efe690fec4d03a421753314ca260be21e4a0b`。Task 1 的 controller-approved 初版环 fixture 先在 tick 10/state 9 验证正确确认边界，随后按 `agent-896` 意见改成插入本身就跨物理槽 2、3、0 的 fixture；`agent-897` scoped 复审通过。`agent-899` 接受 Task 2 并指出插入 helper 的 NULL 解引用顺序，`agent-900` 确认 guard 和失败回滚/重试补钉均已 ADDRESSED。Controller 独立复验 Task 1 **19/19**，最终 focused selection **6/6 PASS（8.18 秒）**。

Task 1 的 count 不发布、scratch 提前发布和重复输入写错槽变异均实际 RED，精确恢复后 **19/19**。Task 2 在旧算法取得 strengthened regex RED 和 counters-only 行为 RED；跳过 idle 插入的变异得到 `corrections=14 replayed=27 converged=152 aligned_mispredicted=7 idle=270 timing_resyncs=21` 并 RED。把 idle 上下文从 `P+1` 改成 `T+1` 在单 BRCC 网络场景会假绿，因此现有 loopback 在启动生产双进程前先运行 `CORE_APP_REMOTE_TESTING` 自测；该自测对此变异必然失败，并另覆盖 NULL 参数、完整元数据回滚与成功重试。`nm` 只在 test driver 找到 `core_app_remote_prediction_context_self_test`，生产 `core_app` 无此符号。

实测值按运行分别记录，不把 idle 数当成固定常量：

- drain 后首个完整 focused **6/6 PASS（8.22 秒）**：`last=acked=33 reconciles=540 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 idle=507 timing_resyncs=0`；额外 **5/5 PASS（4.01 秒）** 的第五次为 `reconciles=542 idle=509`，其余关键零/一计数相同。
- 最终恢复后的 focused **6/6 PASS（8.09 秒）**：`last=acked=33 reconciles=599 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 aligned_mispredicted=0 idle=566 timing_resyncs=0`。
- Snowflake ASan+UBSan direct suites为 prediction **19/19**、transport **175/175**、runtime **149/149**、remote input **27/27**、session **10/10**，无 sanitizer/leak 诊断。最终自测/loopback 也为 PASS；一次最终 sanitizer trace 为 `last=acked=27 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=27 aligned_mispredicted=0 idle=781 timing_resyncs=0`。NULL/rollback follow-up 的普通 loopback **1/1（0.79 秒）**、sanitizer loopback **1/1（0.86 秒）**，均无 sanitizer/leak 诊断。

这些证据关闭的是现有生产 Linux loopback 中已确认历史的 idle-step 缺口，不表示 target-step scheduling、任意延迟/丢拍下零校正、预测渲染、通用多人、动态 Cry、跨机、原生平台或全进程 Lua/core_app TSan 已交付。此处记录的时点仍是 Task 3 whole-slice 评审和完整门禁之前；最新结果见下两节。可选 reset-filter/drain 故障 fixture 与预存 vendored-Lua `tmpnam` 警告保留在台账。

### 14.5 Whole-slice 的两项 Important 生产修复（当前实现）

Whole-slice reviewer `agent-903` 找到两个 Important：one-new-input 精确分支可能确认错误的 pending 输入，以及通用插入可能覆盖 aliased source。两项生产修复同属 `e593bee5fccd251645bfe4e0d7481a82bae91c72`，scoped reviewer `agent-905` 确认两项均 ADDRESSED 且无新破坏。

- **entry-zero 身份**：确定性回归让真实输入 `T` 的预测暂时失败、让 `T+1` 随后在 `Q+1`/对应新上下文成功。旧代码对 `T` 的 BRPS 错给 `reconciles=1 corrections=1 converged=1 timing_resyncs=0`，没有 reset replay/pending；新回归首先复现该 RED。当前 predicate 要求 entry 0 的 `Q+1`、绝对元数据/context `T+1` 和 pre-ack 字节全部匹配，否则权威 reset 到 `(T,S)`，仅回放 `T+1`，只计一次 timing resync，不给 exact/correction/convergence credit。原有合法 `(8,2)/(9,3)`、NULL/rollback/retry 用例全部保留。
- **alias source**：19-case ring fixture 现从 `break_prediction_pending_input` 取得 pending 8 的 borrowed 指针并插入。旧实现先让 callback 以 8 计算状态，却在环移动后把重复项写成 4，tick-9 `memcmp` 得 **18/19 RED**。当前有界保存使 bytes 8/4/8、移位状态、future-16 后 state 39 以及 tick-11/state-23 reconcile 全部一致；移除保存或恢复使用原指针会重新触发该 RED。预测可执行体仍为 19 cases，未增加 CTest registration。

修复后的普通 focused **6/6 PASS（8.13 秒）**，真实 loopback 为 `last=acked=33 reconciles=586 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 aligned_mispredicted=0 idle=553 timing_resyncs=0`。Snowflake ASan+UBSan focused **6/6 PASS（11.18 秒）**，含真实 loopback 和确定性自测、无 sanitizer/leak 诊断；其计数为 `last=acked=33 reconciles=780 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 aligned_mispredicted=0 idle=747 timing_resyncs=0`。这些是最新独立观测，不能覆盖前文不同的调度计数。

另一次把 ordinary/sanitizer selections 并发启动的非标准运行中，ordinary 为 6/6，sanitizer 为 5/6：真实 loopback 仅产生/确认 25 个输入，`client_x=1.58000028` 未满足既有 `client_x>5`，但 corrections=0、converged=1、failures=0、timing_resyncs=0。相同 loopback 随即孤立通过 **1/1（0.85 秒）**，顺序 sanitizer selection 随后取得上述 6/6。该 timing-sensitive test observation 保留，不宣称所有网络时序敏感性已消失。

### 14.6 完整代码 HEAD 门禁与独立的测试测量修正

Controller 在 `e593bee5` 的首次完整门禁没有直接全绿：**684 registered = 679 PASS + 4 configuration SKIP + 1 FAIL（226.60 秒）**，失败为 `test_core_app_network_remote_turn_move`。该失败孤立可复现，`moved_z>3`，尽管轨迹仍约 8:1 x/z。受控 drain-bypass 与正常实现都失败且都保持约 8:1，说明 drain 不是唯一原因，旧的“连接到末尾最后一个 rotated sample”测量把可变连接时长混入方向阈值。

当时的 bounded-window 测试专用修正 `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` 要求至少 255 个 rotated samples，并固定比较 indices 0/254；原 `moved_x>5`、`moved_z<3`、全部 rotated/no-unrotated wire 断言及生产/场景均不变。该 255-window 是历史阶段，当前 ratio 合同见第 17 节。`agent-906` 确认 ADDRESSED 且无新破坏。普通 turn/level **2/2 PASS（1.61 秒）**、turn repeat **20/20 PASS（15.62 秒）**、Snowflake ASan+UBSan turn/level **2/2 PASS（2.02 秒，无诊断）**。有界端点为 `x=0.984343588 -> 22.4075928`、`z=0.0105429534 -> 2.6884501`，与原 255-frame 代表意图一致。该修正属于 test measurement，不是第三项生产预测修复。

Controller 随后在 clean committed code HEAD `6ea4ebe` 完整重建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（235.65 秒）**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。`test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（48.41 秒）**，`git diff --check` 和 `git status --short` 干净。由此完成 Task 3 Step 2（含 scoped re-reviews）和 Step 3（code HEAD 完整门禁）；最终 documentation HEAD 的 Step 4 复验和 Step 5 push/remote identity 仍待执行，尚无远端交付。完整 CryENGINE parity、任意延迟正确性、动态 Cry、原生平台、跨机和 CI 均不由此宣称。


## 15. 生产 prediction presentation mirror 与只读 API（2026-12-17，当前行为）

本节追加当前表现合同，不改写第 13–14 节的校正、失败、重复插入和完成排空历史。实现为 `6875776f6ae39f54785479fac05936660dd4e6e0`；独立任务评审后的两项 Important 修复为 `2c7bf93a6f0c103bcd53d1d8ff2fe88a029582e8`，评审记录提交为 `10f7a7cd3d9d9f8861dc738cd9c2b04e7c633f68`。

### 15.1 独立所有权、getter 与身份回退

`CoreAppRemoteClient` 在权威 `presentation_world` 之外独立拥有 `prediction_world`、完整解码的 `CoreAppCharacterPredictionState` 和其有效标志。所有 level schemas 注册后才深拷贝权威 World 建立镜像；初始化失败和客户端销毁分别释放两个 World。predictor teardown 和 level 变化使保存的预测失效。

公共 API 为：

```c
const World *core_app_remote_prediction_world(const CoreAppRemoteClient *client);
```

它返回 client 所有的只读借用指针。只有 predictor 存在、保存状态有效、prediction mirror 存在，并且 `remote_own_slot` 能通过 AUTH key 身份解析到**唯一**本地槽时，才返回 `prediction_world`；任一条件不满足都返回权威 `presentation_world`，NULL client 返回 NULL。`core_app_remote_world` 始终返回权威 mirror，现有调用方不被改道。

projection 也只通过 `remote_own_slot` 选择本地实体。缺失或重复 AUTH 身份是有界 no-op：getter 回退到权威 World，不选择或写入另一个实体，也不会继续暴露旧 prediction mirror。恢复唯一身份后，下一次成功 projection 重新启用 prediction getter；单独残留旧预测字节不构成恢复资格。无效保存状态或 predictor 缺失同样回退。

### 15.2 本地投影、权威提交和失败顺序

- 只把保存的 `predicted.character.position` 写入本地实体的组件 **13/14/15**。组件 16、AUTH 身份、session、schemas、所有其它组件及其它实体保持权威值。
- `network_client_prediction_present` 的 `authoritative=` 三元组始终只读自 `presentation_world`。持久 `CoreAppRemotePredictionObservation` 保存 `(entity,predicted,authoritative,valid)`，跨 mirror replacement 保留，并在 level 初始化/rebaseline 和 predictor teardown/reset 时清零。每次实际 tuple 变化都更新 observation，包括 predicted == authoritative；只有 tuple 变化且 predicted != authoritative 才发 trace。相等状态因此不发射，但会更新观察值，使之后重新分叉仍能发射。旧 mirror 位置只决定是否要写组件，不再决定 trace；它也不能冒充权威值。
- 每次权威 `world_replace_contents(presentation_world, staging)` 成功后，先从已提交的权威 World 深拷贝临时 mirror，再原子替换 `prediction_world`，最后才重应用保存的预测。其它实体和组件先刷新到权威值，本地 13/14/15 再保持预测。
- 临时 clone 失败返回 `BREAK_RUNTIME_OOM`，mirror replace 失败返回 `BREAK_RUNTIME_FAILED`，临时对象均销毁；本地位置存储或 trace 失败也返回 FAILED 并由预测输入、快照、提交和 drain 调用链传播。refresh 结果使用独立 `refresh_result`：失败时复制到 commit block 的 `result` 并跳到 `committed`，成功时保留原有 FAILED sentinel 直到 `network_client_world` trace 成功。后续只读 trace 失败必须在 controls 前返回，不能因 refresh success 覆盖 sentinel 而发送 ACK。已经成功的权威提交保持有效，但 remote step 失败，不把未刷新的 mirror 当作成功结果。
- `remote_send_view` 仍 clone `presentation_world`，权威 snapshot id/tick/schema hash/entity count、BRPI/BRPS/BRWD/BRCC、registry、Snowflake/pin 和 outbound 行为不因 prediction mirror 改变。

### 15.3 test-only、focused、真实 loopback 与 sanitizer 证据

确定性 `core_app_remote_prediction_view_self_test` 只在 `CORE_APP_REMOTE_TESTING` 编译，使用真实 World/schema/snapshot/predictor/projection/refresh helper。它覆盖预测前权威回退、精确本地 `7/8/9`、组件 16 和其它实体不变、完整保存状态、权威 snapshot id/tick/hash/entity count 不变、提交后预测重应用、缺失/重复身份的 distinct-state 回退与恢复、无效状态及 predictor teardown 回退。评审补强的 trace fixture 连续投影 `17/18/19`、`27/28/29`，要求恰好两条记录且二者均为 `authoritative=1,2,3`，再次投影第二个状态不产生第三条。后续 refresh fixture 先要求两个相同权威 refresh 只发第一条，再让 authoritative-only 变为 `110/111/112` 发第二条，predicted==authoritative 时不发，最后回到 `7/8/9` 与 `110/111/112` 发第三条；总计三条，第二/三条文本相同是因为中间发生了未发射的 equality transition。生产 `core_app` 无该 self-test 符号，test driver 恰有一个对应 `T` 符号；未新增 CTest registration。

`agent-908` 找到的两项 Important 是旧实现从 prediction mirror 读取 `authoritative=`，以及缺失/重复身份仍让 getter 暴露旧预测；分别先以 `successive_projection_trace` 和 `missing_identity_fallback` RED 复现，再由 `2c7bf93a` 修复。`agent-909` scoped 复审确认两项 ADDRESSED、无新 Critical/Important。Controller 也独立运行两个 self-tests 和生产 turn/level **2/2**。

修复后的普通证据为：两个 direct self-tests exit 0；生产 turn/level **2/2 PASS**；相关 prediction/remote-input/transport/runtime/session **5/5 PASS**；额外 `--repeat until-fail:5` level-user **5/5 PASS**。一次中间 turn run 仅有 **246/255** rotated forward samples，未过既有时序敏感阈值；turn-only、紧接着的 pair 和最终 pair 均通过，未修改 turn 代码或阈值，这不表示网络时序敏感性已经消失。

修正后的普通生产服务端/生产客户端 Linux loopback 最后一条六坐标记录为：

```text
COREAPPTRACE version=1 event=network_client_prediction_present entity=3 predicted=23.935257,-23.7678242,0 authoritative=23.000267,-18.4511547,0
```

该次运行有 620 条 present records，`present_x=predict_x=23.935257`，`last=acked=33`，`applied=acks=5`，616 reconciles、617 matched contexts、583 idle steps，`converged=1`，corrections/failures/aligned mispredictions/timing resyncs 均为 0。idle/present/reconcile 数是该调度的观测，不是 canonical 常量。

Snowflake ASan+UBSan 以 leak detection 和 UBSan halt-on-error 运行：两个 self-tests exit 0，直接套件为 prediction **19/19**、remote input **27/27**、transport **175/175**、runtime **149/149**、session **10/10**，合计 **380/380**；真实 turn/level **2/2 PASS**，无 sanitizer/leak 诊断。最终 sanitizer level 观测为 `strafes=305`、`applied=acked=33`、723 matched contexts、722 reconciles、726 present records、`present_x=predict_x=26.8252258`、一次 exact convergence，corrections/failures/timing resyncs 为 0。

两项原始变异在修复轮再次判红：把 projection 写入 `presentation_world` 触发 `authoritative_snapshot_invariance failed`；跳过提交后的预测重应用触发 `refresh_local_prediction failed`。两者都精确恢复并重跑普通/sanitizer GREEN。

### 15.4 与未来渲染的边界及待办

当前 `--connect` 仍只 create/run/destroy remote client 并写 trace，**没有 renderer 或 render loop**。本项交付的是可供后续表现消费者读取的 World/API 和真实投影证据，不是 GPU、窗口、截图或 rendered-remote 验收。本段保留 Task 2 Step 1 时点的边界；whole-slice 评审与 code-HEAD 门禁见第 16 节，最终 documentation-HEAD 完整复验和远端交付仍待后续 Step 4–5。既有可选 failure-injection、reset-filter/drain 故障 fixture 和 vendored-Lua `tmpnam` 警告继续保留为 deferred/pre-existing 项；不增加通用多人、动态 Cry、原生平台、跨机或全进程 Lua/core_app TSan 结论。


## 16. Whole-slice 评审修复与 code-HEAD 验收（2026-12-18，当前）

### 16.1 Pair-change/equality trace 修复

Whole-slice reviewer `agent-912` 发现仅以 mirror delta 判 trace 会在相同 refresh 后重复发射，也会发射 predicted==authoritative 的相等对。`a43bd93b915e063b10653f93b75d54c8684e1f07` 引入持久 observation tuple；`agent-913` scoped 复审确认 ADDRESSED、无新破坏。上述三条 refresh fixture 先以 `refresh_tuple_trace failed` RED，修复后通过，覆盖 identical-refresh suppression、authoritative-only change、equality suppression 和 re-divergence。

真实 level-user loopback 现在要求至少一个真实差异记录，并验证每条完整 predicted/authoritative triple 均不同；**不再要求 last emitted x == final `predict_x`**。最终收敛为相等时不发射，因此最后一条 emitted x 可以属于较早状态；final stats 的 predicted/authoritative 位置、exact convergence、transport、ack、snapshot、collision、correction/failure/resync 和 position 断言仍全部保留。五次额外运行分别观测 650、685、614、529、621 条 records，所有 triples 均不同；最终 sanitizer level 观测 811 条全差异 records，`applied=acked=33`，一次 exact convergence，无 sanitizer/leak 诊断。早期运行中的 `present_x=predict_x` 仅保留为观测，不是当前合同。

### 16.2 ACK 生产回归与独立修复

GDB 随后证明初始 presentation 实现引入真实 ACK 回归：`result = remote_prediction_refresh(client)` 把 commit block 的 FAILED sentinel 覆盖成 OK，使只读 `network_client_world` trace 失败后仍进入 controls 并发送 WORLD_CONTROL ACK。这不是 peer timing，也不是 prediction refresh 自己发 ACK。

`320e6c212e9af7fc1f07e552137f030fc2ba4117` 使用独立 `refresh_result`，成功时保留 FAILED sentinel，失败时复制错误并在 controls 前返回；`agent-915` scoped 复审确认 ADDRESSED。修复前孤立 `remote_auth` 为 `first=8 second=8 applied=1 acks=1 errors=0` 并失败；修复后 **1/1 PASS（5.28 秒）**，实际为 `first=FAILED second=FAILED applied=1 acks=0 errors=0`（数值报告 `first=8 second=8`）。mirror 所有权、正常提交顺序、网络格式和 ACK=0 负例合同不变。

### 16.3 独立的 test-only projectile fixture 稳定化

两次 full-suite `test_core_app_network_remote_projectile_production` 失败均为 `projectile_blocked=1`、缺少 RETIRE，原 forward-only scenario 在 tick 208 让 shooter 位于 `z=17.680027, y=-0.955323935` 且仍下落，延迟 launch 因而离开战斗区域。受控 A/B 使用现有 `core_app_remote_fire_view_server.scenario` 和未修改的生产 CMake script，得到 ordered spawn 1、SHOT 2、DAMAGE 3/health=93、RETIRE 4，`projectile_blocked=0`，并通过 single-retire 与 normal-close 断言。

Test-only `fd244292e3351ed04729e9dce5189dda1838bda1` 只把该既有 scenario 传给 `test_core_app_network_remote_projectile_production`，保留 header/seed/level/fixed-dt、最初 25 个 W-held input states 以及全部生产断言。reload/inflight/lethal registrations、共享 scenario、生产 C/C++ 和协议未改；`agent-916` 确认这是合理的 fixture stabilization，不是生产 projectile 修复。production+siblings **4/4 PASS**，changed test **20/20 PASS（5.33 秒）**，Snowflake ASan+UBSan changed test **1/1 PASS（0.75 秒，无诊断）**。

### 16.4 完整代码 HEAD 门禁与剩余步骤

此前 Controller 在 clean committed code HEAD `fd244292e3351ed04729e9dce5189dda1838bda1` 完整构建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（234.70 秒）**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。`test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（49.35 秒）**，`git diff --check` 与 `git status --short` 干净。Task 2 Step 2（whole-slice/scoped reviews）和 Step 3（code-HEAD 完整验证）因此完成。

另一次中间 full run 的 `test_core_app_network_remote_input_fire_sequence` 曾缺少 damage event，孤立 rerun 通过；与此前 **246/255** turn-sample observation 一并保留，不宣称所有网络时序敏感性消失。可选 clone/replace/trace failure-injection、reset-filter/drain hardening 和预存 vendored-Lua `tmpnam` 警告继续 deferred/pre-existing。

本段是 `fd244292` 阶段的 code-HEAD 验收记录；最新 turn measurement 与 `4757c8a4` 完整门禁见第 17 节。**Step 4 最终 documentation-HEAD 完整门禁和 Step 5 push/remote identity 尚未执行**。没有 renderer/GPU、完整 CryENGINE parity、任意延迟、动态 Cry、原生平台、跨机或 CI 结论。


## 17. Turn direction ratio 测量与最新 code-HEAD 门禁（2026-12-18，当前）

### 17.1 从 bounded-window 到 full-trajectory ratio

前述 `6ea4ebe` 的至少 255 samples、indices 0/254 是保留的 bounded-window 历史，不再作为当前方向合同。最终 documentation-HEAD full gate 曾失败于 `only 144 rotated forward frames; need 255`，但实际轨迹为 x `0.984343588 -> 13.0454912`、z `0.0105429534 -> 1.51818609`，约 8:1：`moved_x=12.061147612 > 5`，`abs(moved_z)=1.5076431366`，且 `2 * abs(moved_z)=3.0152862732 < moved_x`。失败证明固定 255-window 自身仍受连接时长影响，不是有效 direction oracle。

Test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 将当前合同改为：

- 至少 **8** 个 rotated samples；
- 比较 first/last 的完整轨迹，`moved_x > 5`；
- 直接 x-dominance：**`2 * abs(moved_z) < moved_x`**；
- 保留全部 rotated `(ax=8,ay=1)` wire 断言和 no-unrotated `(ax=0,ay=8)` 拒绝。

这是一项测量修正，不是生产改动，也没有削弱方向要求；ratio 直接表达 mostly-+x，而不再把连接持续时间当作方向。`agent-917` 确认 ADDRESSED、无新破坏。普通 turn/level **2/2 PASS（0.58/0.62 秒）**、turn **20/20 PASS（12.92 秒）**、Snowflake ASan+UBSan turn/level **2/2 PASS（0.94/0.79 秒，无诊断）**。示例状态输出为 296 samples、`moved_x=25`、`moved_z=3`、`6<25`。

### 17.2 最新完整代码 HEAD 验证

Controller 随后在 clean committed HEAD `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` 完整构建并运行未过滤 CTest：**684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL（227.91 秒）**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。`test_core_app_contract_compat`、`test_core_app_naming_contract`、`test_source_encoding` **3/3 PASS（48.18 秒）**；`git diff --check` 和 `git status --short` 干净。Task 2 Step 3 在该最新 code HEAD 完成。

第 14–16 节的 prediction mirror、tuple trace、`refresh_result`、stable projectile fixture 及此前 gate 证据均保留。中间 fire-sequence 缺 damage、246/255 turn sample 和其它时序观察不删除，不宣称所有网络时序敏感性消失。可选 failure-injection/reset-drain hardening 与预存 tmpnam 警告继续 deferred/pre-existing。

Step 4 最终 documentation-HEAD 完整门禁与 Step 5 push/remote identity 仍 PENDING；当前 `--connect` 无 renderer/render loop，无 GPU、CI、动态 Cry、原生平台、跨机或完整 CryENGINE parity 结论。

## 18. 逻辑 tick 不得回绕（2026-12-24）

`apply_input` 与 `insert_steps` 在调用任何 step 回调或提交状态前检查完整目标 tick 范围。`UINT64_MAX` 本身是合法 tick，再下一步或插入后超过它则返回 `BREAK_PREDICTION_INVALID`，不得执行 tick 0 回调；insert 的回调、pending 环、状态、count 和统计全部保持原值。该约束与物理环形槽回绕无关，后者仍合法。`test_break_prediction` **21/21**，覆盖最后合法 tick、apply 回绕拒绝和 insert 原子性。
