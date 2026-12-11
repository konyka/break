# 生产 core_app 战斗 Aspect 与 BRCE 收敛设计

日期：2026-12-11

状态：whole-branch 最终评审及一轮修复已完成，Task 3 Steps 2–3 的 fresh focused/fuzz/no-tests/sanitizer/完整构建与未过滤全量门禁已取得实际结果；首轮命名合同 RED 经单行文档修正和覆盖 GREEN 后，完整复跑通过。Step 4 的验证提交、逐 HEAD 合同和必要复跑由 Task 3 report 按实际执行记录；Step 5 首轮普通 fast-forward 已完成，Step 6 的最终状态提交仍须 fresh 合同并由 controller 完成最终推送。本切片只关闭正式 `core_app --connect` 对当前 core_app combat Aspect 的接收、只读健康/flags 投影及其与既有 BRCE 镜像的有序收敛缺口。生产 BRCF、通用 Aspect/身份、远端 Actor 实际表现和完整 CryENGINE parity 不在本切片内。

## 1. 基线、目标和证据边界

长期目标仍是逐项接近 **CryENGINE v3.1.2 Build 1742** 的可观察行为。每个切片分别经过设计、TDD、评审、验证和交付；本切片不能完成整个长期目标。

设计时 Break HEAD 与 `origin/cryengine-behavior-parity` 均为 `9cf0398b407e5418d73554e0d36a35edfffa915f`。工作树继续是 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote` 的既有 detached linked worktree，不改其它 worktree。

网络直接使用 `/home/timeshift/opensource/snowflake`，固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。不复制、修改或重写 Snowflake，不放宽 pin 校验，不清理其已有未跟踪内容。

上一 BRCE 切片已交付正式生产客户端的只读 SHOT/DAMAGE/DEATH/REVIVE 镜像、最新事件幂等、错误矩阵和换代。本切片新增的是第二条状态观察通道及其收敛证据，不重写上一切片状态机，也不把独立测试客户端的 AspectPeer 当成生产能力。

本设计阶段只读检查源码、文档、git 和远端状态；没有执行本切片产品测试，也不继承上一切片的全量数字作为本切片新证据。

## 2. 已核实的现状

本节保留设计时的实现前基线；其中“目前/没有”等表述不描述 Tasks 1–2 后的当前能力。实际实现与证据以 §10 为准。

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
- `Game/GameDll/Player.h:350-357`：`ASPECT_HEALTH` 使用服务端静态 Aspect 类型。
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

## 10. Tasks 1–2 实现事实快照（2026-12-11）

本节转录实际任务报告、当前源码与指定原始日志，不是 Task 3 的新测试运行。文档同步基线为 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce`。Snowflake 仍为 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，没有修改。

### 10.1 提交与当前结论

