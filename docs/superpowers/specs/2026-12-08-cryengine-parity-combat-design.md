# CryENGINE 行为对齐：契约基础与权威即时命中战斗切片

日期：2026-12-08

状态：设计待审阅。本文件不是完成声明，也不把现有能力描述为 CryENGINE 等价。

## 1. 目标与分解

总目标是以 **CryENGINE v3.1.2 Build 1742** 的本地源码树为参考，将 Break 的公开可观察行为逐项对齐，并以可执行测试和真实运行证据验收。参考树根目录为：

```text
/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code
```

“完全一致”不能只按模块名、API 数量或文档打勾认定。每个行为必须有参考源码位置、输入、输出、事件顺序、错误语义和 Break 对照证据。没有参考证据或没有运行证据的项保持 `UNKNOWN` / `NOT RUN`，不得计入已完成。

这是多项目工作，不用单一实现计划包揽整个引擎。后续每个切片分别完成设计、计划、TDD、评审、验证和交付。至少拆分：

1. 契约基础设施与权威即时命中战斗（本文件的唯一实施范围）。
2. projectile、近战、爆炸、复活及其他 CryAction/游戏逻辑层 战斗行为。
3. Snowflake 对 UDP、可靠/不可靠通道、NAT、语音和 Cell 传输的统一承载。
4. CryNetwork 的完整 Context/Aspect、RMI、预测、回滚和生产关卡生命周期。
5. Cry3DEngine 与 RenderDLL 的参考画面及真实 GPU 矩阵。
6. CryAISystem、CryAnimation、CryEntitySystem、CryInput、CryPhysics、CryScriptSystem、CrySoundSystem、CrySystem 各自的行为包。
7. CryCommon、CryFont、CryMovie、Sandbox 和旧“设计取舍”项的单独对齐；myui 编辑器不因实现技术不同而自动豁免。

只有全部声明范围均有证据且所有显式验收通过，才能使用无限定的“行为完全一致”。任一切片通过只允许声明该切片通过。

## 2. 已核实的起点

### 2.1 代码与依赖

- 本设计的干净基线为 Break `853afc22966ad1bd6b19eefe4c5a36bb48719706`。
- Snowflake 使用 `/home/timeshift/opensource/snowflake`，Break 当前 pin 为 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，与该检出的 HEAD 一致。
- `break_net` 已通过 `snow::net` 使用 Snowflake 的真实 reactor/socket/TLS 实现；不重写这些能力，不复制 Snowflake 源码进 Break，不放宽 pin 校验。
- `break_kernel_weapon_fire` 当前只生成开火意图；命中、扣血、死亡和弹道未形成生产闭环（`docs/design/items_weapons.md`）。
- `break_prediction` 已有回滚/重放核心，`break_prediction_world` 已能经镜像 World 校正，`break_lag_compensation` 已有历史包围盒射线查询；它们的存在不证明生产战斗接线。
- `core_app` 已有认证 Session、World/Aspect 复制、预测输入和多用户角色路径，但当前权威 World 仍主要由 simulation 输出逐 tick 重写，不是通用客户端 World 写入面。
- 动画骨骼掩码仍为 64 位，0–63 之外不能逐骨选择（`engine/src/animation/animation.c`）。该项不属于本切片。

### 2.2 本轮实测而非引用旧文档

在干净隔离工作树、GCC 16.2.1、OpenSSL 4.0.3、上述 Snowflake pin 下：

- `test_break_kernel_weapons`、`test_core_app_network`、`test_break_prediction`、`test_break_prediction_wire`、`test_break_prediction_world`、`test_break_lag_compensation` 均通过。
- 真实进程 `test_core_app_network_loopback`、`test_core_app_network_world`、`test_core_app_network_prediction` 均通过。
- 合计 **9/9 CTest 通过，0 失败**。该数字是 focused 基线，不是全仓库、全平台或 parity 证明。

