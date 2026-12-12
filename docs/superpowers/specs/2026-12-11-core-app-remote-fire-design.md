# 正式 core_app 远端输入与 BRCF 开火设计

日期：2026-12-11

状态：推荐设计已在对话中展示，连续继续指令确认进入书面规格。2026-12-12 已按计划完成 Tasks 1–5 的实现、定向变异、文档与 CI 注册（见第 11 节）；Task 6 的 fresh 全量/fuzz/sanitizer/no-tests/仓库合同已实测（见 11.5）；验证提交 `d20f6feb` 三项 HEAD 合同 3/3 并已首轮 fast-forward 推送（见 11.5），CI NOT RUN，最终状态提交的 fast-forward PENDING。本文件不是长期 CryENGINE parity 完成声明。

## 1. 基线、目标和范围

长期目标仍是逐项接近 **CryENGINE v3.1.2 Build 1742** 的可观察行为。本切片只关闭“正式 `core_app --connect` 没有从输入到 BRCF 的生产路径”这一缺口，不一次宣称完成整个长期目标。

设计基线为本地及 `origin/cryengine-behavior-parity` 的 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf`。沿用 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote` 的 detached linked worktree，不改其它 worktree，不合入 master。

Snowflake 直接使用 `/home/timeshift/opensource/snowflake` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。发送复用既有 SnowSocket/SnowPoller/SnowNetworkBuffer/SnowSsl 和 remote envelope 路径，不复制网络实现，不修改或清理 Snowflake 工作区。

交付范围：

- 共享的、无 World/权威运行时依赖的 ActionMap 绑定与输入求值；
- scenario 的鼠标左键和手柄按钮输入；
- 正式 remote 客户端在真实输入边沿上发送现有 canonical BRCF；
- 当前受控共享 User/Chaser 拓扑的一次真实生产客户端开火、服务端权威 SHOT/DAMAGE 和客户端只读接收；
- 文档、测试、独立评审、适用的 sanitizer/fuzz/全量门禁及验证后的普通 fast-forward。

不交付通用相机/瞄准系统、完整 Cry ActionMap activation/filter 规则、自动武器节奏、客户端预测/回滚、通用多人身份或服务端 origin 防作弊。现有 BRCF 中客户端提供 origin/direction/max_distance 的信任边界不扩大也不在本切片伪装修复，后续必须另行收窄。

## 2. 已核实现状

- `engine/apps/core_app/main.c:286-310` 的 `run_remote_client()` 只处理认证、trace 和 `core_app_remote_run()`；`--scenario`/`--input-bindings` 虽被 CLI 解析，却没有进入 remote 配置。
- `engine/apps/core_app/core_app_remote.c:1207-1249` 已分发 CSNP、BRCE、BRPJ、BRWD、Aspect 和 clock；既有接收职责与权威状态必须保持只读。
- `engine/src/input/input_bindings.c:9-27` 默认绑定含 `fire mouse_button 300` 和 `fire pad_button 5`；`engine/apps/core_app/core_app_simulation.c:55-110` 另有同义默认表及按 action 名称覆盖规则。
- `break_kernel_eval_actions()` 需要 owner `BreakKernel`，而 `break_kernel_create()` 需要非空 World。远端不能为了输入求值创建隐藏权威 combat runtime。
- `CoreAppInput` 已封装 `InputState`、tick 和 KEY/TOUCH/PAD-axis 应用；数字键的 just-pressed 状态为 3，held 为 2。`input_set_key()` 抑制 held 上重复 down 的伪边沿。
- `scenario.c` 的 `key` 当前只接受单字符字母/数字和 `space`，不能接受默认鼠标左键；`pad` 只设置轴，不能按 RB。
- 在全部事件应用后只检查最终 `InputState` 会丢失同 tick 的按下→松开。输入适配器必须在每个输入事件之后读取该绑定源的 pressed 边沿，而不是只轮询聚合 held。
- CSNP 提供 `frame_id`、level 和实体位置，没有相机方向。`test_core_app_net_client.c:2164-2183` 的 `combat_aim()` 是固定两个位置的连线计算，只可作为当前受控拓扑的来源，不可称为通用瞄准。
- BRCF/v1 保持 64 字节，字段为 sequence、level、view tick、origin、direction、max distance 和 prediction handle。报文不含伤害或可信 shooter；`BreakCombatSession` 从认证连接选择 shooter，并负责武器、命中、伤害和死亡。
- `CoreAppRemoteCombatMirror` 已保留通过高水位校验的 `last_event`，可在不授权本地伤害的前提下识别匹配 SHOT 回执。独立 fire-only 测试端不是生产客户端输入证据。
- `core_app_remote_run()` 的 `target_packets` 是实际 World applied packets 上限，不是墙钟或 scenario tick。该既有含义不得暗改。

