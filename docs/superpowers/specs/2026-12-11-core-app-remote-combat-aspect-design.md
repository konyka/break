# 生产 core_app 战斗 Aspect 与 BRCE 收敛设计

日期：2026-12-11

状态：书面规格待复核；不是实现或完成声明。唯一实施范围是正式 `core_app --connect` 对当前 core_app combat Aspect 的接收、只读健康/flags 投影及其与既有 BRCE 镜像的有序收敛证据。生产 BRCF、通用 Aspect、远端 Actor 实际表现和完整 CryENGINE parity 不在本切片内。

## 1. 基线、目标和证据边界

长期目标仍是逐项接近 **CryENGINE v3.1.2 Build 1742** 的可观察行为。每个切片分别经过设计、TDD、评审、验证和交付；本切片不能完成整个长期目标。

设计时 Break HEAD 与 `origin/cryengine-behavior-parity` 均为 `9cf0398b407e5418d73554e0d36a35edfffa915f`。工作树继续是 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote` 的既有 detached linked worktree，不改其它 worktree。

网络直接使用 `/home/timeshift/opensource/snowflake`，固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。不复制、修改或重写 Snowflake，不放宽 pin 校验，不清理其已有未跟踪内容。

上一 BRCE 切片已交付正式生产客户端的只读 SHOT/DAMAGE/DEATH/REVIVE 镜像、最新事件幂等、错误矩阵和换代。本切片新增的是第二条状态观察通道及其收敛证据，不重写上一切片状态机，也不把独立测试客户端的 AspectPeer 当成生产能力。

本设计阶段只读检查源码、文档、git 和远端状态；没有执行本切片产品测试，也不继承上一切片的全量数字作为本切片新证据。

## 2. 已核实的现状

### 2.1 生产服务端和现有接收库

- `core_app_combat.c::runtime_write_aspect` 在权威事件时把目标健康写入 Aspect 7（I32），把 dead bit 写入 Aspect 8（U32 bit0），其它 flags 位为零。
- 服务端在 combat bind 时初始化两个对象的健康/flags，并在现有 AOI/aspect tick 中发送 BRFG/v1 承载的 BRA1 记录。生产 `--aspect-replication --combat` 回路已经产生真实 Aspect 流量。
- `BreakAspectStore` 已有严格 schema、固定 handle adopt、BRA1 baseline/dirty/destroy/dormant apply、记录 epoch/hash 和 stale/conflict 检查。
- `BreakAspectSession` 已有真实 `BreakReplicationSessionBridge`、单上游 open、owner drain 和 applied/rejected/drained 统计。handler 只重组并排 completion，drain 才 apply。
- store 内部已有 `record_epoch`，但公开 API 只有本地写入用途的 `break_aspect_object_revision()`；二者不能混用。严格判断一次 drain 是否更新了目标记录需要新增只读 record-epoch getter，而不是读取本地 revision 或修改 wire。
- `test_core_app_net_client` 的 `AspectPeer` 已能独立重组/应用 Aspect，但它不是正式 remote 宿主。

### 2.2 正式 remote 的当前边界

- `CoreAppRemoteClient` 目前拥有 World、独立 projectile manager/receiver 和以值拥有的 `CoreAppRemoteCombatMirror`，没有 Aspect manager/session/store。
- `remote_dispatch()` 当前处理 CSNP、BRCE、BRPJ、BRWD 和 clock，没有 `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT` 的生产 Aspect 分支。
- BRCE 镜像只接受固定 User/Chaser 持久身份；健康来自 DAMAGE/DEATH/REVIVE，SHOT 不写健康。最新完全相同事件只增加 duplicate 诊断。
- CSNP 换代现按 World→projectile→combat 的顺序执行，combat 健康失效；同代不换基线，旧代拒绝。
- 现有三个生产 projectile 组合已经有正式生产客户端和独立 fire-only 触发端，可以扩展真实 Aspect 接收与最终一致断言，而不新增第二套生产服务端。

### 2.3 Cry 参考职责

参考根目录为 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code`。

- `Game/GameDll/Player.cpp:3411-3513,3853-3864`：`SetHealth` 标记 `ASPECT_HEALTH`，`CPlayer::NetSerialize` 序列化健康。
- `Game/GameDll/Player.h:350-357`：`ASPECT_HEALTH` 使用 `eEA_GameServerStatic`。
- `Game/GameDll/Actor.cpp:3416-3430,3474-3480`：远端死亡由 `ClKill`/`ClSimpleKill` 进入 `NetKill`/`NetSimpleKill`。
- `Game/GameDll/WeaponClientServer.cpp:134-164,499-504`：远端 `ClShoot` 消费射击表现，客户端不授予伤害。

