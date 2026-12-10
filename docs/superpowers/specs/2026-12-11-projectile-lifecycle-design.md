# BRPJ 真实换代与重连生命周期设计

日期：2026-12-11

状态：Tasks 1–3 已实现并取得真实 Linux loopback/focused 与本地完整门禁证据；首轮验证提交已 fast-forward 交付。最终状态提交按事务重跑最终 HEAD 合同后再推送，不在文档内自引用自身 SHA。只覆盖独立测试客户端中的真实 core_app 换关卡与重连，不是完整生产客户端、远端实体或完整 CryENGINE 完成声明。

## 1. 当前事实与目标

实现前基线为 `8e46db1165c85f7505e0124ccbf1513258e4268b`。core_app 已在 projectile 模式实际发布 BRPJ，独立 `test_core_app_net_client` 已把真实 TLS/AUTH-v2 socket envelope 经真实 manager/receiver/store 应用。普通和 drop 回路分别验证 16/16 与 21/21 次 SPAWN/RETIRE。

该基线的真实测试客户端仍缺两项接线：

- 新 level 快照只替换本地 snapshot，没有调用 receiver 的显式 rebaseline。
- 重连没有真实 projectile 场景证明旧 manager/receiver 被销毁、新 welcome 得到新对象。

本切片新增一条专用真实生命周期回路，不改变原两条战斗报告：

1. 换关卡快照驱动真实 receiver rebaseline，保留 event 高水位并允许新代 projectile id 从 1 开始。
2. 重连时销毁旧 manager/receiver，以新 welcome 的 session id 创建新对象，不重用一次性 open 状态。
3. 统计跨重连正确累计，旧活跃镜像不混入新对象。

不覆盖在飞弹丸的中途取消、跨连接旧包重放、远端实体/表现、位置/物理复制、预测或远端 Launch。

## 2. 参考与范围边界

Cry 参考仍固定 v3.1.2 Build 1742：

- `Game/GameDll/Projectile.cpp:625-653`：出生时的位置、方向和继承速度。
- 同文件 `:1286-1335`：远端 spawn info 与 `PostRemoteSpawn()`。
- `Game/GameDll/WeaponSystem.cpp:346-405`：服务端/远端职责。

本切片只验证 Break 的接收生命周期。Cry 的资源/实体类、完整关卡重建和远端 Launch 不因这项回路被视为一致。`PostRemoteSpawn()` 的实际参数顺序仍留给后续 Launch 切片。

Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；复用现有 core_app/reactor/raw TLS/Session manager，不修改或复制源码。

## 3. 方案比较

### 采用：新增专用生命周期 CTest

新 `combat_projectile_lifecycle` MODE 使用独立客户端 `combat-projectile-lifecycle` 和专用 scenario。原普通/drop 场景的精确计数、测试名和报告不变。公共快照处理只新增必要的 rebaseline 接线，原场景没有 level 变化时行为不变。

优点是能明确区分新代、重连和统计基数，失败日志不与旧场景混淆。代价是增加一个真实回路 CTest 和一个小 scenario 文件。

### 不采用：直接单元调用 rebaseline

现有直接测试已经证明 store 换代本身；重复这一步不能证明真实快照、Session 生命周期或重连。不把它冒充真实回路。

### 不采用：同时修改原普通/drop 报告

在原场景加入重连会改变既有精确战斗统计，降低问题定位清晰度，也没有必要。本切片通过新场景扩展而不弱化旧断言。

## 4. 真实换关卡接线

`combat_process` 收到一个通过 shape 校验的新 snapshot 时，如果当前已启用 receiver 且 `next.level_generation != client->snapshot.level_generation`：

1. 在覆盖当前 snapshot 前调用 `break_projectile_session_rebaseline(receiver,next.level_generation)`。
2. 失败时增加 protocol_errors 并立即返回，不把失败代写成当前有效状态。
3. 成功后清 `has_last_spawn`、使 `has_last_request=false`，保留客户端观察到的全局 event 高水位。
4. 增加实际 `replica_rebaselines` 计数，随后才允许 `client->snapshot=next` 的既有流程。
5. 同 level 快照不调用 rebaseline，不清请求状态或统计。

真实 store 因而清活跃槽、重置代内 projectile 高水位、保留 event 高水位。新代 SPAWN 可再次使用 projectile id=1，但 event id 必须继续大于之前所有 BRPJ/BRCE 事件。

本专用场景在首个弹丸序列已完成、active=0 后换关卡；不宣称覆盖在飞弹丸的中途取消。若在飞弹丸存在，当前 Session 的既有换代清理和 receiver 规则仍需后续独立场景验收。

## 5. 真实重连与新 receiver

