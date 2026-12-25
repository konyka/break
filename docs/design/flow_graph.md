# Flow Graph 运行时、序列化与编辑设计

日期：2026-11-02
子项目：P2（`cry-wave1-flow-ai`）

## 1. 目标与边界

交付一个真正可执行的 C11 Flow Graph，而不是重命名 `rule_engine`。图包含有界稳定节点 id、显式端口、事件、数学/比较、实体动作、延迟、顺序/条件分支、环检测、每帧节点预算和确定性事件队列。版本化二进制序列化拒绝损坏的长度、引用、类型和范围。编辑器使用现有 myui 列表与输入控件编辑节点、连接和属性，所有修改进入 `BreakEditorDoc` 已有的 undo/redo 命令栈。

不实现通用脚本语言、不引入新 UI 框架、不把 Flow Graph 链入 `engine`、`engine_demo` 或 `dxx_break`。本设计采用整数 tick 延迟，不用墙钟时间；LogicThread 独占运行时可变状态和实体动作。

## 2. 方案取舍

### 采用：独立图资产 + 有界运行时 + 原子实体动作批次

`break_flow` 分为图资产与运行时。资产只保存节点、连接和稳定 id；运行时借用资产和 `BreakKernel`，创建时预分配事件队列、动作批次及快照。实体动作先暂存，在 tick 末尾由 `break_kernel` 一次校验并提交。这样图求值失败或动作失败不会留下半个 tick 的世界修改。

### 备选：节点回调直接修改 World

优点是节点种类容易扩展，缺点是任意回调无法在失败时回滚，并会把 `World` 指针泄漏到图资产/编辑器边界，故不采用。

### 备选：把规则引擎扩展成 Flow Graph

可复用部分匹配代码，但规则匹配的事实/规则语义与显式端口、执行流、延迟事件不同，容易形成同名异义模块，故不采用。

## 3. 图数据模型

硬上限为 256 个节点、1024 条连接；创建时可选择更小容量，零值使用默认值。节点和连接数组在创建时分配，运行 tick 不分配内存。

节点 id 与连接 id 从 1 单调分配，删除后不在该图生命周期内复用；序列化保存 next-id，加载及 undo/redo 后仍保持身份稳定。公开读取按 id 升序，迭代顺序不依赖哈希或指针。

节点类型：

- `EVENT`：由数值 event key 触发，输出执行端口和事件数值端口；同一图中 event key 唯一。
- `MATH_ADD/SUBTRACT/MULTIPLY/DIVIDE`：两个数值输入、一个数值输出；未连接输入使用节点属性默认值。除零及非有限结果报错。
- `COMPARE_LESS/EQUAL/GREATER`：两个数值输入，输出 0 或 1。
- `ENTITY_SET_POSITION`：目标为带 generation 的 `Entity`，XYZ 可连接数值输入，未连接时使用节点属性。
- `ENTITY_ADD_ITEM`：目标 `Entity` 与 item id 为属性，数量可连接数值输入；数量必须为有限正整数且在物品范围内。
- `DELAY`：保存 1..65535 tick 的延迟，到期后继续执行并保留事件上下文。
- `SEQUENCE`：两个显式执行输出，按 Then0、Then1 顺序入队。
- `BRANCH`：按数值条件是否非零选择 True/False 执行输出。
- `CAMERA_VIEW_SHAKE`：非 Ex 相机震屏，宿主、本地实体与失败回滚见第 11 节。
- `CAMERA_VIEW_SHAKE_EX`：Ex 相机震屏，Trigger/Frequency/Stop 三个输入端口与 v3 字段见第 12 节。

每个连接显式记录 `{id, kind, source_node, source_port, target_node, target_port}`。`kind` 为 EXEC 或 VALUE，端口模式由节点类型和端口号决定；创建连接时同时验证两端方向、类型、节点存在性和范围。每个 VALUE 输入最多一条入边，每个 EXEC 输出最多一条出边；VALUE 输出可扇出。