这些只提供权威职责和状态/通知分离的参考。Break 的 Aspect 7/8、BRCE、schema hash、record epoch、本地 envelope sequence、DTO 和收敛统计不是 Cry 原始协议。参考引擎动态差分仍为 NOT RUN。

## 3. 方案比较与选择

### 采用：独立 Aspect receiver + 只读收敛投影

正式 remote 拥有一个独立、惰性的 Aspect manager/session/store。复用既有 `BreakAspectSession` 和 `BreakAspectStore`，把 BRA1 观察投影为单独的健康/flags 状态，再与 BRCE 当前健康比较。BRCE 与 Aspect 不互相覆盖。

优点是保留两条通道的真实语义，能用目标 record epoch 和实际 envelope sequence 排除旧状态误判，并不需要修改 Snowflake 或 Aspect wire。代价是明确管理第二套本地 dispatch 适配和增加一个窄只读 getter。

### 不采用：Aspect 直接覆盖 BRCE 健康

旧 Aspect 记录可能晚于当前 BRCE 健康完成，直接覆盖会回滚新状态；换代时 BRA1 又没有 level 字段，不能安全地把所有到达记录都归入新代。这种合并会制造假一致性。

### 不采用：只接收存储，不定义收敛

该方案只能证明 receiver 存在，不能证明健康/死亡状态与 BRCE 最终一致，也无法发现跳过 Aspect 写回或错误目标投影等回归。

### 不采用：本切片同时实现生产 BRCF

生产 remote 当前没有本地输入/权威 Actor 回路。BRCF 需要单独设计输入来源、请求序号、view tick、origin/direction、预测和换代表达，不能藏进 Aspect receiver 切片。

自动模式下不调用提问工具；连续继续指令用于推进已展示的推荐方案。书面规格仍须复核后才能编写实施计划。本设计是协议和状态关系，不需要视觉辅助。

## 4. 组件、所有权与惰性初始化

### 4.1 独立 Aspect 接收对象

新增应用私有 `CoreAppRemoteAspectReceiver`，集中拥有：

- 一个固定 8-schema 的 `BreakAspectStore`；
- 已 adopt 的固定 handle 1/1 User 和 2/1 Chaser；
- 一个 `BreakAspectSession` 及其 receive-only bridge；
- 一个独立 `BreakSessionManager`，仅作为已经认证 socket envelope 的本地 registry/phase/dispatch 适配；
- 当前目标 Aspect 投影和接收诊断。

它不与 projectile manager 共享对象或销毁顺序，不创建额外 socket，不执行第二次密码学认证。两个本地 manager 只是同一真实上游在不同协议处理器中的独立适配状态。

World-only 客户端没有 BRFG 时不得分配 Aspect receiver。首个合法非零 CSNP 之前的 BRFG 返回 REJECTED、增加一次协议错误并进入现有 failed 状态，不创建 receiver。

### 4.2 初始化和 schema 准入

首次 CSNP 后的 BRFG 按以下顺序处理：

1. 校验 outer `BREAK_REPLICATION_WIRE_VERSION` 并严格解码一个 BRFG；失败为 INVALID、一次协议错误。
2. 创建固定 8-schema store，注册既有 aspect 1..6 及 combat 7=I32、8=U32，adopt handle 1/1 和 2/1，并取得 canonical schema hash。
3. 要求 `fragment.base_id == break_aspect_schema_hash(store)`。不匹配为 INVALID、一次协议错误，清掉尚未接收业务状态的半成品，不保留 pseudo-initialized receiver。
4. 创建 receive-only Aspect session/bridge 和独立 manager，以 welcome session id 作为 opaque connection key；完成 bind/begin_auth/auth_succeeded 适配，注册 0x4009 handler 并 open 单上游。
5. 任一步资源失败按实际所有权反向清理，返回 OOM/FAILED，不伪装成对端协议错误。只有完整成功才增加 initialization 计数。
6. 将真实 envelope 以同步 borrowed payload 经 manager adapter 送入 bridge；不直接调用 store apply，不增加第二套网络队列。

当前只接受上述 combat 8-schema。非 combat Aspect schema 在本切片中是不支持且明确拒绝的输入，不能继续静默忽略后声称成功；World-only 和既有 World BRWD 路径不受影响。通用 Aspect schema 协商不在本切片内。

### 4.3 销毁和 run 边界