设计阶段只进行了源码、文档和 git 只读核查；本轮未执行新切片产品测试。前序全量与远端 SHA 仅描述基线，不转记为本切片结果。

## 3. Cry 参考和一致性边界

参考根为 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code`。

- `CryEngine/CryAction/ActionMap.cpp:234-345`：输入事件结合 action activation mode 和当前输入状态分发，pressed/down/release 不是同一事件。
- `Game/GameDll/WeaponInput.cpp:54-69,75-80`：`attack1` 映射到武器 action handler；游戏 action 和武器行为分离。
- 既有 `WeaponClientServer.cpp`、`Actor.cpp`、`Player.cpp` 对照：远端表现、伤害和健康复制属于不同职责，客户端收到表现不等于客户端拥有裁决。

Break 的 `fire` 名称、绑定文本、scenario、BRCF/BRCE 字节和固定 User/Chaser 都是本地设计，不是 Cry 原始格式。本切片对齐“真实输入事件产生动作、网络请求只表达开火意图、服务端保留权威”的方向；没有动态 Cry 差分，不声称完整动作映射、原始协议或瞄准已经逐点一致。

## 4. 方案选择

### 采用：共享纯 ActionMap 和 remote scenario 适配器

将 kernel 的 action 绑定存储、绑定校验、数字/轴求值和数字 pressed 查询提取为不依赖 World 的独立状态。原 `BreakKernel` 公共 API 保持并委托给该状态；远端和 core_app 默认绑定也复用它。这样绑定求值只有一份，客户端没有权威 kernel。

优点是真实输入、原离线模拟和远端共用相同规则，测试可以独立覆盖边界。代价是一次窄重构，需要证明既有 kernel 和 simulation 行为不变。

### 不采用：只添加直接 fire 公共 API

直接接受调用者构造的 BRCF 会绕过 scenario、ActionMap 和绑定覆盖，测试也可能只证明 synthetic packet 能发送，不能关闭本次输入缺口。

### 不采用：扩展独立 fire-only 客户端

这条路径已有协议证据，却仍不是正式 `core_app --connect`。新增另一个测试专用 CLI 只会扩大测试替身，不增加生产能力。

本设计是协议/状态关系，不需要视觉辅助。自动模式下不调用提问工具；连续继续指令用于推进已展示方案。

## 5. 组件和接口

### 5.1 纯 ActionMap

在 kernel/input 既有分层允许的最窄边界中新增独立 ActionMap 状态，建议命名 `BreakKernelActionMap`。它只持有固定上限的 action/binding 数据，不持有 World、Actor、武器、物理或 Session。

职责：

- 绑定 action 描述，保持原名称、数量、来源、pad、scale 校验及事务式失败；
- 对 `InputState` 求值，保持原 axis 累加、数字 down 和 clamp 规则；
- 对“刚处理的数字输入事件 + 事件前/后 InputState”查询指定 action 的精确匹配绑定是否产生真实按下边沿；只匹配该事件的 source/code/pad，要求事件前不是 down、事件后是 just-pressed，不扫描其它仍处于 pressed 的源；轴绑定不伪造 pressed，未连接手柄不触发；
- 返回动作索引/值所需的有界只读信息，不导出可写内部存储。

`break_kernel_bind_actions()`/`break_kernel_eval_actions()` 保留现有签名、owner 规则和错误映射，内部复用上述实现。现有 kernel action 测试是迁移回归门禁。

### 5.2 共享 core_app action 描述

将 `core_app_simulation.c` 的默认 action 表和局部覆盖组合提取到窄 `core_app_actions` 模块。它只生成绑定描述，不拥有角色、物理或网络。

默认 action 顺序仍对应 `CORE_APP_ACTION_*`；加载资产只覆盖它命名的 action，未提及 action 保留默认；未知 action 仍拒绝。`fire` 的鼠标左键和 RB 默认必须保持。离线和远端不得各自维护可能漂移的默认表。

### 5.3 scenario 与 CoreAppInput

在 `core-app-scenario 1` 内增加：

```text
<tick> key mouse-left 1
<tick> key mouse-left 0
<tick> pad-button 0 5 1
<tick> pad-button 0 5 0
```

- `mouse-left` 精确映射 `INPUT_MOUSE_LEFT`，不增加泛化键名注册器；原字母、数字和 `space` 不变。
- `pad-button` 的 pad/button 范围与 `InputState` 相同，down 只接受 0/1，多字段、少字段、负数、非十进制和越界均使整个文档 INVALID。
- 新输入分别调用既有 `input_set_key()` 和 `input_set_pad_button()`；pad-button 不擅自把 pad 标为已连接，只有现有 pad-axis/真实后端连接状态才授予 connected，避免无设备输入凭空触发动作。
- scenario 版本和字节、行、事件、tick 上限保持；接受路径仍必须有且只有最后 quit，失败不保留部分事件。

在 remote 中允许 KEY、TOUCH、PAD-axis、PAD-button 和 QUIT。LEVEL、SAVE、LOAD、UNLOAD、SCREENSHOT、FLOW、音频设备切换等本地/权威命令在连接前明确拒绝，不静默丢弃。远端 scenario 不借用离线 scenario 的 `level` 命令启动权威关卡。

### 5.4 remote 配置与所有权

`CoreAppRemoteConfig` 增加 scenario/bindings 路径，字符串所有权沿用 host/CA/cert/key 的深拷贝模式。`run_remote_client()` 传递既有 CLI 参数。

`core_app_remote_create()` 在联网前完成文件读取、解析、未知 action 检查和 remote 不支持命令检查；错误返回失败，不先建立连接。实际实现另加 `core_app_remote_open()`（`core_app_remote_create()` 保留为其包装）：scenario 读不到或无效、`fixed-dt-ns` 不等于 `CORE_APP_FIXED_DT_NS`（16666667，与离线一致）、含 remote 不支持命令、bindings 读不到或含未知 action 时，向 stderr 写一行带路径与原因的 `core_app: --scenario|--input-bindings PATH: ...` 诊断并返回 `BREAK_RUNTIME_INVALID`（`main` 打印 `runtime returned INVALID`），只有分配失败才是 OOM。无 scenario 时维持现有只读运行；无有效本地输入时即使提供 bindings 也不能自动开火。

远端输入适配器拥有 `CoreAppInput`、纯 ActionMap、scenario 游标和有界 fire 队列。固定容量以 scenario 最大事件数为硬上限，热路径不动态扩容；NULL、创建失败和文件错误明确失败，销毁与 remote 其它资源统一逆序清理。

## 6. 数据流、边沿和时序

### 6.1 快照和输入游标

仅完整 decode 且成功通过现有 `remote_core_snapshot()` 的 CSNP 才可保存为 `latest_core_snapshot`。它独立表示“已接受的服务端遥测”，不等于已经提交的 presentation World。

无 scenario 时保留现有同 level 快照处理。启用 scenario 时，非零 frame 必须严格递增，否则返回 STALE/协议错误且不发新 BRCF；更高 level 继续走既有 rebaseline，输入 sequence 不重置。

首次可用 CSNP 建立输入起点，不回放建立连接之前的历史开火。之后对每个新 CSNP，按文件顺序处理所有尚未处理且 `event.tick <= frame_id` 的事件；同 tick 保持文件顺序，相同输入 tick 不重复 `core_app_input_begin_tick()`。较晚 tick 的事件保持待处理，不以固定 sleep 追赶。

### 6.2 fire 边沿队列

每应用一个 KEY 或 PAD-button 事件，都保留事件前状态，并在应用后把该事件的精确 source/code/pad 及事件前/后状态交给共享 ActionMap，只检查与它匹配的 `CORE_APP_ACTION_FIRE` 绑定。KEY 的键盘来源和 `mouse-left` 的鼠标来源必须保留区分，不能仅按相同槽位宽松匹配。只有匹配绑定在事件前不是 down、事件后是 just-pressed 时才追加待发意图；因此同 tick 重复 down 即使前后都显示 pressed 也不会重复入队。release、纯轴变化和不相关 action 不追加。

同 tick 的按下→松开仍保留一个意图。同 tick 后续无关事件不能因先前 fire 源仍处于 pressed 而再次入队。两个不同绑定源的同 tick pressed 按事件顺序保留两个意图；武器是否接受第二发完全由服务端决定。队列满属于内部不变量违反，返回 OVERLOAD，不覆盖旧项或重用 sequence。

TOUCH 和 PAD-axis 仍更新既有输入状态，但本切片不增加触摸/轴到 fire 的隐式转换。

### 6.3 视图可用性与 BRCF 构造

发送前必须同时满足：

1. 已认证、收到 welcome，且存在成功接受的 CSNP；
2. `latest_core_snapshot.level_generation == accepted_level != 0`；
3. presentation 已提交相同 level，且 `stats.snapshot_tick == latest_core_snapshot.frame_id`，不允许 accepted 换代先于可见基线时开火；
4. 快照严格包含当前受控 User/Chaser 的唯一身份/flags，且 schema/entity 数量与当前生产 fixture 合同一致；
5. 位置均 finite，眼位到目标的方向可安全归一化。

当前游戏拓扑的 origin 为 User 位置加既有 `0.25f` 眼高，target 为 Chaser 位置加同一偏移；direction 为二者差值归一化，`max_distance = |target-origin| + 1.0f`。身份匹配必须使用 entity index/generation 和 flags，不能仅假定数组前两项。当前正式 CSNP 的 ECS 身份为 User `(2,1,flags=1)`、Chaser `(3,1,flags=2)`，来自 `core_app.c` 的 `CORE_APP_USER_ENTITY_INDEX=2`、`CORE_APP_CHASER_ENTITY_INDEX=3`；它们与 BRCE source/target 的持久 handle 1/2（AOI id 4294967297/4294967298）是不同编号域，不得混用。视图不可用、实体暂缺、重复身份或数值非法时保留队首，不发送、不消耗序号，等待后续快照；协议 decode 本身失败仍走现有 fatal 路径。

BRCF 字段：

- `sequence`：本 remote 客户端生命周期从 1 严格递增，独立于 envelope `next_sequence`，换代不重置；
- `level_generation` 和 `view_tick`：实际用于构造请求的最新 CSNP；
- `origin`、`direction`、`max_distance`：上述受控游戏视图；
- `prediction_handle=0`：本切片没有预测确认。

只有 BRCF canonical encode 成功、现有 envelope/TLS/socket 完整写入后才提交 `next_fire_sequence++` 并把该项标为已发送。失败进入既有 sticky failed/关闭处理，不自动重连、不猜测服务端是否收到、不在同一连接重用序号。发送不得写入 presentation World、BRCE/Aspect 镜像、projectile store 或权威 combat 状态。

### 6.4 SHOT 回执、quit 与 --frames

每条待发/已发 fire 项记录自己的 sequence 和 level。只有通过现有 BRCE mirror 高水位与去重后的 `SHOT`，且 source 为当前固定 User、transaction 等于该项 sequence、level 等于该项 level，才确认该项回执。DAMAGE、DEATH、BRPJ、World 包或不相关 SHOT 不替代它；重复/陈旧事件不重复计数。

当前仅有一个正式 sender 和共享 User，故这一相关性属于本受控拓扑，不是通用多人请求关联协议。

`quit` 停止继续消费输入事件，但继续接收并发送已排队且视图有效的请求，直到所有 fire 项有匹配 SHOT 回执后正常退出。等待从 quit 起使用单调时钟和 `io_timeout_ms` 有界截止；缺有效视图、服务端拒绝、连接关闭或超时均明确失败，不能把仅发送写成已接受。没有 fire 项时可正常退出。

`--frames N` 仍是 applied World packets 上限。达到该上限沿用既有返回路径，不声称隐式等待 SHOT；生产输入验收使用 scenario quit，而不是把 frames 改成另一种单位。

trace/stats 至少区分 fire 边沿、成功发送、匹配 SHOT 回执和等待/失败，最终行保留原有 World/projectile/combat/Aspect 字段。统计不能通过增加 SHOT 总数推断“本客户端发送成功”。

## 7. 错误处理与兼容性

- 配置、scenario、bindings 和未知/不支持命令在联网前失败；已持有资源正确释放。
- 原 remote 无 scenario 行为、原 kernel action 公共 API、离线 scenario 和默认绑定不变。
- CSNP/BRCE/Aspect/BRPJ/BRWD 的 canonical decode、换代和错误计数不被输入路径绕开。
- trace 写入失败沿用既有 fatal 规则；失败之后不再发送新的 fire。
- sequence 溢出、队列溢出、非法浮点、短写终态和关闭均 fail closed；不允许 wrapped zero、静默丢队首或本地伤害补偿。
- 新公共结构和 trace 只追加字段，既有解析器不得按旧字段总长度脆弱匹配。需要修正仍按旧行格式断言的测试时，要保留旧字段值断言。

## 8. TDD 顺序和定向变异

### 8.1 纯 ActionMap 与共享默认表

先写真实编译/行为 RED，再实现：

- 原 kernel 默认/绑定校验/owner/cap/axis/clamp 回归；
- 默认 `fire` 与离线/远端描述一致，局部覆盖不丢其它默认，未知 action 拒绝；
- 鼠标、键盘、已连接手柄数字求值与事件前/后状态结合的精确匹配 pressed 查询；
- held、重复 down、release、未连接手柄和轴绑定不触发 pressed；同 tick 先前 fire pressed 后再处理无关键不得重复触发；
- 原 `core_app_simulation_intent` 和输入生命周期不变。

不能把缺少新符号且未实际编译的测试脚本当作有效行为 RED。

### 8.2 scenario 输入

先覆盖 `mouse-left` 两个状态、合法 pad-button、重复事件、同 tick press/release、所有越界/非法字段、旧文法和正式资产回归。

扩展现有 scenario fuzz/corpus，接受时检查新 kind 的字段及排序，拒绝时仍无部分输出；至少实际运行已有 fuzz smoke/corpus，libFuzzer 若工具链可用则按既有命令运行，否则明确 NOT RUN。

### 8.3 remote 单元和 canonical 对端

先用可控真实 TLS/AUTH 对端获得 RED，再验证：

- 无 scenario 不发 BRCF；welcome 前、首个有效 CSNP 前、presentation 未同步时不发；
- 合法鼠标/RB 按下各恰好一条 canonical BRCF；RB 用例先以既有 pad-axis 或真实后端建立连接，再按按钮，release/held/repeat 不新增；
- 同 tick press/release 保留一边沿，两个独立绑定保持事件顺序；
- 绑定覆盖能够移动/取消 fire，未知绑定在联网前拒绝；
- BRCF 的 sequence/level/view tick/pose/handle 与快照和输入一致，跨 level 不重置 sequence；
- 缺实体、非法位置、frame 回退、满队列、发送失败和关闭不产生伪成功；
- 只有匹配且已应用的 SHOT 确认回执，重复/其它 transaction 不算；
- quit 有界等待、正常 EOF 和 trace/分配失败清理。

### 8.4 真实两进程生产回路

新增一个独立 CTest 和工作目录：启动正式 core_app 服务端及正式 `core_app --connect --scenario ... --input-bindings ...` 客户端，**不启动 fire-only 端**。客户端 scenario 只含真实输入和 quit；测试 driver 可使用现有 launcher 做进程编排和 30 秒有界等待，但不注入生产后门。

必须核对：

- 客户端发送至少一条 BRCF，收到匹配 SHOT 后才正常退出；
- 服务端从该认证连接接受并裁决同一 sequence，产生权威 SHOT，并在当前瞄准有效时产生 DAMAGE；
- 正式客户端只读 BRCE/Aspect/projectile/World 继续收敛，无 protocol errors；
- 两进程 exit 0，port 文件和临时资源清理；不要求客户端自行预测 health；
- 已有 single/reload/inflight/lethal 测试仍保留其独立触发拓扑和断言，不因新证据回溯升级为正式输入证据。

至少实际执行三个定向变异并精确恢复：忽略 fire pressed 导致无 BRCF、松开重复发包导致 sequence/请求数错误、允许未匹配 SHOT 确认导致错误退出或超时。若增加跳过 presentation gate 的变异，必须证明在换代交错时判红，不能用人工修改服务端结果制造通过。每项保存修改前后 SHA-256，反向 Edit 恢复并重跑 GREEN，不留下变异。

## 9. 独立评审、完整验证和文档

按独立任务执行 TDD，每个任务保留 RED→GREEN、文件差异和聚焦测试。实现后分别进行规格符合性和代码质量独立评审；Critical/Important/Minor 必须解决或明确经用户接受，不得以“已有测试绿”替代评审。

最终实际执行：

- 新增 remote input/fire、原 kernel/input/simulation/remote/combat/Aspect/projectile/transport 及真实两进程回路；
- 全部 fuzz-label、适用的 ASan+UBSan 和显式 LSan、直接/canonical TSan；
- 两种 no-tests、完整普通构建、完整 fuzz targets、未过滤 CTest、命名/源码编码/CI semantics；
- 验证提交及最终状态提交各自的最终 HEAD 合同，包含 crash-build/contract-compat/CTest-config；
- `git diff --check`、干净工作区和恢复后 SHA-256。

记录真实 total/PASS/SKIP/FAIL 和时间，SKIP 不计 PASS。生产全进程 Lua/core_app TSan 的既有 longjmp 边界继续 **NOT RUN**，不外推直接 TSan；CI 没有实际运行行时为 **NOT RUN**，不是 PASS。macOS 配置数量如新增测试需同步，但不写成 macOS 已运行。

维护：

- `docs/design/cryengine_parity.md`：新增独立 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`，证据仅为实际取得的层级；不回溯升级旧 fire-only 条目；
- `docs/design/online_session_network.md`、`docs/design/items_weapons.md`、`docs/design/input_extended.md`、`docs/design/core_app_integration.md`；
- `docs/Implementation_Status.md`、`docs/cross_engine/missing_capabilities.md`、`docs/Build_Guide.md` 的 scenario/构建/验证说明；
- 本规格及对应实施计划。已描述旧“remote 完全只读/不发送 BRCF”的段落需改为区分只读接收与输入请求，不能把历史时点结果抹掉。