实际重连按以下顺序执行：

1. 完成当前弹丸并确认 active=0，保存旧 session id 和 event 高水位。
2. 先关闭实际 raw socket。
3. `projectile_receiver_disconnect` 读取旧 receiver 的真实 stats，把 spawned/retired 加入 `replica_spawned_base` 和 `replica_retired_base`，只累计一次；随后先清 request/spawn 有效标志，再销毁旧 manager，最后由原 owner 销毁旧 receiver。销毁结果经 `check` 影响测试退出。
4. 清 `has_snapshot` 和 `health_valid`，使旧快照/旧健康不能满足新连接的等待；保留全局 event 高水位、战斗累计值和统计 base。
5. 用真实 `client_open`/`client_auth` 建立新 TLS/AUTH-v2 连接，必须重新取得新初始快照/健康和新 session welcome。
6. 确认新 welcome 的 session id 非零且不同于旧 id，用它创建并打开新的 manager/receiver，使用当前 level 和容量 64。
7. 只有 attach、bind、AUTHENTICATED 和一次性 open 全部成功才重新设置 `expect_replicas=true`，清 request/spawn 有效标志并增加实际 receiver 初始化计数。

不得在旧对象 close 后重开，不得复用旧 manager 的 connection key，也不得把旧 store 的活跃状态带入新 receiver。新连接的 store 初始 active=0。

本切片证明的是实际新连接与新对象生命周期，不声称跨连接旧包重放保护已经验证；没有伪造服务端旧包注入。

`projectile_replicas_done` 和报告总数使用：

```text
total_spawned = replica_spawned_base + current_stats.spawned
total_retired = replica_retired_base + current_stats.retired
```

stale/rejected/overloaded 仍必须为零，active_count 必须为零。base 只能在实际重连断开时累计，普通换关卡或最终清理不得重复累计。

## 6. 专用场景与精确结果

