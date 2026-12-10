# BRPJ 单上游 Session 接收与镜像应用设计

日期：2026-12-10

状态：Tasks 1–2 实现、whole-branch 独立终审、NULL stats 修复复审及完整本地门禁均已完成，无开放发现。首轮验证提交已 fast-forward 到指定远端分支，最终状态提交不预写自身 SHA。这不是 core_app、客户端实体、远端 Launch 或完整 CryENGINE 完成声明。

## 1. 当前事实与目标

设计基线为 `bb63ac25a10ffe705687b7cc02d8c372173497aa`。已有：

- BRPJ/v1 固定 88 字节 canonical codec 和容量 1..64 的单 owner `BreakProjectileReplicaStore`。
- 默认 registry 的 `0x4023`、v1、88 字节上限、AUTHENTICATED、IDEMPOTENT 定义。
- `BreakCombatSession` 的可选 SPAWN/RETIRE 生产回调和经现有 Snowflake reactor 的显式 publisher。
- `BreakSessionManager` 的 logic-thread handler、认证 phase、registry 校验与 handler-failed 语义。

设计时缺口是收到 BRPJ 后没有专用 handler 把它应用到 store，显式发送和本地镜像互不相连；该缺口现由实现提交 `67b2586b90d438d757f8967466671f73052062b2` 与 `636fad7125f59f0c0207d5a5241196f826bcfdfa` 补齐。

本切片交付一个独立、单上游、单 owner 的 `BreakProjectileSession` 接收库：绑定已认证连接，decode 后调用真实 store，保留 replay/乱序/换代保护，提供只读查询、统计和显式 rebaseline。它是 Snowflake 条件下的生产源码库，但没有生产宿主接线。

不包含 core_app 自动接线、socket loopback、应用层 ACK/重试、客户端预测、远端实体/表现、位置或物理复制、远端 Launch、跨机或实体平台验收。

## 2. 参考与边界

Cry 参考仍固定为：

```text
/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code
```

- `Game/GameDll/Projectile.cpp:242-245`：特定弹丸绑定网络。
- 同文件 `:1292-1335`：出生信息字段。
- 同文件 `:1286-1289`：参考 `PostRemoteSpawn()` 实际调用 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)`。本切片只保存字段，不执行 Launch，也不自行修正实参顺序。
- `Game/GameDll/WeaponSystem.cpp:346-405`：服务端、预测、远端出生职责不同。

BRPJ、event id、level generation、retirement、接收统计和单上游绑定是 Break 设计，不冒充 Cry 原始协议。这里的“幂等 STALE”不是对 Cry aspect 可靠语料的动态证明。

Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制其源码。本对象复用现有 `BreakSessionManager`/`BreakNetReactor` 路径，不另写 socket、重传或连接实现。

## 3. 方案比较

### 采用：独立单上游接收对象并拥有 store

一个新对象拥有 store、manager 绑定和不可重用的上游身份。handler 在 logic 线程同步 decode/apply；成功后调用方通过 const store 查询。固定事件很小，现有 store 已完成排序、容量和生命周期约束，不需要第二个状态模型。

优点是职责清晰、容易验证失败原子性，也不把客户端镜像混进服务端 `BreakCombatSession`。代价是一个对象只服务一个认证上游，core_app 接线留到后续。

### 不采用：多连接共享一个 store

当前没有跨连接共享 World、统一身份或反重放边界。让多个上游写同一 store 会混淆 projectile id、event 高水位和连接换代，不能借本切片暗示共享 live World。

### 不采用：handler 只排队，之后 drain

这会增加固定队列容量、溢出和延迟应用规则。Session 已在 logic 线程调用 handler，store 也是单 owner；额外队列不会自动增加可靠性。若以后需要把表现工作移出网络回调，应另行设计，不在本切片预埋。

## 4. 公共接口与依赖

新增 `network/break_projectile_session.h` 和对应 `.c`，以及独立静态库 `break_projectile_session`。库链接既有 `break_projectile_replica` 与 `break_net`，不修改它们的内部职责。

```c
typedef struct BreakProjectileSession BreakProjectileSession;

typedef struct {
    u32 capacity;          /* 1..BREAK_PROJECTILE_REPLICA_MAX_CAPACITY */
    u64 level_generation;  /* nonzero */
} BreakProjectileSessionConfig;