添加连接后对所有 EXEC/VALUE 边做三色 DFS；若出现环，新增连接回滚，图及 next-id 不变。节点属性更新若改变类型，先验证所有既有连接仍满足端口模式，失败时保留旧节点。删除节点级联删除其连接，作为一个图修订。

## 4. 运行时与确定性

`BreakFlowRuntime` 记录创建线程为 owner；非 owner 的 post/tick/reset 返回 `REJECTED`。图资产带 revision，图被编辑后旧运行时拒绝 tick，必须 `reset` 清除队列并重新绑定 revision，避免延迟项指向已删除或改义节点。

外部 `post(event_key, entity, value)` 只负责有界入队。队列项含目标节点、到期 tick、单调 sequence、事件上下文和 delay-resume 标记。每轮选择 `(due_tick, sequence)` 最小项，不依赖数组交换顺序。事件 key 不存在、队列满、容量超界均明确报错且不静默截断。

每次 `tick` 处理当前到期项，随后 tick 计数加一。节点执行和纯数值节点求值都消耗同一个每帧预算；预算耗尽返回 `TIMEOUT`，当前尚未完成的节点及其新入队项/暂存动作不提交，已完成前缀保留到下一帧继续。若某队列项是本帧第一个处理项（独占整份预算）仍耗尽预算，说明单个节点的执行与求值代价超过 `node_budget`；代价只取决于图结构，重试永远无法完成，因此该项连同其新入队项/暂存动作被丢弃，`tick` 返回 `OVERLOAD`，其后的队列项下一帧照常处理，不会被永久阻塞。正常耗尽到期队列返回 `OK`。

事件、顺序分支及延迟 continuation 共用此队列，因此相同图、输入调用顺序和预算产生相同动作与顺序。延迟至少跨一个 tick，不允许零延迟形成即时递归。

## 5. 失败原子与实体动作

运行时在 tick 起点备份固定队列、sequence 和 tick。节点执行期间，实体动作只写入固定容量动作批次。发生无效数值、引用失效、队列溢出或实体提交失败时，恢复 tick 起点运行时状态；由于实体动作尚未提交，World 保持不变。

`break_kernel_entity_actions_apply` 接收有界 `SET_POSITION` / `INVENTORY_ADD` 批次。它先验证 owner、所有 generation 句柄、位置组件、有限坐标、物品定义、正整数数量及同 actor/item 的聚合堆叠上限，再一次写入。任一动作失败则整批不修改。该入口也可被其他 LogicThread 消费者直接调用，并有独立测试。

预算耗尽不是执行失败：已完成动作前缀在帧尾提交，未完成节点仍留在队列；唯一例外是第 4 节中独占整份预算仍超限的项，它被丢弃并返回 `OVERLOAD`（本帧没有已完成前缀，也不回滚其他状态）。动作提交只在节点处理结束或预算停止时发生一次。

## 6. 版本化安全序列化

格式为小端、显式逐字段编码的 `BREAKFG`，当前写盘版本为 v3，v1/v2 保持兼容读取（见第 11、12 节），不把 C 结构体内存直接写盘。固定头包含版本、头长、总长度、节点/连接容量与数量、next-node-id、next-link-id；节点记录包含显式 id、类型、名称长度与字节、event key、Entity index/generation、item id、delay 和 IEEE-754 属性位；连接记录包含全部显式端口字段。

解析先验证最小/精确总长度、乘法溢出和硬上限，再逐记录验证名称可打印且 NUL 规则明确、枚举/有限浮点/delay/item/entity 范围、id 严格递增、next-id 大于所有使用 id，以及连接端口和引用。最后再次执行全图验证与环检测。未知版本、截断、尾随字节、重复/越界 id、悬空引用、非法端口和环均失败；输出图只在完整成功后返回，调用方原图不受影响。序列化提供所需长度查询和容量不足无修改错误。