另一个已有工作树含未提交的 `authority_merge` 草稿。其实际 `test_authority_merge` 为 **0/7**，直接原因是测试 bool 助手把成功的枚举值 0 直接作为 false 返回。该草稿没有被复制到本隔离工作树，也没有被修改。本切片不得把它当成已验证生产能力；若后续采用，需先修正助手、重新取得实现层的有效 RED/GREEN，并审查重开、容量和事务语义。

### 2.3 远端边界

检查时已取得远端 `master=853afc22`。最新主 CI run `47835062890` 的失败点为 arm64 lane 的依赖安装步骤；这不等于产品测试失败，也不能写成 CI 全绿。后续每次交付必须查询该次实际远端运行，不预写结果。

## 3. 方案选择

### 采用：参考契约 + 小垂直切片

先从 Cry 源码提取最小战斗契约，再沿真实生产链实现和验收。每步先看到能区分旧行为的 RED，再最小实现到 GREEN。优点是行为边界可审计，现有 Snowflake/ECS/物理能力可复用，失败不会污染其他模块。

### 不采用：一次性移植 Cry 类层次

CryAction、游戏逻辑层 和 Sandbox 的 C++ 类、MFC、旧平台及私有资源耦合会把本切片扩大为不可控重写。Break 保持 C11 和现有生产目标，但不得以架构不同为由省略已声明的参考行为。

### 不采用：只补文档列表或只连接库

链接成功、库内单测和逐模块“已有”不能证明跨模块行为。必须以真实输入到真实网络/状态输出的闭环作为完成证据。

## 4. 本切片架构

### 4.1 参考契约层

新增版本化的 Cry 对照清单，至少包含：

- 合约稳定 id、参考版本、参考文件与函数、输入前置条件。
- 输出状态、RMI/事件顺序、可靠性与接收方、错误/拒绝行为。
- Break 对应入口、测试名、证据等级和已知差异。
- 参考行为是否由引擎、游戏逻辑层 或特定游戏规则提供，避免把 游戏逻辑层 规则误称为 CryAction 通用行为。

即时命中切片重点勘察 `WeaponClientServer.cpp`、`Single.cpp`、`Bullet.cpp`、`Actor.cpp`、`GameRules.cpp` 及其实际调用的接口。未读完相关调用链前，不凭函数名指定最终数值或事件顺序。

若参考源码暴露所有者检查绕过等安全异常，先写成安全发现。不得为追求表面兼容而削弱 Break 已认证会话的授权边界；任何有意差异都必须显式记录，并阻止无限定的 parity 完成声明。

### 4.2 权威战斗域

在 `break_kernel` 的现有 Actor/武器生命周期上增加边界清晰的战斗能力，避免把伤害塞进网络回调：

- Actor 战斗状态：最大/当前生命、存活状态、死亡/复活代际及必要的事件序列。
- 开火命令：由当前武器状态机校验装备、冷却、弹药和装填，不再只返回没有后续消费者的意图。
- 命中命令：包含射击者、武器、射线/命中上下文、视图 tick 和预测句柄等经参考契约确认必需的字段。
- 伤害裁决：只在权威 LogicThread 执行，按参考规则处理生命上限、重复死亡、死亡后开火、复活和事件顺序。
- 命中与伤害回调只发出可序列化领域事件，不直接操作 socket、RHI、Lua 或音频设备。

具体公开类型和函数签名由实施计划按现有 `break_kernel` 风格给出；不得改变已有武器测试所固定的装填、弹药和失败原子性。

### 4.3 命中提供者与延迟补偿

定义窄接口，由生产物理/World 适配器提供射手过滤、目标身份、射程和命中点：