typedef struct {
    u64 spawned;
    u64 retired;
    u64 stale;
    u64 rejected;
    u64 overloaded;
} BreakProjectileSessionStats;

BreakProjectileSession *break_projectile_session_create(
    const BreakProjectileSessionConfig *config);
BreakProjectileReplicaResult break_projectile_session_destroy(
    BreakProjectileSession *session);
bool break_projectile_session_attach(
    BreakProjectileSession *session, BreakSessionManager *manager);
bool break_projectile_session_open(
    BreakProjectileSession *session, BreakConnectionKey connection);
bool break_projectile_session_close(
    BreakProjectileSession *session, BreakConnectionKey connection);
bool break_projectile_session_rebaseline(
    BreakProjectileSession *session, u64 new_level_generation);
const BreakProjectileReplicaStore *break_projectile_session_store(
    const BreakProjectileSession *session);
BreakProjectileReplicaResult break_projectile_session_last_result(
    const BreakProjectileSession *session);
void break_projectile_session_stats(
    const BreakProjectileSession *session, BreakProjectileSessionStats *out);
```

create 在调用线程创建真实 store，保存该 logic/owner 线程。capacity=0/65、level=0、NULL config 均失败。`destroy(NULL)=OK`；非 owner destroy 返回 REJECTED，不能释放 store 或对象。对象只在 store destroy 成功后释放。

`break_projectile_session_store` 返回 const borrowed 指针，只用于既有 `get`/`active_count` 查询；不公开绕过连接校验的 apply。`last_result` 初始为 OK，NULL session 返回 INVALID。stats 在 NULL out 时无操作，NULL session 时输出全零。

Snowflake 构建中增加新库和 `test_break_projectile_session`；公共 C++20 合同包含新头。无 Snowflake 时不声明已有接收实现，这与其它 Session 目标的既有条件构建方式一致。

## 5. 单上游和生命周期

### attach/open

- attach 只安装 BRPJ handler，并且一个接收对象最多成功一次；NULL、重复 attach 或 registry 不含 BRPJ 时失败。
- attach 不自动打开连接。open 要求 manager 已附加、connection 非零、该 manager 中连接处于 AUTHENTICATED，且对象从未打开过。
- 一个对象终身只允许一次成功 open。close 后即使 key 相同也不得重开，防止 Snowflake 连接槽复用把新上游混入旧高水位。
- 未 open、已 close 或其它 connection 的入站事件一律拒绝，不改变 store。

close 要求匹配的当前 open key；成功后只停止接收，**不清槽、不重置 event/projectile 高水位**。close 的返回值和 stats 不代替网络关闭通知。

### rebaseline

`rebaseline` 调用真实 store 的显式换代：new level 必须非零且不同于当前代，清活跃槽、重置代内 projectile 高水位、保留 event 高水位。成功/失败结果写入 `last_result`，统计不变；它不改变 open/connection 绑定。

新代 projectile id 可以按 store 规则从 1 开始；旧代事件仍因 level 或 event 高水位被拒绝。调用方必须在正确的关卡重建点执行本函数，不能由网络对端任意指定换代。

### destroy 与 manager 顺序

manager 和 handler 是 borrowed。使用方必须先销毁 manager（或保证其永不再次 dispatch），随后仍由原 owner 线程 destroy 接收对象。destroy 不解引用已经销毁的 manager，也不提供隐式 detach。不得让 manager 在接收对象释放后继续调用其 handler。

除明确验证的非 owner destroy 拒绝外，所有 API 都遵循 manager/store 的 owner-thread 约束，不新增锁、线程或原子状态。

## 6. 接收数据流与错误语义

handler 的顺序固定为：

1. 校验对象处于 open、connection 与绑定一致、message 非 NULL；失败记 REJECTED/rejected 并返回 false。
2. 防御性要求 `message_id=0x4023` 且 envelope `protocol_version=1`；若此检查实际执行，失败记 INVALID/rejected 并返回 false。默认 registry 的真实 manager 路径会先拒绝错误 envelope version 和 over-limit payload，这些输入不会进入 handler。
3. 用既有 `break_projectile_replica_decode` 解码；任何长度、内部 magic/version、kind、retirement、非有限向量或非 canonical 字段错误均记 INVALID/rejected 并返回 false。
4. 调用真实 `break_projectile_replica_apply`，把结果写入 `last_result`。
5. OK：按 kind 增加 spawned/retired 并返回 true。
6. STALE：增加 stale 并返回 true，视为不重复生效的幂等结果；不能推进 store 或伪造 spawned/retired。
7. OVERLOAD：增加 overloaded 并返回 false；不得覆盖旧槽，也不增加 rejected。
8. 其它 store 失败：增加 rejected 并返回 false。

必须区分四层结果。相同 transport sequence 的重发由 manager 的 IDEMPOTENT 机制在 handler 前吞掉，不增加 receiver stale；新 sequence 携带重复/旧 event 才进入真实 store 并得到 STALE。已通过 registry 和 phase 的畸形 canonical payload 在 handler decoder 处 INVALID/rejected；registry 的 89 字节 over-limit、错误 envelope version 以及 NEW phase 的输入则在 handler 前拒绝，receiver 的 last_result/stats 均不变。实测后两类 registry 输入令 manager 为 INVALID/CLOSING，phase 输入为 PHASE_REJECTED。

stale 包含重复 event、乱序/旧 event、错误/旧 level、退役未知 id 或已退役 id；本切片不把它们虚报成精确传输重复计数。返回 true 只表示接收层已接受新效果，或已安全处理一个无新效果的 STALE 事件，不表示 STALE 刚写入状态。

`BreakSessionManager` 对已认证连接上的 handler false 记录 HANDLER_FAILED 且保持连接打开；调用方可根据 rejected/overloaded 统计决定是否断开。registry/phase 在 handler 之前拒绝的消息不会增加本对象统计。没有新增自动 close、ACK 或重试。

publisher 的 outbound queue 接受、receiver 的 handler true 和远端 World/实体/表现提交是三个不同概念：第一个不代表对端收到，第二个只代表上述 OK/STALE 接收语义，第三个并未实现。不得把 adapter-event handler 测试写成 socket loopback 或 remote presentation。

合法 RETIRE 的 owner/host/weapon/向量保持零，不能因为接收方知道 shooter 就补填。只有实际 OK 的 SPAWN 才可由 `get` 查询；RETIRE OK 后该 id 查询为 STALE，失败不改变查询结果。

## 7. TDD 与对抗验证

新增真实 manager + 真实 store 的直接测试，不用 mock 替代 codec 或 Session。至少覆盖：

1. create 参数域、attach/open/close 状态、非认证/未打开/错误连接拒绝，以及不可重开。
2. 合法 SPAWN 的逐字段保留、active_count/get、合法 RETIRE 后的 STALE 查询和统计。
3. 同 event/projectile 重放、较低 event、未知/重复 RETIRE 均不修改镜像；区分 transport 相同 sequence 被 manager 吞掉与新 sequence 携带重复事件进入 STALE。
4. 全截断、尾随、错误 envelope version、内部 magic/version/kind/flags、NaN/Inf、非 canonical retire 的错误分层和失败原子性。
5. capacity=1 时第二个不同弹丸 OVERLOAD，不覆盖已有记录；退役释放容量后新 id 可接受。
6. 显式换代后旧代无效，新代 event 必须继续递增且 projectile id 可重开；非法/相同代失败不清状态。
7. 非 owner destroy 返回 REJECTED 且不释放，主线程随后仍能查询/destroy。
8. manager 先销毁、接收对象后销毁的所有权顺序，NULL/重复 close 和 stats/last_result 边界。

缺公共 API 时先编译/链接 RED；加入只返回 OK/空状态的兼容桩后必须再产生行为 RED。生产实现后，至少临时验证：错误连接被接受、STALE 重复写入、满容量覆盖、换代重置 event 高水位、非 owner destroy 仍释放、RETIRE 被补 owner。每项实际 RED，精确恢复并重跑。

既有 Session 35/35、BRPJ 10/10、全部 fuzz 和 core_app 回路必须保持通过。新增一个 CTest 时，若其它注册不变，推导总数为 **653 = 649 PASS + 4 SKIP + 0 FAIL**；以实际输出为准，skip 不计 PASS。不得把 handler 单测写成 socket loopback 或 peer 实体已创建。

实际实现证据：Task 1 提交 `67b2586b90d438d757f8967466671f73052062b2` 交付公共 API、真实 store 所有权和单上游生命周期；Task 2 提交 `636fad7125f59f0c0207d5a5241196f826bcfdfa` 交付真实 decode/apply。Task 2 最终直接 receiver 套件为 **10/10**，既有 replica 为 **10/10**，指定 focused CTest 为 **5/5（0.02 秒）**；`test_public_api_cpp20` 是一个 compile/link/run CTest，不另计内部 case 数。

六项要求的行为变异——接受错误连接、把 STALE 计成新 SPAWN、满容量覆盖 slot 0、换代清 event 高水位、非 owner destroy 仍释放、RETIRE decode 后补 owner——均实际 RED，并在精确恢复后回到 10/10；临时 store 变异未进入提交。88 种截断与七种非 canonical 变异共 95 次均得到 handler INVALID/rejected，且镜像不变；相同 transport sequence 的重放不到达 receiver，改换 sequence 的重复 event 才计 STALE。

Task 3 实测补齐最终本地证据：focused **11/11**（23.25 秒）、全部 fuzz **36/36**（6.65 秒）、ASan+UBSan/LSan **6/6**（0.04 秒），无 sanitizer 诊断；TSan receiver **10/10**、Session **35/35**、BRPJ **10/10**。完整普通构建与显式 fuzz target 成功；未过滤 CTest 实测 **653 项 = 649 PASS + 4 个既有条件 SKIP + 0 FAIL**，总耗时 **372.79 秒**，门禁链退出码为 0。no-tests `core_app` 在全量前后均构建成功，仓库合同 **3/3**（3.56 秒）。这仍是 Linux 本机的库级/全量证据，不是 socket/core_app、动态参考、跨机或实体平台验收。首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同实测 **3/3 PASS**（176.77 秒），远端由 `bb63ac25a10ffe705687b7cc02d8c372173497aa` fast-forward 到该提交。首轮 Actions 查询为空、PR 为 `[]`，CI 为 NOT RUN。最终状态提交不自引用其 SHA，其合同与最终完整 SHA 由实际命令输出和交付回复确认。

## 8. 完整门禁与交付

- 构建/运行新 receiver、Session、BRPJ、registry、BRCE、core_app combat/net transport、公共 C++20 和 CI 执行语义 focused 集合。
- 全部 fuzz、no-tests `core_app`、适用 ASan+UBSan/LSan 与 TSan 直接库测试；不外推为全进程 Lua/core_app TSan。
- 完整普通构建、显式 fuzz target、未过滤 CTest、仓库合同和 `git diff --check`。
- 独立评审检查认证/连接绑定、store 所有权、失败原子性、重放/换代、handler false 语义、测试是否假绿和文档是否夸大。
- 更新 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、`missing_capabilities.md`、`Implementation_Status.md` 和本规格/计划。
- 新 parity id 为 `CRY-NETWORK-PROJECTILE-RECEIVE-001`，只允许 source-derived + unit + real Session/store handler 证据。没有实际 socket/core_app/远端表现证据就不得增加对应标签。
- 对最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍是祖先时才 fast-forward 推送，核对完整 SHA、Actions 和 PR，不强推、不合入 master。

## 9. 后续分解

1. core_app 服务端 `emit_projectile` 与独立测试客户端 receiver/store 的真实 Snowflake socket loopback。
2. 连接关闭、重连和关卡重建时的接收对象/store 所有权接线。
3. 只读远端实体/表现映射，以及位置/物理复制、校正与客户端预测。
4. 远端 Launch、完整弹药类型、动态 Cry 差分、跨机和实体平台验收。

这些后续不属于本切片完成范围，长期 CryENGINE parity 继续 active。

## 10. 自动模式决策记录

- 用户持续目标与连续继续指令授权推进当前最大网络缺口；自动模式下不暂停等待额外问题或选项。
- 选择单上游接收对象，因为现有 Session 已在 owner logic 线程分派，store 已有明确容量/重放/换代语义，无需再引入共享状态或队列。
- 无需视觉辅助；本设计是协议、生命周期和错误语义，没有视觉选择。
- 保留现有外部管理 `.worktrees/cryengine-projectile-remote` detached HEAD，不移动原 worktree、不改写已推送历史。