## 7. 编辑器与 myui

`BreakEditorDoc` 持有一份默认容量的 Flow Graph 资产。新增 `editor_flow.h/.c` 提供节点增删改、连接/断开 API。每个操作先在克隆图上执行并重新验证，再生成一个包含修改前后版本化图字节的命令；apply/revert 通过完整校验的反序列化构造新图，成功后一次交换指针，失败保持原图和命令游标不变。该快照命令只用于图编辑，既有实体命令机制不变；它保证删除/恢复、next-id 和复杂连接完全一致。图指针为借用指针，undo/redo/reset 后需重新获取。

myui 新增底部 `Flow` 标签页，采用有界节点列表而非另造画布：

- 节点行显示稳定 id、类型和名称；点击选择。
- Add Event / Add Sequence / Delete 按钮修改图。
- 名称与常用属性通过 `my_edit` 的 activate 提交；非法输入不产生命令。
- source node/port、target node/port 与 EXEC/VALUE 选择通过有界数值输入建立连接；按连接 id 断开。
- 列表和状态随命令栈 revision 与图实例身份刷新，new/reset 替换图时不留旧行；Ctrl+Z/Y 继续走现有全局 undo/redo。
- Flow 是底部 tab index 2，设置解析与序列化持久化该页；连接草稿只在 Connect/Disconnect 时提交命令。

headless dummy-PAL 测试直接对真实 widget emitter 发送 click/activate，验证 UI → 图修改 → undo → redo，而不是只测试面板辅助函数。

## 8. 测试与变异证据

先写目标行为测试并记录真实 RED，再实现 GREEN：

1. 图 id/容量/端口/环检测及失败原子。
2. 数学、比较、事件值、顺序与条件分支、真实位置/背包动作。
3. 延迟、确定性队列、预算跨帧继续、revision/owner 防护。
4. 动作批次中途失败时 World 与队列不变。
5. 序列化往返及版本、截断、尾随、长度、名称、引用、范围、环等损坏输入。
6. 编辑器命令增删改/连接 undo/redo 和真实 myui emitter 路径。

关键变异至少覆盖：关闭环检测必须使环测试变红；忽略每帧预算必须使预算测试变红；放宽序列化引用/范围检查必须使对应损坏输入测试变红；实体批次缺少预校验必须使原子性测试变红。每个变异完成后立即恢复生产源码并重跑正常测试。

focused normal、ASan+UBSan、TSan 均使用 `-j3` 构建并运行 Flow/Application/Editor 测试；TSan 另跑跨线程拒绝探针。最终运行相关既有回归、`git diff --check`，并进行只读代码审查。未执行的真实 GPU 交互、人工视觉检查和跨平台设备验证不作为已完成证据。

2026-11-10 跨平台补充：MSVC `/W4 /WX` 不接受测试直接对 `position(&f)` 返回对象的数组成员做下标（C4223）。测试现通过 `position_x()` 内的命名 `Vec3` lvalue 读取 `e[0]`，保持 12 项运行时行为与全部数值断言不变；Flow 生产代码和公共 API 未改。Linux 上 MSVC 兼容 Clang AST 合同及 clang-cl 语法检查只作本地证据，native MSVC 仍由后续 CI 验证。

## 9. 生命周期与保存边界

Flow Graph 的二进制序列化是独立侧车格式；本轮不暗中改变 BSCN 格式。`BreakEditorDoc` 的 new/reset 会重置图，现有 scene load 不声称加载 Flow 侧车。编辑器 UI 提供图内编辑与 undo；磁盘读写由调用方使用公开序列化 API 完成。运行时 reset 会清空待处理事件，调用方必须在编辑资产后显式执行。

## 10. arm64 验证（2026-11-20）