只有规格/质量评审无开放问题、上述要求的验证通过、临时产物不进入提交且工作树干净，才普通 fast-forward 到 `origin/cryengine-behavior-parity`。不强推、不合入 master、不改写历史、不自动建 PR、不清理其它 worktree；推送后核对完整 SHA、Actions 和 PR。

## 10. 明确保留的缺口

- 完整 Cry ActionMap 的 activation modes、修饰键、hold/repeat、阻塞和 XML 互操作；
- 通用相机方向、武器挂点/真实 muzzle、通用目标选择，以及服务端对客户端 origin/direction 的权威约束；
- 自动/半自动完整武器状态、ammo/reload 输入、预测/回滚和通用 prediction handle；
- 通用多人身份、同 User 多 sender 的端到端回执关联、重连和晚加入；
- 真实生产 REVIVE、远端 Actor 表现/动画/布娃娃/音频、动态 Cry 差分；
- 跨机、公网、实体 Windows/macOS、真实 GPU 和全进程 Lua/core_app TSan；
- 其余 Cry 模块和完整 CryENGINE v3.1.2 Build 1742 parity。长期目标继续 active。

## 11. 实际实现与验证记录（2026-12-12）

本节记录实际执行结果；未执行的项目写 PENDING，不预写本记录所在提交的 SHA。