销毁时先销毁 Aspect manager，使 handler 不再可被分派；再销毁 Aspect session/bridge，最后销毁 store。随后才执行既有 projectile/World/TLS/socket 清理。无 receiver、半初始化和正常 receiver 都必须安全。

target-limited `core_app_remote_run` 返回不 close/reset receiver。现有 remote 没有 reconnect API，本切片不新增自动重连或跨连接历史迁移。

## 5. record epoch、目标投影与接收顺序

### 5.1 只读 record-epoch getter

在既有 `break_online_aspect.h/.c` 增加：

```c
u64 break_aspect_object_record_epoch(const BreakAspectStore *store,
                                     BreakOnlineHandle object);
```

它只返回该对象当前已应用的 BRA1 `record_epoch`；NULL、非 owner、未知/退休身份返回 0。不得返回本地 `revision`、encoder epoch 或当前时间，也不得修改 store。

直接测试至少覆盖：初始为 0；baseline apply 后为实际 epoch；相同内容同 epoch 幂等不前进；新 epoch 前进；旧/conflict 输入不变；destroy/dormant 的新 epoch 可观察；未知 handle 和 NULL 返回 0。既有公共 C++20 头合同继续通过。

### 5.2 单 completion drain

每个真实 BRFG envelope 经 manager 后，owner 以 `break_aspect_session_drain(session,1)` 逐条 drain，并在下一次网络读取前排空本次产生的 completion；正常单片至多产生一条 completion，固定容量提供有界上限。这样当前 envelope sequence 不会错配给更早遗留的记录。不用一次大批量掩盖后续拒绝：

1. drain 前后读取目标 record epoch 和 session stats；
2. 若 rejected 增加，返回 REJECTED、一次协议错误并进入 failed；不得更新公开 Aspect 投影或收敛状态；
3. 若没有 drained/applied 变化，不修改目标投影；
4. 若 applied 增加但目标 record epoch 未变，说明是 User、相同旧记录或其它不更新目标的有效记录，只更新通用接收统计；
5. 只有目标 record epoch 实际前进，才读取 Chaser 的 Aspect 7/8 并把完成本次输入的真实 envelope sequence 记录为观察顺序；
6. 每次 drain 都 release 内部 completion 所有权由既有 session 管理，不保留 borrowed envelope payload。

目标 active mask 不包含 7 和 8、或任一 typed get 失败时，投影为 invalid，不保留旧健康冒充新状态。该状态可能等待后续记录，不因“尚未完整”单独判协议错误。

DORMANT/DESTROY 的新 epoch 同样会使旧健康失效；只有后续包含有效 7/8 的记录才能重新建立投影。相同 record epoch 的相同记录不重复产生业务变化或收敛 trace。

### 5.3 公开 Aspect 状态

新增只读值 DTO 和查询，至少包含：

```c
typedef struct CoreAppRemoteAspectState {
    u64 target;
    u64 record_epoch;
    u64 observed_sequence;
    i32 health;
    u32 flags;
    u32 valid;
} CoreAppRemoteAspectState;

bool core_app_remote_aspect_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteAspectState *out);
```

已知固定 target 在没有有效 7/8 时仍返回 true、valid=0 并保留 target；未知 id、NULL client/out 返回 false，非 NULL out 先清零。没有可变 store 指针或公开写入口。

`CoreAppRemoteStats` 只在尾部追加真实字段，具体字段顺序在实施计划中固定，至少覆盖：

- receiver initialization、applied/rejected/drained packets、duplicate fragments、pending bytes/completions；
- 当前 Aspect target、record epoch、observed sequence、health、flags、valid；
- 最新实际 BRCE 健康事件的 envelope sequence；
- 当前 `combat_aspect_converged` 和 false→true 收敛次数。

无 receiver 或无有效目标记录时，公开 Aspect target/health/flags/valid 和 converged 为零；诊断高水位/累计统计是否保留按“连接生命周期累计、当前代有效状态分离”的原则记录，不能用清零统计掩盖历史。

## 6. BRCE/Aspect 收敛合同

### 6.1 不互相改写

BRCE 镜像是既有事件结果；Aspect 投影是最新目标状态观察。两者都只有服务端权威来源，但客户端不在二者之间执行写入、伤害计算、死亡命令或回滚。

- 新接受的 DAMAGE/DEATH/REVIVE 记录该 BRCE envelope sequence；SHOT 和相同事件重放不推进健康顺序。
- Aspect 只保存 health、原始 flags、record epoch 和完成 sequence。
- 暂时不一致不能覆盖较新的 BRCE，也不能被当作网络 malformed。它表示当前尚未收敛，后续合法 Aspect 记录可以完成收敛。