arm64 lane 新增三个 `test_break_flow_*`（graph 8、serial 6、runtime 12 例）与 kernel 族八个可执行目标及其 target 契约，统一选择达到一百六十四项。改动前干净容器交叉基线与改动后原生 focused 均为 12/12。QEMU 下通过只说明 Flow 运行时与序列化在同一 arm64 构建内自洽，不证明跨架构逐位一致的侧车格式。

## 11. Camera:ViewShake 与序列化 v2（2026-12-15）

新增 `BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE`，复用 `movie_view_shake_node_activate(..., ex=false)` 的角度、位移、时长、频率与随机度语义。节点实体通过 `break_flow_runtime_set_view_shake_host` 给出的本地 `Entity` 按 index 和 generation 判定；`ENTITY_NULL` 保留直接配置 `MovieViewShakeNodeHost` 的兼容路径。视图系统是借用指针，core_app 在每个 flow tick 前同步本地角色、载具、跟随视图与活动视图。

包含该节点的图在 tick 起点保存视图系统快照。后续执行或实体动作提交硬失败时，事件、tick、动作与视图一起恢复；预算超时仍保留已完成前缀。`reset` 重新计算图中是否有 ViewShake，运行时创建后编辑图再走相同回滚路径。core_app 在所有关卡销毁入口清理全部视图的 shaking，普通替换与 checkpoint load 不继承旧关卡震屏。

`BREAKFG` 升到 v2：节点记录 104 字节，新增六个 IEEE-754 属性位于 76..99 字节，保留字位于 100..103 字节；v1 的 80 字节记录仍按原保留字 76..79 读取，新增属性默认为零。链接偏移按版本节点尺寸计算。正式 `level.fg` 已由 baker 重新生成 v2，独立反序列化用例继续覆盖 v1。

测试先 RED 后 GREEN：runtime 18/18（参数映射、本地实体与错误 generation、输出入队失败和实体提交失败的完整视图回滚、运行时创建后加节点再 reset）；serial 8/8（v2 golden、往返与 v1 读取）；core_app 123/123（AreaEnter 前后真实相机轨迹、触发后衰减、save/load 清除旧 shake）；assets 24/24（正式资产与新 baker 逐字节一致）。角度映射、v2 randomness 读取和宿主视图变异均判红。普通及 ASan+UBSan focused 回归覆盖 flow/movie/core_app/editor。

## 12. Camera:ViewShakeEx 与序列化 v3（2026-12-15）

新增 `BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX`，复用 `movie_view_shake_node_activate(..., ex=true)`。输入端口照参考：Trigger 为 `BREAK_FLOW_EXEC_IN`（0），Frequency 为 5，Stop 为 6；执行输出仍为 `BREAK_FLOW_ACTION_EXEC_OUT`。`BreakFlowEvent` 新增 `target_port`，`fire` 传递连接的目标端口，delay 恢复时保留原端口，post 事件使用 EXEC_IN；节点按端口只置位 trigger、frequency、stop 之一，因此只改频率（`bUpdateOnly`）与 `StopShake(24)` 都能从图中到达。参数字段：`a..f` 角度与位移，`g` 持续，`h` 频率，`i` 随机度，`j..n` 为 distance、RangeMin、RangeMax、淡入、淡出；`view_shake_flags` bit0-1 为 Restrict（3 非法），bit2 为当前视图，bit3 为 ground-only，其余位非法；`view_shake_preset` 为 i32。包含 Ex 节点的图同样走第 11 节的视图快照回滚。

`BREAKFG` 升到 v3：节点记录 132 字节，100..119 为 `j..n`，120 为 flags，124 为 preset，128..131 为保留字（非零拒绝）。preset 按补码可移植解码，覆盖 -1 与 INT32_MIN。v1（80 字节）与 v2（104 字节）由独立逐字节夹具覆盖读取与保留字拒绝。跨架构 golden 为 492 字节、FNV-1a `6fc17e0ff3e4358a`，已由独立 Python 解码核对；正式 `level.fg` 由 baker 重新生成为 v3。