### 11.1 实现提交

- `552b5b1c77d61cff5c8f8d63272ca382e60bb46c`：`BreakKernelActionMap` 与 `core_app_actions` 共享默认表（Task 1）。
- `876d52d36c96645d53a428dcc446112c9bdd6a0f`：scenario `key mouse-left`、`pad-button` 与 corpus（Task 2）。
- `0c381d1744aba001e920794aff9c0a22dc62dcd0`：纯 `CoreAppRemoteInput`（Task 3）。
- `8d7b77db95fc660808798a17dbf6164db1cac4c9`：计划修正，CSNP ECS 身份与 BRCE 身份分域。
- `827be58f854078a0e08a466c9d68ca8f3db138a0`：正式 CLI/socket 接线、canonical fire/reload、真实两进程（Task 4）。
- `6fca95c926470e85b5bfd01e95953fa2c09d43da`：timeout/EOF canonical 用例、`fire_timeouts` 统计修复、tick-120 生产 fixture（Task 4 fix round）。
- `1cd7ee13d7aa769e7a8b14e31d320ecdca364bd6`：remote 输入游标修复，服务端帧跳跃时按文件顺序回放全部未处理的 `tick <= frame_id` 事件（见 11.2）。
- 终审后修复轮（本节不预写其 SHA，见 `git log` 中 `fix(core_app):`/`docs(network):` 主题）：离线 `core_app` 接受并应用 `pad-button`；remote create 错误改为带路径的 stderr 诊断与 `BREAK_RUNTIME_INVALID`，并校验 `fixed-dt-ns`；action 名称表与未知 action 检查收敛到 `core_app_actions`（`core_app_simulation_unknown_action` 保留为委托）；无 Aspect receiver 时只清零 `aspect_*` 统计；`mark_sent` 移到 `phase=sent` trace 之前；`accept_snapshot` 返回 STALE/INVALID 时计 `protocol_errors`。