- 当前物理命中复用实际物理 raycast 和碰撞过滤。
- 需要回溯时复用 `break_lag_compensation`，记录来源为真实 World/物理状态，视图 tick 必须受当前服务端 tick 和回溯窗口限制。
- 命中选择、相同距离、自身排除、死亡目标、不存在目标和容量失败均由直接测试固定。
- 本切片只交付即时命中；不伪装 projectile 弹道、穿透、散弹多弹丸、近战或爆炸已经完成。

### 4.4 Snowflake 会话与线协议

在现有 `break_net`/Session 注册体系中增加战斗消息，不在战斗模块中创建 socket：

- 客户端到服务端的开火请求经 Snowflake 支撑的认证 Session；发送者身份来自认证连接，不信任载荷中的任何身份字段。
- 服务端到客户端的射击表现、命中/生命变化和死亡通知使用独立、版本化、严格长度校验的消息或 Aspect 状态；选择以参考契约为准。
- 可靠性、有序性、重复策略、payload 上限和认证 phase 必须同时进入 registry 测试与真实回路测试。
- 重复、乱序、重放、越界、未知 weapon/actor、错误所有者和未认证发送均不能产生伤害。
- 本切片不新增第二套 UDP 可靠传输，也不借即时命中战斗顺带重写 NAT、语音或 Cell。

### 4.5 core_app 生产接线

生产路径必须为：

```text
输入帧
  -> 客户端开火请求（测试客户端或生产客户端入口）
  -> Snowflake reactor / 认证 Session
  -> 服务端所有者、序号、限速和武器校验
  -> 权威命中与伤害/死亡状态迁移
  -> 权威 World/Aspect 及战斗通知
  -> 客户端 drain 后更新表现/镜像状态
  -> 本地预测经已确认状态校正（仅已有明确绑定的状态）
```

当前 `core_app` 没有完整生产客户端这一事实必须保留为验收边界。若本切片仍使用 `test_core_app_net_client`，完成声明只能是“真实生产服务端 + 独立真实客户端回路”，不能写成“生产客户端已交付”。

网络接收回调只解码、校验和入队；权威 World/战斗状态由 owner LogicThread 在 drain/tick 的确定位置修改。关闭、重连、换关卡和销毁必须清理每连接授权、预测和历史状态，不能写入已退休身份。

## 5. 错误与事务语义

- 无效参数、非有限射线、零方向、负射程和错误尺寸在任何状态变更前拒绝。
- 开火准入是一个事务：全部前置校验通过后才提交弹药、冷却和开火序号；准入失败不改变它们。成功准入后的未命中是正常结果，不回滚弹药。
- 命中裁决是另一个事务：全部目标与伤害规则通过后，才提交生命、死亡状态及其领域事件。通知入队或网络发送结果必须可观察；已经提交的射击不能被伪装成未发生，重复通知按稳定事件 id 幂等处理。
- 生命计算不能溢出或回绕；死亡转换只能按参考规则发生，重复报文不能重复发放击杀/死亡事件。
- 被拒绝批次不改变生命、弹药、武器计时、事件序号或输出缓冲。
- 容量在创建时固定；运行热路径不新增未经仓库风格允许的分配。
- 断线后迟到包、代际复用、旧预测句柄和旧 level generation 必须被拒绝或按参考规则忽略。
- 客户端报告的伤害/命中不是授权来源；只有权威状态能进入共享复制状态。

## 6. TDD 执行合同

每个任务都按 RED → GREEN → REFACTOR，并保留实际命令和输出：

1. **参考契约测试先行**：从 Cry 源码写出输入/输出与事件顺序；无法运行参考引擎时标为 source-derived golden，不冒充动态 differential。
2. **纯战斗域 RED**：生命边界、死亡、复活、停止开火、失败原子性和事件顺序。
3. **命中适配 RED**：当前射线与回溯、最近命中、自身/死亡目标、视图窗口和非法输入。
4. **协议 RED**：逐字节 golden、全部截断/尾随/非法值、registry phase/可靠性/重复策略。
5. **生产回路 RED**：先证明旧代码只有意图或没有伤害，再实现到两个独立实体经真实 Snowflake 完成开火、命中、扣血、死亡和复制。
6. **恢复与对抗 RED**：重复、乱序、重放、未认证、错误所有者、重连、换关卡、队列/容量耗尽。
7. **回归与变异**：每个关键判断至少一个能杀死对应变异的断言；等价变异写明理由，不以注释替代行为测试。