测试先 RED 后 GREEN：runtime 22/22（三端口激活、Stop、Ex 回滚）；serial 9/9（v3 golden、往返、负 preset、保留字、v1/v2 夹具）；core_app 124/124。变异 Frequency→Trigger、Stop 失效、回滚谓词漏掉 Ex、core_app 级 Frequency no-op 与 Stop→Trigger 均判红。

## 13. Camera 值/向量输入激活（2026-12-16）

新增 `BREAK_FLOW_PORT_VECTOR`，EVENT 增加向量输出端口与 `break_flow_runtime_post_vector`。Camera 的 pos/dir 为 VECTOR，roll/active 与 CameraYPR 的 yaw/pitch/roll 为 VALUE；同一端口号的输入/输出方向由链接的源/目标角色区分，旧 EXEC/VALUE 规则不变。v3 节点布局不扩展，新类型与 kind 3 由旧 reader 拒绝，既有 golden 不变。

仅含 Camera 节点的图启用数据激活，旧图的拉取求值、事件数和预算不变。EVENT 按原始负载类型只发 scalar 或 vector；scalar 可经数学节点到 Camera，所有匹配 fan-out 链接按链接顺序入队，目标端口和负载完整保留。数学与 Camera 输入状态从节点字段初始化，激活只更新一个输入，其余沿用已存值。Camera 使用运行时宿主，按节点实体判定本地控制对象；输入状态和宿主在 tick 失败时一并回滚。

测试：graph 10/10、serial 9/9、runtime 28/28。覆盖 math→YPR、vector→Camera、非零端口、本地实体、提交失败回滚、scalar/vector fan-out 与负载类型隔离。六项有效运行时变异均判红；fan-out 丢弃和 scalar/vector 交叉零值由独立复审发现，补回归后修复。定期 Update 与 core_app 相机适配见后续步骤。

## 14. Camera Initialize 与定期 Update（2026-12-16）

运行时创建/reset 按节点字段初始化 regular 状态：Camera 读 active，CameraYPR 永远启用。每 tick 以节点 id 升序调度 Update，输出当前系统相机：Camera 依次 pos、dir、roll，YPR 依次 yaw、pitch、roll；输出事件清除 Update 标志后才按值激活下游。Camera 只有在本地的 active 端口激活时才改变自身 regular 状态，位置/方向/roll 激活保持原值，非本地 active 不改变，节点之间不共享该状态。reset 重新计算，active 激活从下一 tick 的调度生效。

Update 与输入、Camera 宿主和 regular 状态共用 tick 快照。预算超时的已完成前缀仍提交；硬失败恢复完整快照。测试 runtime 36/36：每 tick 当前值、节点 id 顺序与预算前缀、active 下一 tick、向量 Update、非本地来源、位置激活保持启用、两节点状态隔离、reset 重算、非本地 active。六项调度/顺序/负载/active/向量/本地变异均判红；两轮独立复审发现的 regular 状态问题均补回归后修复。

## 15. core_app 系统相机适配（2026-12-16）

`core_app_movie_get/set_system_camera` 用参考矩阵/四元数转换连接活动视图与 `MovieCameraFlowCamera`；活动序列相机和 follow view 走同一路径，非活动视图不被修改。`break_flow_runtime_has_camera` 让无 Camera 的图保持旧路径，含 Camera 但没有视图系统时创建同样的空序列视图。

每 tick 先把活动系统相机同步给 runtime，再执行 flow，随后应用宿主结果。只有实际 SetViewCamera（`apply_count > 0`）才锁存 `camera_flow_active` 并启用持久覆盖；未激活或非本地节点不会冻结 follow camera。覆盖在链接实体每次更新视图后重新应用，图不再含 Camera 时清除。`event=camera_flow` 输出位置、方向、YPR 和 active，便于核对真实轨迹。