### 11.2 与第 6 节设计的实际偏差

- 身份：第 6.3 节最初设想的 User/Chaser index 1/2 与真实生产 CSNP 不符；实测正式服务端发送 ECS User `(2,1,1)`、Chaser `(3,1,2)`，实现和测试已按此修正，并加入旧 1/2 不得匹配的负回归。BRCE SHOT source 仍为持久 handle 1 的 AOI `4294967297`。
- 生产 fixture：`engine/tests/data/core_app_remote_fire_production.scenario` 在 tick 120 开火，而非最初计划的 tick 25/300。tick 25 早于 50 ms launcher 轮询下的认证点（server tick 37–55）；tick 300 时 User 已下坠，弹道 blocked。Task 4 扫描 tick 90/120/150/170/180 命中，185/190/200/300 blocked。
- 输入游标（已修复）：Task 5 时 `core_app_remote_input_accept_snapshot()` 对每个已接受 CSNP 都跳过 `tick < frame_id` 的未处理事件（只保留 quit），只应用 `tick == frame_id` 的事件，因此服务端帧跳跃时没有对应 CSNP 的输入 tick 会被丢弃。后续提交 `fix(core_app): replay remote input across skipped frames` 已按 6.1 修正：只有首个已接受 CSNP 跳过 `tick < frame_id`（quit 仍保留）；之后每个新 CSNP 按文件顺序应用全部未处理的 `tick <= frame_id` 事件，每个不同 tick 只调用一次 `core_app_input_begin_tick()`，`time_ms` 按事件自身 tick 计算，before/after 边沿逻辑不变。新增组件回归 `later_snapshots_replay_input_ticks_skipped_by_server_frames`（frame 1→5→9，tick 3/6 两发 seq 1/2、view_tick 5/9，tick 8 quit 后 ack 完成）与 `one_snapshot_replays_each_skipped_tick_in_order_with_own_edges`（tick 3 down、tick 4 重复 down+up 不多发，tick 5 新边沿），修复前实际 RED（fire_edges 0≠1、1≠2），修复后 `test_core_app_remote_input` 15/15。
- `fire_timeouts`：Task 4 fix round 发现 `core_app_remote_aspect_write_stats(NULL, ...)` 清零 fire 尾部字段，改为 client 私有计数后写回；公开结构布局与 trace 未变。终审修复轮把 `write_stats(NULL, ...)` 本身也改为只清零 `aspect_initializations`…`aspect_health_valid` 这 13 个 aspect 字段，`combat_health_sequence` 起的字段（含全部 `fire_*`）不再被改写；`fire_timeouts` 私有计数仍保留，由 `remote_input_refresh_stats()` 写回，语义不变。
- 离线 `pad-button`：Task 2 只交付了语法和 `core_app_input_apply()`，离线 `core_app` 的 `app_scenario_supported()` 与 tick 循环未接入 `CORE_APP_SCENARIO_PAD_BUTTON`，`pad-button` scenario 离线运行会在 stage=scenario 失败（rc=2）。终审修复轮两处都已加入，`test_core_app_runtime` 用例 `offline_run_applies_pad_button_to_jump` 覆盖。
- fire 发送统计：`phase=sent` trace 写失败时原先 BRCF 已发出但 `fire_requests_sent` 未计；现先 `mark_sent` 再写 trace。CSNP 通过 `remote_core_snapshot()` 但被输入适配器以 STALE（frame 不递增）或 INVALID（frame 0）拒绝时，现计入 `protocol_errors`。canonical `test_core_app_network_remote_input_fire_{trace_sent,stale,zero_frame}` 覆盖。