新增 `engine/tests/data/core_app_projectile_lifecycle.scenario`：

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
1 key w 1
500 level
1500 quit
```

CTest `test_core_app_network_combat_projectile_lifecycle` 使用真实 core_app projectile 参数、TLS fixture 和该 scenario。客户端使用原普通 projectile 的 7 点伤害/15 次致死序列，之后追加：

1. 在原序列完成且 active=0 后等待 level=2 并完成 rebaseline；scenario 保留 tick 500 换级，随后再等待 25 个实际 fixture frames。
2. 以全局唯一 request sequence=17 发射新代第一发；其 projectile id/BRCE shot transaction=1，健康 100→93，无新增 DEATH；receiver 累计总数为 17/17，active=0。
3. 真实重连并创建新 receiver，初始 active=0。
4. 以全局唯一 request sequence=18 再发射一发；新 kernel 的 projectile id/BRCE shot transaction=2，健康 93→86，无新增 DEATH；累计总数为 18/18，active=0。

request sequence 只用于全局请求去重；projectile id 与 BRCE SHOT transaction 来自新 kernel 的 `shot.fire.sequence`，换代后为 1→2，不能与 request sequence 混为同一编号。

实际 Linux loopback 最终报告：

```text
accepted=18
duplicates=1
damage_events=17
death_events=1
health=86
dead=0
delayed_hits=17
quiet_frames=1
protocol_errors=0
projectile_spawned=18
projectile_retired=18
projectile_stale=0
projectile_rejected=0
projectile_overloaded=0
projectile_active=0
projectile_rebaselines=1
projectile_initializations=2
```

生产服务端实际为 `accepted=18 rejected=0 duplicates=1 events_sent=36 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=18 projectile_impacts=18 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=36 projectile_send_failed=0`。两个真实 welcome 对应两个不同的非零 session。原普通/drop 测试的 16/21 计数不变。

新报告字段必须来自真实 rebaseline/初始化计数，不能在 client 或 driver 中硬编码伪造。driver 同时核对客户端和服务端字段，并保留真实双进程退出、TLS/AUTH-v2、session welcome 和离线 non-network trace 比较。

## 7. TDD、变异与完整门禁

先添加新 client mode、scenario、CTest 和精确报告/driver 断言。公共 snapshot 最初不做 rebaseline，新代 BRPJ 应在真实 store 中返回 STALE，专用回路因此实际 RED。不能把未知 CLI 或构建错误当成行为 RED。

随后实现快照 rebaseline、统计基数和真实重连，使新回路 GREEN。至少执行两项生产路径变异：

1. 跳过 snapshot 上的 receiver rebaseline：新代事件 STALE/协议错误，必须 RED。
2. 重连时复用旧 receiver/manager 或不销毁旧对象：一次性 open/连接绑定必须使回路 RED，且不能留下泄漏。

每项精确恢复后 GREEN。原普通/drop 回路、hitscan、receiver/Session 直接测试不得回归。

完整验证：

- 新生命周期回路、原普通/drop、hitscan、receiver、Session、registry、core_app combat/net transport、公共 C++20 与 CI 执行语义。
- 全部 fuzz、no-tests `core_app`、适用 ASan+UBSan/LSan（含新真实回路）和 TSan 直接库测试。
- 完整普通构建、显式 fuzz target、未过滤 CTest、仓库合同与 `git diff --check`。
- 新增一个 CTest 后实测 **654 = 650 PASS + 4 个既有 SKIP + 0 FAIL（375.29 秒）**，fuzz 为 **36/36 PASS（6.61 秒）**；skip 不计 PASS。命名、源码编码和 CI 执行语义合同 **3/3 PASS（3.51 秒）**。

独立 whole-branch 评审检查换代调用时机、event 高水位、一次性 open、统计基数、重连所有权、报告是否真实，以及是否把本切片误写为在飞取消、跨连接反重放或完整生产客户端。

最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍是祖先时才 fast-forward 推送，核对完整 SHA、Actions 和 PR，不强推、不合入 master。

### 当前实现与证据（2026-12-11）

计划提交为 `44de7936`；实现提交为 `949f408f3870cfefa07ecad950f3bb9a846e5077` 和 `07057c8ae93d0c2247280784d46aaa2db5b50567`。后者让统计查询失败直接形成失败诊断，不再把 base 与无效 sentinel 包装成正常总数；成功报告仍严格使用 base+current。

实现者最初观察到真实新代 STALE RED，但未保留原始 STALE 行，不能补写为现存日志证据。parent 随后以受控变异重新取得并保存原始日志：CI selection、跳过 rebaseline、保留旧 receiver 三项均 RED，精确恢复后均 GREEN；日志位于本机 `build-baseline/projectile-lifecycle-tdd/`，是未提交的构建产物，不是新增测试。任务阶段 focused 证据为 implementer 报告的计划精确 regex **11/11 PASS**，以及 parent 的生命周期 **1/1 PASS** 和上述受控恢复；最终 parent focused 为 **13/13 PASS（24.00 秒）**。

规格评审在 Minor 修正后为 **SPEC PASS**，质量评审在 Minor 修正后为 **QUALITY PASS**；whole-branch 独立评审为 **WHOLE-BRANCH PASS**，无 Critical/Important，唯一 Minor 的 event 高水位归属措辞已修正并确认 ADDRESSED。macOS Snowflake workflow 选择式现配置 **32** 项，只有注册覆盖证据，没有远端 macOS 执行。parent 已实测 focused **13/13 PASS（24.00 秒）**、全部 **36/36** fuzz（6.61 秒）、ASan+UBSan/LSan **9/9 PASS（23.78 秒）** 和直接库 TSan receiver/Session/replica **10/10、35/35、10/10**，no-tests `core_app` 构建通过。完整未过滤 CTest 实测 **654 项 = 650 PASS + 4 SKIP + 0 FAIL（375.29 秒）**，完整普通构建、显式 fuzz targets、全量前后的 no-tests 构建与仓库合同 **3/3（3.51 秒）** 均通过；首轮验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD **3/3** 合同实测通过（176.39 秒），推送前远端仍是祖先且工作区干净，随后已 fast-forward 到该完整 SHA。Actions 为空，CI **NOT RUN**；PR 为 `[]`。最终状态提交不预写自身 SHA，其合同和最终推送由事务末尾的实际输出确认。直接 TSan 不外推为全进程 Lua/core_app TSan。

## 8. 后续分解

1. 在飞弹丸中途换级、连接中断与资源/实体类清理。
2. 正式生产客户端的 receiver/store 生命周期与只读远端实体/表现。
3. 位置/物理状态复制、校正、预测与完整远端 Launch。
4. 动态 Cry 差分、跨机、实体平台与真实 GPU 验收。
5. 跨连接旧包重放注入与全进程 Lua/core_app TSan。

这些后续不属于本切片完成范围；长期精确 CryENGINE v3.1.2 Build 1742 parity 仍未完成并继续 active。

## 9. 自动模式决策记录

- 用户持续目标与连续继续指令授权推进真实生命周期回路；自动模式下不暂停等待额外选项或确认。
- 新专用 CTest 保留原战斗场景的精确统计，同时提供明确的新代和重连证据。
- 无需视觉辅助；本设计是状态与所有权约束，没有视觉选择。
- 保留现有外部管理 `.worktrees/cryengine-projectile-remote` detached HEAD，不移动原 worktree、不改写已推送历史。