### 6.2 converged 的充分条件

只有全部满足才可令 `combat_aspect_converged=1`：

1. BRCE 当前代 target 健康有效；
2. 当前 Aspect target/health/flags 有效；
3. Aspect observed sequence 不等于 0，BRCE health sequence 不等于 0，且 Aspect sequence **严格大于**最新 BRCE health sequence；两种消息不能共用同一 envelope sequence，因此相等也不能证明随后完成；
4. 两边 health 完全相等；
5. Aspect flags 只有 bit0，且 `flags.bit0` 与 BRCE dead 完全一致。

这是当前有序 TLS/TCP 连接上的**完成接收顺序**，不是 Aspect 自带 level、发送端因果时间戳或公网乱序证明。若 Aspect 在最新健康事件之前完成，即使值碰巧相等也不能仅凭旧记录宣布当前事件收敛；必须有新的目标记录。

未知 flags 位保留在原始 flags 中，使 converged=0；不把未知位静默掩掉后宣称一致。健康暂时不匹配同样只令 converged=0，不增加协议错误。wire、registry、bridge、schema 或 BRA1 apply 错误则按错误矩阵失败，不能与正常未收敛混淆。

### 6.3 收敛 trace 与统计

只有实际目标 Aspect 投影变化、BRCE 健康变化或换代时才写相应诊断。至少提供：

- `network_client_aspect`：target、record epoch、observed sequence、health、flags、valid 和当前 converged；
- 既有 BRCE trace 可追加当前 converged，或另写明确的收敛状态变化行；
- `network_client_combat_aspect_rebaseline`：新 level、Aspect valid=0、converged=0。

`combat_aspect_convergences` 只计算 false→true 边沿；持续匹配的新记录不得反复增加。trace 写失败仍按 post-commit fatal，保留已提交观察，不增加协议错误。

公开 stats/query 不得返回测试预期硬编码值。无 receiver 的既有 remote auth/world 和 canonical BRCE-only 测试在新增字段上必须保持零，旧字段和既有断言不改变。

### 6.4 换代

严格更高 CSNP 在既有 World/projectile/combat rebaseline 成功后执行 Aspect 收敛失效，再更新 accepted level/pending replay：

- 清当前 Aspect 健康/flags 有效位和 converged，清最新 BRCE 健康 sequence；
- 保留 Aspect bridge/store、其 record/delta 高水位、目标 record epoch 诊断和连接生命周期累计计数；
- 不调用 bridge rebaseline 来重新允许旧 delta，不重用一次性上游；
- 新代 Aspect 记录可在新代 BRCE 健康前建立投影，但 converged 必须仍为 0；只有后续满足顺序和值条件才重新收敛；
- 同代 CSNP 不重复失效，旧 CSNP 保持 STALE。

World/projectile/combat/Aspect 不声称跨资源原子事务；中途失败进入 terminal failed，不能回滚伪装。

## 7. 错误矩阵

| 输入/状态 | 结果 | 公开投影与收敛 |
|---|---|---|
| 首个合法 CSNP 前 BRFG | REJECTED，一次协议错误 | 不创建 receiver，全部零 |
| 错误 BRFG outer version/截断/非法 fragment | INVALID，一次协议错误 | 不变 |
| 非 combat 8-schema/base mismatch | INVALID，一次协议错误 | 不保留半初始化 receiver，业务状态零 |
| 非认证 manager 相位、adapter false、bridge 拒绝 | INVALID，一次协议错误 | 不变 |
| BRA1 schema/decode/apply/stale/conflict 拒绝 | REJECTED，一次协议错误 | 不变，target 旧值不冒充新值 |
| 合法但不更新 Chaser 的记录 | OK，只更新通用统计 | 不改变目标投影或制造收敛 |
| 合法但缺 7/8、DORMANT/DESTROY | OK，当前目标投影 invalid | converged=0 |
| 合法 health/flags 但值暂不匹配或有未知 flags | OK | 保留观察，converged=0，无协议错误 |
| 合法且满足全部顺序/值条件 | OK | converged=1，边沿计数一次 |
| 提交后的 trace 写失败 | FAILED，无协议错误 | 保留已提交状态 |

协议错误只能在实际处理错误的一层计一次。初始化 OOM/FAILED 与对端 INVALID/REJECTED 不得混淆。被拒绝的 BRA1 不得更新公开投影；terminal 后的内部资源只供销毁，不继续作为有效输入源。

## 8. TDD 实施分解