### 11.3 Task 5 定向变异（实际构建运行）

被变异文件 `engine/apps/core_app/core_app_remote_input.c`，before/restored SHA-256 `7561792b609cb371ec77b6a0250fdf282eac42eb6a7ec4a2c3680618c1425b5b`。该散列是 `a5cabfc4` 时点（亦即 `827be58f`/`6fca95c9`）的文件内容，即输入游标修复 `1cd7ee13` 之前的版本；之后该文件已改动，当前 HEAD 的散列不同。

1. 忽略 pressed（`pressed && false`）：mutated `4d0d027aee299c9cfd46c9cee8fff2943cb67f846473c3faf6e55b0dad184241`；组件 5/13 PASS、8 FAIL，生产两进程 `incorrect production client stats`（fire_edges=0），canonical fire 无 BRCF。
2. release 也入队（`pressed || !event->key_down`）：mutated `9aeb227ff63a99aee5876142bac17fad7b61eb570c72494c01fd7f6130f89153`；组件 4/13 PASS、9 FAIL，生产 fire_edges=2，canonical edges=2/sent=2，reload edges=4。
3. SHOT 不查 transaction：mutated `16fe9b25add9d59db010429975c8447d865f18ed1681b2110ed11dfc896bdddd`；组件 10/13 PASS、3 FAIL，canonical fire 在 transaction=2 SHOT 后 shot_acks=1、highwater=1 提前退出，peer 失败。生产两进程与 reload 仍 PASS（其 SHOT transaction 恰好匹配）。
4. 移除 presentation gate：mutated `7dbb37fe7a265b5abf4f8691606c9909e6d936a17c897af929c3ed2288939b55`；组件 11/13 PASS、2 FAIL（`ready is true`），canonical fire/reload 在 World 可见前发送 BRCF，peer 收到意外报文 RED。生产两进程仍 PASS。