能构建参考组件时，可增加 Cry 侧 oracle 并做差分运行；构建失败或环境缺失时如实记录，不用 Break 自身输出同时充当期望值和实际值。

## 7. 验证矩阵

最低本机门禁：

- 新增 focused 测试及全部既有 `break_kernel`、武器、预测、World merge、Session 和 core_app 网络回归。
- 普通 Debug、ASan+UBSan（显式 leak 检测）和 TSan 的适用 focused 集合。
- 协议/解码 fuzz smoke；真实 Snowflake loopback 必须实际执行。
- `git diff --check`、命名、目标链接和 release/test-hook 契约。
- 完整普通 CTest；任何既有失败按源码和基线复现分类，不能静默排除。

远端和平台门禁：

- 推送后检查 CI、Windows D3D12、Proton 及本改动触发的其他工作流的实际 run/job。
- Snowflake lane 若因凭证未执行，记 `UNAVAILABLE`；不得计入通过。
- Windows/macOS 实体机、真实硬件 GPU、跨机网络和听测只有实际执行才可关闭对应证据缺口。
- 本切片的即时命中逻辑若只做 headless/loopback，不声称真实画面、跨平台浮点或公网验收。

## 8. 文档交付

本切片实施时同步维护：

- `docs/design/cryengine_parity.md`：当前契约矩阵和证据等级。
- `docs/design/items_weapons.md`：真实武器、命中、伤害、死亡行为及剩余边界。
- `docs/design/online_session_network.md`：新消息、Snowflake 承载和真实网络证据。
- `docs/design/core_app_integration.md`：生产调用顺序、身份和生命周期。
- `docs/Implementation_Status.md`：只记录实际执行结果。
- `docs/cross_engine/missing_capabilities.md`：仅关闭被证据覆盖的缺口。

每份文档区分 source-derived、unit、loopback、native、CI、hardware 和 NOT RUN。旧历史记录保留；当前事实区必须修正为最新行为，不能靠追加互相矛盾的“已完成”语句掩盖旧状态。

## 9. 完成条件与提交纪律

本切片只有在以下条件全部满足时才可标记完成：

- 本文件范围内的即时命中、生命、死亡和复制行为均有有效 RED/GREEN 证据。
- 真实 Snowflake 回路证明非授权客户端不能决定伤害，且合法开火能完成权威状态闭环。
- 所有要求的测试、sanitizer、契约和文档检查通过；没有未解释的 RED、崩溃或 sanitizer 报告。
- 工作树只包含本切片变更，不含当前已有的 `authority_merge` 草稿或其他用户改动。
- 文档与实际源码、测试和远端结果一致。
- 经代码评审处理全部阻塞项后，提交到独立分支；推送后确认远端运行结果。

若任一条件未满足，保持未完成，不推送为“最终完成”。后续切片重复同一流程，不以本切片代替整个 CryENGINE 对齐目标。

## 10. 假设

- 采用仓库已经使用的 CryENGINE v3.1.2 Build 1742，而不是不指定版本的“最新 CryENGINE”。
- 游戏逻辑层 的武器/生命/死亡规则属于本次对照范围；不会错误地要求 CryAction 引擎层提供它从未提供的规则。
- 网络传输直接使用 Snowflake；Break 自有协议和战斗状态机不属于“重写网络传输”。
- 首个实现切片选择即时命中，不把 projectile 等其余战斗能力偷偷并入完成定义。
- 当前已有未提交工作保持原样；正式变更只在独立分支/工作树进行。