### Task 1：record epoch 与无 socket 收敛状态机

1. 先为 `break_aspect_object_record_epoch()` 写直接 RED，覆盖实际 BRA1 apply、幂等、stale/conflict、dormant、未知身份和 C++20 头。
2. 为 Aspect DTO/统计投影写直接测试：目标 record epoch 不变时不更新，目标前进才更新；缺字段失效、sequence 顺序、health/flags 匹配、未知位、false→true 边沿和换代失效。
3. 用实际 store/session/manager handler 覆盖初始化和失败原子性，不需要 socket；不得直接写公开投影制造成功。
4. 每项先取得行为 RED，再最小实现 GREEN；失败前后逐字段比较公开状态。

### Task 2：真实生产 CLI 与生产组合

1. 扩展 canonical peer，以真实 Aspect source store、canonical `break_aspect_encode_with_epoch` 和 BRFG fragmenter 产生记录，不手写 BRA1 业务字节。
2. 新增独立 `test_core_app_network_remote_combat_aspect`，保留原 BRCE-only CTest。至少覆盖：
   - CSNP 前 Aspect 拒绝；
   - schema/base mismatch 拒绝；
   - 真实分片乱序和相同片重复；
   - BRCE DAMAGE 后目标 Aspect 收敛；
   - Aspect 暂时 health=92 导致未收敛，随后 93 再收敛；
   - canonical DEATH/REVIVE 的 flags/健康收敛；
   - level 2 失效、只有 BRCE 时尚未收敛、目标 Aspect 后再次收敛；
   - clock reply 只作有序处理屏障，不是 Aspect ACK。
3. 正式生产 CLI 仍是实际接收宿主；组件 driver 用于区分 REJECTED/INVALID 和查询内部状态，不把组件结果冒充 CLI。
4. 加强既有生产单发、quiescent reload、inflight 三回路：最终 BRCE/Aspect health=93、dead/flags=0、converged=1；reload/inflight 必须实际观察 level 2 的失效与再次收敛，不能只有最终值碰巧相等。
5. fire-only 若需等待，使用有界读取生产 trace 的完成屏障，不把该观察当作生产接收证据，不使用固定 sleep 或无界等待。服务端/fire-only 的权威行为和旧事件断言保持。
6. 在生产仍忽略 Aspect 时取得真实行为 RED，再最小实现到 GREEN。至少对跳过 Aspect dispatch、忽略目标 record epoch、删除顺序门槛、换代保留 converged 做独立变异，精确恢复并重跑。

### Task 3：评审、完整门禁和交付

1. 同步 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、实现状态和缺口文档；新增独立 parity id `CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`，不回溯升级旧 BRCE 条目。
2. 任务级规格/质量评审和 whole-branch 独立评审均须关闭全部 findings。canonical DEATH/REVIVE 仍不是生产服务端 DEATH/REVIVE。
3. 重跑直接/focused、原 remote auth/world/combat、三个生产组合、Aspect/Session/wire/registry/C++20、全部 fuzz、适用 ASan+UBSan/LSan 和 TSan、两种 no-tests、完整构建和未过滤 CTest。
4. 记录实际 total/PASS/SKIP/FAIL 和时间；SKIP 不计 PASS。生产全进程 Lua/core_app TSan 继续 NOT RUN，macOS 选择配置不等于远端执行。
5. 独立提交规格、计划、实现和验证文档；在验证提交和最终状态提交上分别重跑 crash-build/contract-compat/CTest-config。
6. 只有干净工作树、评审无开放问题且所有要求的验证通过，才普通 fast-forward 到 `origin/cryengine-behavior-parity`。不强推、不合入 master、不清理其它 worktree；核对完整 SHA、Actions 和 PR，空 Actions 为 NOT RUN。

## 9. 明确不关闭的缺口

本切片即使完成也不交付或证明：

- 生产 BRCF 输入、客户端开火/预测/回滚；
- 通用 Aspect schema 协商、通用多人/NPC/跨 World 身份、自动重连；
- BRCE 与 Aspect 相互覆盖的单一可变 Actor，远端实体/资源/动画/布娃娃/音频/真实死亡画面；
- Aspect 自带 level、跨机器因果关系、UDP reliable-unordered 或公网验收；
- 真实生产服务端到生产客户端的 DEATH/REVIVE 新证据；本切片规划的对应证据仍是 canonical peer；
- 动态 Cry 差分、实体 Windows/macOS、真实 GPU、全进程 Lua/core_app TSan。

长期精确 CryENGINE v3.1.2 Build 1742 parity 继续保持 active。