每项均以反向 Edit 恢复，`sha256sum -c` 与 before 一致后 GREEN；最终 6 项 remote input CTest 6/6 PASS。现有测试已捕获全部四项，未新增永久测试。日志、diff 与散列在未提交的 `build-baseline/remote-input-fire/`。

### 11.4 Task 5 CI 与 focused

- `.github/workflows/ci.yml` Snowflake 选择 40→46，构建目标加入 `test_core_app_remote_input`；`test_ci_execution_semantics` 检查六个新名称与 46 计数（以临时 ci.yml 删去一项或改回 40 均使合同失败）。macOS 仅配置，未运行。
- 终审修复轮：按 Task 5 Step 5“所有 canonical fire 用例纳入 Snowflake CI 选择”，追加 `test_core_app_network_remote_input_fire_{trace_sent,stale,zero_frame}`，选择与两处计数 46→49；`test_ci_execution_semantics` 同步检查三个新名称与 49 计数（先改合同时对旧 ci.yml 实际 RED：缺三项、计数须 49）。本地 `ctest -N -R <ci 正则>` 为 `Total Tests: 49`。macOS 仍只配置，未运行。
- Step 6 focused+合同：19/19 PASS。

### 11.5 Task 6 fresh 最终门禁（2026-12-12）

验证代码 HEAD 为 `de0bb8f3c073910095069e7992ef8d3568956e49`（`fix(build): link core_app_input into transport tests`）。首轮 fresh 验证在 `9532bde4` 发现完整普通构建中 `test_core_app_net_transport` 缺 `core_app_actions_*` 符号而链接失败（该目标直接编译 `core_app_simulation.c`，未链接 `core_app_input`），由该提交修复后从 Step 2 重跑。Snowflake 为 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