- 设计提交为 `dc3bdf1cf63332f5e8cfbdc6facb77348b175a81`，计划提交为 `3eee894fb9f0bdb6534623c7dc05b1d8a6d319a4`。
- Task 1 实现为 `48ab8edd3238e59a2e372012d25f7c250ee88d02`（`feat(core_app): add remote combat aspect receiver`）。计划容量校正为 `8108073ec288a4415a1c780f3818253a5d020123`（`docs(network): correct aspect store slot capacity`）。
- Task 2 实现为 `796b1ece81a9766d018857b5e706c43281c88059`（`feat(core_app): converge combat aspect replication`）；其评审回归修复为 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce`（`fix(core_app): gate aspect on initial snapshot delivery`），没有 amend 前一个提交。
- 在首版文档快照时点，正式生产客户端“当前 combat Aspect 完全不接收/不能与 BRCE 收敛”的缺口据以下 focused 证据标为已实现，Task 3 评审和门禁尚待执行。最终评审、fresh 门禁和验证提交事务见 §11；不继承旧切片的 660 项或远端结果。

### 10.2 独立 receiver 的实际所有权与状态关系

`CoreAppRemoteClient` 现拥有独立 `CoreAppRemoteAspectReceiver *aspect`。receiver 集中拥有一个固定 8-schema `BreakAspectStore`、一个 receive-only `BreakAspectSession`/bridge，以及一个独立 `BreakSessionManager`。它不创建额外 socket，不执行第二次密码学认证；welcome session id 只作本地 manager 的 opaque connection key，bind/begin_auth/auth_succeeded 只是已认证 TLS/AUTH-v2 envelope 的 dispatch 适配。

store 是 **3 slots、两个逻辑复制对象**：保留既有生产布局的 index 0，再 adopt User `{1,1}` 和 Chaser `{2,1}`。两槽无法容纳 handle index 2，因此 Task 1 报告的容量 concern 由三槽实现和 `8108073e` 的计划校正解决，不是把两对象误配成两槽。schema 1/2/6 为 U32，3/4/5 为 F32，7 为 I32 健康，8 为 U32 flags。当前只接受这组 combat 8-schema，首片 `base_id` 必须等于 canonical schema hash；其它 schema/base mismatch 明确 INVALID。World-only 路径不分配 receiver，首个合法非零 CSNP 之前的 BRFG 为 REJECTED、一个协议错误，不留下业务状态或半初始化 receiver。

每个真实 BRFG envelope 以同步 borrowed payload 经 manager→bridge→completion 路径处理，生产宿主不直接调用 store apply。owner 以 `break_aspect_session_drain(session,1)` 逐条 drain，并排空当前输入产生的 completion；adapter false/bridge rejected 增量为 INVALID，session rejected-packet 增量为 REJECTED。公开投影只在目标 record epoch 前进时更新。

新增 `break_aspect_object_record_epoch()` 返回已应用 BRA1 的 `record_epoch`，不是本地写入使用的 `break_aspect_object_revision()`、encoder epoch 或时间。只有目标 epoch 实际前进才把当前 envelope sequence 记为 `observed_sequence` 并重读 Aspect 7/8；User-only、相同记录和 duplicate 不移动目标投影。缺 7/8、typed get 失败、DORMANT/DESTROY 都使健康/flags/valid 失效，不保留旧健康冒充新记录。

BRCE 与 Aspect 不互相覆盖。只有新提交的 BRCE DAMAGE/DEATH/REVIVE 推进 `combat_health_sequence`；SHOT 和最新事件完全相同重放不推进。收敛必须同时满足：BRCE 当前代健康有效、Aspect 有效、target/health 相同、两个 sequence 非零且 **Aspect observed sequence 严格大于最新 BRCE health sequence**、flags 不含 bit0 以外位且 bit0 与 BRCE dead 相同。相等或倒退 sequence 不算收敛；未知 flags 位保留并令 converged=0。暂时 health/flags 不匹配不是 malformed，也不增加协议错误。`combat_aspect_convergences` 只计算 false→true 边沿，持续匹配不重复计数。

严格更高 CSNP 在成功的 World→projectile→combat rebaseline 后清当前 Aspect health/flags/valid、BRCE health sequence 和 converged，再提交 accepted level/pending replay；同代 CSNP 不重复失效，旧代保持 STALE。receiver bridge/store、record/delta 高水位、目标 record-epoch/observed-sequence 诊断和连接生命周期累计计数保留；不得借换代重新允许旧 delta，也没有 Aspect bridge rebaseline。target-limited run 不 close/reset receiver。销毁按 **manager→session/bridge→store**，并在 projectile/World/TLS/socket 清理前执行；NULL、半初始化和正常 receiver 都安全。

### 10.3 初始 CSNP 的 per-slot 生产门控与评审修复

`796b1ece` 最初以 transport-wide newly-welcomed one-pump skip 避免真实服务端在 CSNP 前发 BRFG。Task 2 评审发现两个实际问题：初始 CSNP 在 pop 后若 encode/send 失败，下一 pump 仍可先发 BRFG；另一个 peer 的 welcome 还会抑制或合并既有 peer 的 Aspect 更新。`b0db0936` 删除该全局 skip，改为每连接槽位 `aspect_initial_csnp_sent[]`：

- 只有该槽真实 CSNP encode 成功且 `break_net_reactor_send(...CORE_APP_SNAPSHOT_MESSAGE_ID...)` 返回 `BREAK_NET_SEND_OK` 后才置位；OVERLOAD、encode failure、CLOSED 和其它失败保持 false。
- `net_aspect_sync_sendable()` 同时要求同一槽的 open/live/welcome 和此 flag；slot release/add 清零，slot move 随同一 live connection 转移。level advancement 不清初始接受边界，不增加 BRFG buffering，也不放宽 receiver 的 pre-CSNP 拒绝。

三个真实回归在旧实现上均先 RED：实际 reactor send OVERLOAD 后的恢复 pump 出现 `snapshot=1 brfg=2 brfg_before_snapshot=1`；真实 `core_app_snapshot_encode()` 零容量失败得到同一早期 BRFG；第二 session welcome 时既有 peer 的新 BRFG 被抑制。最终 RED 为 **167 passed、3 failed、170 total**，见 `task2-review1-red-03.log`。修复后 `test_core_app_net_transport` **1/1 PASS（7.22 秒）**，最终原 12 项加 transport/network Aspect/network combat 三项为 **15/15 PASS（24.56 秒）**，见 `task2-review1-final-green.log`。早期夹具的级联 segfault、 synthetic identity 和多余空 pump 期望均只作为夹具修正历史，没有计为额外产品 RED。

### 10.4 RED/GREEN、夹具和 focused 证据

Task 1 的可编译桩取得两类 qualifying RED：`test_break_online_aspect` 在合法 epoch-1 baseline 后 getter 仍为 0，汇总 **12 passed、1 failed、13 total**；`test_core_app_remote_aspect` 的合法 baseline 无 valid projection 且合法收敛为 false，汇总 **0 passed、12 failed assertions、8 total cases**。缺 target、漏 include、指针调用和未使用变量等构建/夹具错误没有冒充行为 RED。两槽 source fixture 改为生产三槽；复用 wrong-base wire buffer、错误的零 DTO stats 类型和指向已死栈 packet 的 borrowed fragment descriptors 分别修正，其中 `encoded_packet` 在 fixture 中存活至 descriptors 使用结束。最终实现直接 **13/13** 与 **8/8 PASS**，六项 focused CTest **6/6 PASS（0.02 秒）**，原三项 focused 基线 **3/3 PASS（0.38 秒）**。

Task 2 的 CI 配置先因 workflow 缺两个新测试且计数不是 39 而 RED，补齐后 **1/1 PASS（0.02 秒）**；这只是 macOS Snowflake 选择配置，不是远端执行。旧生产宿主的真实 canonical RED 为 `expected six target projections, got 0`，真实单发 RED 为既有 SHOT/DAMAGE 成功但最终 stats 没有新增 Aspect/convergence 字段。公共 query 定义缺失的 link RED 另记，不混入这两个行为 RED。

宿主接线后，canonical 首轮已产生六次正确投影和五次边沿，仅因夹具把故意的 epoch-2 Aspect 92/BRCE 93 mismatch 错写为相等而 RED；随后拆成独立精确列表 `Aspect 93,92,93,0,100,93` 与 `BRCE 93,93,93,0,100,93`，保留 converged `1,0,1,1,1,1` 和每个严格 sequence 比较。真实生产初次 focused 另暴露 pre-CSNP BRFG，最终先由 one-pump 调度修正、再由 §10.3 的 per-slot 评审修复关闭。rebaseline trace 改为读取实际 post-invalidate valid，不用硬编码零掩盖回归。

Task 2 实现提交后的精确 12 项 focused 为 **12/12 PASS（5.61 秒）**；评审修复后的 15 项为上述 **15/15 PASS（24.56 秒）**，二者不合并。原 `test_core_app_network_aspect` 的精确两初始记录/value 与 `test_core_app_network_combat` reload 断言未削弱，并分别通过。

证据按拓扑分开：

1. **直接/source-derived + unit/focused**：真实 store/session/manager/canonical encoder 覆盖 epoch、幂等、stale/conflict、DORMANT/DESTROY、缺字段、User/duplicate 隔离、严格 predicate、invalidate/reproject、NULL/unknown/retired 和 C++20 公共头。这里不是 socket 或生产 CLI 证据。
2. **real production-client/canonical-test-peer Linux loopback**：正式 `core_app --connect` 接收真实 BRFG/BRA1，覆盖乱序/重复分片、health 92 暂时不匹配、DEATH/REVIVE 的 health/flags 收敛、level 2 失效和再收敛。最终 canonical applied/rejected/drained=`6/0/6`、duplicate=1、pending=0、epoch=6、observed=25、BRCE health sequence=23、health=93/flags=0/valid=1/converged=1、false→true=5。clock reply 只是有序处理屏障，不是 Aspect ACK。**这里的 DEATH/REVIVE 不是生产服务端 DEATH/REVIVE。** early/schema 的真实 CLI=2 与组件结果分层记录；trace-failure 仅为组件证据。
3. **real core_app production-server/production-client Linux loopback**：单发/reload/inflight 三进程组合均最终 target=4294967298、health=93、flags=0、valid=1、converged=1，rejected/pending=0。实际 applied/drained、epoch、Aspect seq > BRCE seq、边沿分别为 single `2920/2920, 2828, 6535>552, 1`，reload `2900/2900, 2810, 6551>2183, 2`，inflight `2910/2910, 2819, 6515>2190, 1`。reload/inflight 还观察 level-2 invalid→新 BRCE→再收敛。fire-only 仅以有界 30 秒完整行 trace 读取作屏障，不创建 receiver，不是接收证据。生产服务端此处只证明 SHOT/DAMAGE。

### 10.5 五项定向变异

每项只改一处，保存 SHA-256，取得行为 RED，精确反向恢复并运行覆盖 GREEN；没有 checkout/reset 恢复或最终变异残留。

1. 跳过 BRFG Aspect dispatch：canonical+真实单发 **0/2**，恢复后 **2/2**。
2. 把目标 epoch `>` 改为 `>=`：User/duplicate 错移 observed sequence，直接 RED，恢复后 **1/1**。
3. 把严格 sequence `>` 改为 `<=`：直接 predicate 与 canonical **0/2**，恢复后 **2/2**。
4. invalidate 保留 health/flags/valid：直接+canonical+真实 reload **0/3**，恢复后 **3/3**。
5. 忽略 BRA1 rejected-packet delta：非法记录不再 REJECTED，直接 RED，恢复后 **1/1**。

### 10.6 新 parity、deferred Minor 与 Task 3 边界

新增独立 **`CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`**，不回溯升级；旧 BRCE、BRPJ 和其它条目证据保持原状。canonical DEATH/REVIVE、生产 SHOT/DAMAGE、组件 trace-failure 的证据归属不得合并。

首版快照保留的 **deferred Minor** 已由 `b7fe43812181f6bca0ae60ad797724b4335a5222` 的真实 `PlatformThread` 非 owner 查询覆盖关闭：epoch 1 后 worker 读到 0，join 后 owner 的 epoch=1、本地 revision=0、值=93 均不变。该新增覆盖针对既有 guard，直接 PASS，不伪造 bug-fix RED。agent-793 的 scoped 复审将此项与本地 OOM/FAILED 误分类修复均标为 **ADDRESSED**，无新破坏，原 Minor 已关闭。

当前 combat Aspect 接收/收敛的最终评审与本地门禁实测见 §11；这些结果不等于远端交付。macOS Snowflake 选择配置为 **39**，远端 macOS **NOT RUN**。生产三进程 full-process Lua/core_app TSan **NOT RUN**，未为制造失败而运行。生产 BRCF、通用 Aspect schema/身份、自动重连、远端 Actor 实体/资源/动画/布娃娃/音频/死亡表现和动态 Cry 继续开放，长期精确 CryENGINE parity 保持 active。


## 11. 最终评审、修复与 fresh 门禁（2026-12-11）

最终代码为 `b7fe43812181f6bca0ae60ad797724b4335a5222`。agent-793 首轮发现本地 OOM/FAILED 被误计为 peer protocol error（Important）及非 owner record-epoch 直接覆盖缺失（delivery-blocking Minor）。修复把协议错误计数限定为 peer INVALID/REJECTED，本地 OOM/FAILED 原样传播并保持 sticky FAILED；真实 `PlatformThread` 覆盖既有非 owner guard。scoped 复审将两项均标为 **ADDRESSED**，无新破坏，deferred Minor 关闭，无开放 findings。

`aspect_open_oom`/`aspect_open_failed` 是真实 TLS/AUTH-v2 组件 driver 在 receiver-open 边界执行的一次性**本地结果注入**，分别得到 first=OOM/FAILED、rerun=FAILED、protocol_errors=0、零业务状态和零业务 trace。它们不是实际 allocator exhaustion，也不是生产 CLI fault injection。非 owner 覆盖是既有正确语义的直接 PASS，不是伪造的 bug-fix RED。

fresh 证据根为 `build-baseline/task3-final-b7fe438-20261211-202816/`、`build-combat-asan/task3-final-b7fe438-20261211-202816/`、`build-combat-tsan/task3-final-b7fe438-20261211-202816/`。实际结果：

- 精确 focused **15/15 PASS（24.58 秒）**；全部 fuzz-label **36/36 PASS（6.55 秒）**；默认和 Snowflake-enabled no-tests `core_app` 均构建通过。
- ASan+UBSan/LSan **22/22 PASS（26.49 秒）**，显式 `detect_leaks=1`，无 sanitizer/leak 诊断。TSan 直接 receiver/online Aspect/Aspect Session/projectile Session/combat Session/replica 为 **8/8、13/13、12/12、10/10、36/36、10/10**，canonical remote-combat-Aspect **1/1 PASS（0.54 秒）**，无 TSan 诊断。
- 两个 sanitizer 初次多目标构建均在自动 regeneration 后因旧调用尚无新 direct target 规则而 exit 2；target/CTest 注册检查、标准重配置和未改目标列表的恢复构建均留档。它们是配置转换，不是行为 RED，未修改源码或测试。
- 完整普通构建与全部 **29 个显式 fuzz targets** 构建通过。首轮未过滤 **662 = 657 执行 PASS + 4 SKIP + 1 FAIL（373.20 秒）**，唯一失败为规格中外部枚举字面量触发中性命名合同。只改该文档措辞后，覆盖 **1/1 GREEN（3.56 秒）**，完整复跑 **662 = 658 执行 PASS + 4 个既有 SKIP + 0 FAIL（370.31 秒）**。两轮不合并，SKIP 不计 PASS。
- 全量后默认 no-tests 复建通过；仓库 naming/source-encoding/CI semantics **3/3 PASS（3.56 秒）**。逐项命令、输出和日志路径见 Task 3 report。

Step 4 采用实际提交→该精确 HEAD 三项合同→若记录结果改变文档 HEAD 则重跑的事务；每个完整 SHA 和实际输出写入 Task 3 report，不预写。首轮 Step 5 已普通 fast-forward：远端 `origin/cryengine-behavior-parity` 从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`，post-push `ls-remote` 精确一致；Actions 无行，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建。无强推或 master 合并。

Step 6 的本地最终状态文件只记录上述首轮收据，不包含本提交自身 SHA，也不声称该提交已推送。该精确新 HEAD 必须重新通过三项合同，再由 controller 普通 fast-forward 并以 `ls-remote` 确认；最终完整 SHA 只由 controller 的最终远端输出/回复记录，Step 6 在此之前保持 PENDING。macOS Snowflake **39** 仅配置，远端 macOS NOT RUN；生产三进程 full-process Lua/core_app TSan NOT RUN。BRCF、通用身份/schema、远端表现、动态 Cry 和其它 §9 非目标保持开放，长期精确 CryENGINE parity 继续 active。