测试 runtime 129/129：有/无 `--movie` 的 YPR 三端口激活、roll 激活保持当前位置、非本地继续跟随且 active=0。初版每 tick 无条件覆盖导致跟随冻结，由真实 GPU 对照发现后补回归修复。Vulkan/OpenGL 的同 FOV 本地/非本地截图差异分别为 33774/31357 个通道字节。


## 16. targeted post 与按 Entity 取消（2026-12-23）

`break_flow_runtime_post_targeted(runtime, event_key, entity, value)` 复用普通 scalar post 的 owner、graph revision、事件查找、有限数值、容量与 sequence 规则，并要求有效非零 Entity。事件上下文新增目标覆盖标志，delay-resume 与后续执行保留该标志；当前只有 `ENTITY_ADD_ITEM` 在标志为真时使用事件 Entity，否则仍用节点 `desc.entity`。普通 `post`/`post_vector`、`ENTITY_SET_POSITION`、相机与震屏行为不变，未把目标覆盖扩展成通用节点语义。

`break_flow_runtime_discard_entity(runtime, entity, out_discarded)` 按 `(index, generation)` 删除该实体的全部待执行事件，稳定保留其它事件。返回 `OK` 时给出精确删除数，0 也是成功；不改变 `now_tick`、`next_sequence`、graph revision、输入、相机或震屏状态。非 owner、非法 Entity 和空输出指针明确失败，非空调用先把删除数置 0。取消只检查 owner 和参数，即使 graph revision 已变化也允许清理，避免旧 generation 的动作失败后永久回滚重试。

TDD 先分别因两个 API 缺失编译失败。最终实现 direct runtime **40/40**、Flow/serial/core_app 本地 Flow **3/3**；覆盖普通 post 默认目标、两个 targeted 实体、delay 到期、一次取消同实体两项、同 index 不同 generation、revision 后取消和非 owner 拒绝。忽略目标覆盖、普通 post 也覆盖、只取消一项、只比较 index、重置 sequence 的变异均判红，恢复后通过。生产 core_app 接线与边界见 `core_app_integration.md` 同日补充。

## 17. 定期更新背压与输入边界（2026-12-24）

定期 Camera Update 改为按节点 id 顺序惰性调度：队列满时暂缓尚未入队的节点，每释放一个槽位后继续；每个节点在同一 tick 至多保留一项 Update，跨 tick 的遗留项由扫描去重。这样普通事件和 continuation 不会再因 `已有事件数 + 定期节点数 > max_events` 而永久返回 OVERLOAD；序号耗尽等真实错误仍按原快照回滚。容量 1、定期节点数超过容量、默认容量 255/256 和 continuation 均有回归。

`break_flow_runtime_set_camera_host` 在修改宿主前拒绝 position/direction/ypr 的 NaN/Inf，并先复制参数以允许别名宿主内部值；定期 Update 和激活出口也检查有限性，直接改写可写宿主不能绕过约束。targeted post 额外要求 `entity.index < ECS_MAX_ENTITIES`，非法实体在入队前返回 INVALID，队列和 `next_sequence` 不变。惰性调度自身遇到序号耗尽时同样恢复视图、动作、队列、tick、序号和相机快照；新回归先在视图比较上判红，修复后重试只产生一次震屏。最终 runtime **51/51**，相关 Flow/movie CTest **7/7**；恢复批量 OVERLOAD、删除有限性检查或 targeted 上界的变异均判红。

## 18. Camera 极小非零方向（2026-12-25）

Camera 激活不再只凭单精度 `len2 > 0` 判断方向是否存在。任一分量非零而 `len2` 下溢为零时，与溢出一样使用 double 长度归一化；只有三个分量都精确为零才走保留旧相机的分支。直接节点与真实 `break_flow_runtime_post_vector` 都用 `(1e-30,0,0)` 验证归一化、YPR 和 `apply_count`，修复后 flow node **12/12**、runtime **52/52**；普通单精度路径及精确零方向语义不变。