- Step 1：工作树干净、`git diff --check` 通过。Task 5 的 `restored.sha256` 对当前文件 2/2 不匹配：记录值与 `6fca95c9`/`a5cabfc4` 的提交内容完全一致（恢复精确），之后两文件在 `1cd7ee13`、`c737207c`、`257bc188` 中合法修改，不是遗留变异。
- 完整普通构建 rc=0（2.60 秒，增量）；`engine/CMakeLists.txt` 全部 31 个 `fuzz_*` target 构建 rc=0（3.87 秒）。
- 未过滤 `ctest --no-tests=error -j3`：**673 = 669 PASS + 4 SKIP + 0 FAIL（374.84 秒）**。SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。`-L fuzz` **36/36（6.63 秒）**。
- ASan+UBSan/LSan（`build-combat-asan` 重新 configure 后构建选择目标 7.84 秒；`ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1`）：新组件、全部 8 个 `test_core_app_network_remote_input_fire*`、既有 remote combat/aspect/projectile production（含 lethal）回路共 **33/33（40.54 秒）**，无 sanitizer/leak 诊断。真实两进程 `test_core_app_network_remote_input_fire` 在 ASan 下另跑 **5/5 PASS**：首个 `network_client_world` tick 为 37/39/36/34/37，BRCF `view_tick` 为 128/127/130/132/123，每次 `fire_shot_acks=1`、health=93，距 tick-120 开火点有 81–86 tick 余量。
- TSan（`TSAN_OPTIONS=halt_on_error=1`，构建 9.99 秒）：直接二进制 `test_core_app_actions` 3/3、`test_core_app_remote_input` 17/17、`test_break_kernel_actions` 5/5、`test_core_app_remote_combat` 10/10、`test_core_app_remote_aspect` 8/8、`test_break_online_aspect` 13/13、`test_break_online_aspect_session` 12/12、`test_break_projectile_session` 10/10、`test_break_combat_session` 36/36、`test_break_projectile_replica` 10/10（合计 124/124）；canonical fire（driver+peer，不链接 Lua）7/7（1.14 秒）。无 TSan 报告。真实两进程 `_fire` 与生产 full-process Lua/core_app TSan **NOT RUN**（已知 longjmp 边界）。
- `test_core_app_network_remote_projectile_production_lethal` 在 HEAD 普通树重复 20 次：**0/20 失败**（合计 5.74 秒），未需 BASE 对照。
- no-tests：`build-remote-input-default-notests` 8.71 秒、`build-remote-input-snowflake-notests` 14.29 秒（configure+build core_app），全量后默认 no-tests 再构建 0.22 秒，均 rc=0。
- 仓库合同 `test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_break_kernel_target_contract|test_remote_ci_windows_contract` **6/6（3.75 秒）**；计划 Step 4 正则另含 `test_core_app_contract_compat`，实跑 6/6（50.85 秒）；其中 `test_core_app_contract_main`、`test_core_app_checkout_dangling` 不是已注册 CTest 名（仅为其他合同的工作目录），未匹配。
- 验证文档提交的精确 HEAD 三项合同（crash-build/contract-compat/CTest-config）由 Task 6 report 记录，不在此预写自身 SHA。
- 验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 的精确 HEAD 三项合同（crash-build/contract-compat/CTest-config）**3/3 PASS（183.50 秒）**。
- 首轮交付：主代理将 `origin/cryengine-behavior-parity` 从 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf` 普通 fast-forward 到 `d20f6febe51f061e8213e017da60b96390a032cb`，post-push `ls-remote` 一致；无强推、无 master 合并。`gh run list` 无任何行，CI **NOT RUN**（不是 PASS）；`gh pr list` 为 `[]`，未创建 PR。macOS Snowflake 49 项仅配置，未运行。whole-branch 评审结论不在本门禁范围内。
- 本最终状态提交不包含自身 SHA、不声称自身已推送；其精确 HEAD 须重跑三项合同后由主代理普通 fast-forward 并以 `ls-remote` 核对，此前最终交付 PENDING。
