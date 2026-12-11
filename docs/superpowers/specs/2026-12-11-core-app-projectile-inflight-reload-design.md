# core_app 生产在飞弹丸换级设计

日期：2026-12-11

状态：Tasks 1–2 已完成并通过任务级评审；Task 3 首轮全量 3 FAIL、第二轮 1 FAIL，后续同 tick/旧 tick 修正和最终门禁见文末。最终全量已通过（654 PASS + 4 个既有 SKIP + 0 FAIL，377.02 秒），首轮最终 HEAD 合同及 fast-forward 已完成；最终状态提交须在其自身 HEAD 重跑同一合同。范围是真实生产服务端/生产客户端中，首发弹丸仍在飞行时换级，清理旧代镜像且不伪造完成，再由新代完成一发。不是通用取消、自动重连、远端表现或完整 CryENGINE parity 声明。

## 1. 当前事实与目标

当前基线为 `7377329062f4b47af18e6cd9d6392d0065a64e50`。已有真实生产组合的单发和静止后换代证据，但现有 fire-only 会等首发 RETIRE 后才接受换代，无法覆盖在飞路径。

源码与既有直接测试表明：

- 换级销毁旧 runtime 时，Session 以无 projectile 配置 rebaseline，清旧 domain/pending，且不清 Session event 高水位或累计统计；
- 旧 domain 的清槽不执行完成回调，不应产生旧代 DAMAGE/RETIRE；
- 新 kernel/fire sequence 从 0 开始，新代 projectile id 可再从 1 开始；
- 生产 remote 的 receiver rebaseline 清活跃槽、重置代内 projectile 高水位、保留 event 高水位并要求 active=0；
- 旧代迟到事件会因 level/event 高水位而 STALE，生产客户端将其视为协议失败。

当前没有已证实的生产缺陷。本切片先增加真实生产组合验收；如果直接 GREEN，如实记录，不制造修复。

目标：在真实在飞条件下证明旧代无伪造完成、活跃镜像被清除、新代仍能正常命中和退役，且没有新增 session 或 receiver 初始化。

## 2. 方案比较与自动模式决策

### 采用：现有 driver 增加 INFLIGHT=1

复用 `test_core_app_remote_projectile_production.cmake` 的三进程、认证、统计、EOF 和清理逻辑，新增互斥模式 `INFLIGHT=1`。新增 `test_core_app_network_remote_projectile_production_inflight`，使用独立 WORK_DIR 和既有 `core_app_projectile_lifecycle.scenario`。

默认单发和 `RELOAD=1` 静止后换代的命令、scenario、WORK_DIR、事件与统计断言不变。INFLIGHT 与 RELOAD 同时开启必须拒绝。

### 不采用：生产调参或固定 sleep

当前弹速 120、寿命 1 秒，没有 speed/lifetime CLI。不添加测试专用生产调参或 READY 后门，也不用固定 sleep 猜测在飞窗口。

### 不采用：只用直接库测试

已有 Session/store/rebind 直接测试继续保留，但不能替代本次真实生产组合。fire-only 的 decode 只用于调度，生产 receiver trace 才是镜像证据。

自动模式下不暂停提问；持续目标和连续继续指令授权推进该明确切片。无需视觉辅助。

## 3. 确定性的在飞时序

新增 sibling `combat-projectile-fire-only-inflight`，参数形式与现有 fire-only 相同，复用严格参数校验和 dispatch。

1. 完成现有接收端 clock-offset READY、真实 TLS/AUTH-v2、welcome 和初始 25 帧。
2. 用实际 CSNP 等待 `level=1 && frame_id>=450`。这是条件驱动，不使用 sleep 猜时间。
3. 发送 request sequence=1，并要求实际收到 canonical SPAWN(event_id=1,projectile=1,level=1)。只写 socket 不足以证明弹丸存在。
4. 等待 CSNP level=2。若 level 2 在上述 SPAWN 前到达，或 level 1 的任何 RETIRE（IMPACT/BLOCKED/EXPIRED）先到，立即失败。
5. 换级后调用既有 `combat_fire_only_ready()`，从该代首个 frame 重新建立 25 帧基线，不复用 level 1 的 first_frame。
6. 发送 request sequence=2，等待新代 RETIRE(projectile=1,level=2)。decode 仅用于调度，不调用 `projectile_process()`，不创建或应用 receiver。
7. 保持对端 EOF→server runtime_stopped→launcher EOF 的既有顺序，只有两次实际发送都成功才允许正常关闭成功。

现有 `500 level/1500 quit` 不变。frame 450 距换级 50 tick；当前实际场景距离/弹速使到期也在换级之后。若轨迹变化导致提前 RETIRE，必须按真实 trace 修正调度夹具，不得删除在飞或首发存在断言。只有实际证明 tick 预算不足时才新增专用 scenario，不修改共享文件。

## 4. 精确事件与统计

### 权威事件

| event id | 消息 | projectile/transaction | level |
|---|---|---|---|
| 1 | BRPJ SPAWN | projectile 1 | 1 |
| 2 | BRCE SHOT | transaction 1 | 1 |
| 3 | BRPJ SPAWN | projectile 1 | 2 |
| 4 | BRCE SHOT | transaction 1 | 2 |
| 5 | BRCE DAMAGE | transaction 1 | 2 |
| 6 | BRPJ RETIRE/IMPACT | projectile 1 | 2 |

取消本身不分配 event id，不产生旧代 DAMAGE 或 RETIRE。请求去重 sequence 1→2 与新 kernel 的 transaction=1 是不同编号域。

生产接收端 trace 必须依次包含：

```text
spawn event_id=1 projectile=1 level=1 active=1
projectile_rebaseline level=2 active=0
spawn event_id=3 projectile=1 level=2 active=1
retire event_id=6 projectile=1 level=2 active=0
```

最终生产 stats：

- `session=1 level=2 rebased=1 need_full=0 errors=0`；
- applied=acks 且两者至少为 2，snapshot/tick 只要求非零；
- spawned=2、retired=1，active/stale/rejected/overloaded=0；
- projectile_level=2、initializations=1、rebaselines=1。

服务端精确为：

```text
accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0
aspect_errors=0 bind_errors=0 tick_errors=0
projectiles_launched=2 projectile_impacts=1
projectile_blocked=0 projectile_expired=0 projectile_errors=0
projectile_events_sent=6 projectile_send_failed=0
```

六个 BRCE 发送来自首发 SHOT 与第二代 SHOT/DAMAGE，各发给两个连接；六个 BRPJ 发送来自首发 SPAWN 与第二代 SPAWN/RETIRE，同样双份。opened/closed/authenticated/session_welcomes_sent 均为 2。

fire-only 最终为 session=2、fire_sent=2、closed=1、protocol_errors=0、launcher_eof=1，不包含 receiver stats。三进程退出 0 且 port 文件清理。

新增 parity id `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。

## 5. TDD、变异与验证

1. 先添加 INFLIGHT CTest 和精确断言，但暂时调用现有 `combat-projectile-fire-only-reload`。它会正常完成两发并产生旧 RETIRE=4、新 event 5/8、retired=2、impacts=2、events_sent/BRPJ=8/8；新断言必须取得真实行为 RED。不得用 unknown CLI 或构建失败作为 RED。
2. 实现在飞 sibling。若现有生产代码直接 GREEN，如实记录，不伪造生产变更。
3. CI 执行语义先因 workflow 缺新 CTest 而 RED，再把 macOS Snowflake 选择从 35 改为 36 并重跑 GREEN。配置不是远端执行。
4. 至少四项变异，每项精确恢复并重跑 GREEN：
   - receiver rebaseline 不清活跃槽：直接测试和生产 active=0 检查必须 RED；
   - 伪造旧代 RETIRE 或 DAMAGE：无早退/事件编号/统计必须 RED；
   - 跳过 remote projectile rebaseline 或保留代内 projectile 高水位：新代 id=1 必须 STALE/协议失败；
   - 省略 transport 的 combat key 重新 open：第二请求必须被拒绝或收不到 RETIRE。
5. 将既有 `projectile_replica_new_kernel_can_restart_projectile_ids` 的替换 domain 容量从 2 收紧到 1，或加入等价同容量用例，使第二发实际证明旧 pending 槽被释放。不能用生产 capacity 64→0→64 的路径冒充同容量变异证据。

回归现有 production 单发/reload、remote auth/world/projectile、独立普通/drop/lifecycle、hitscan、core_app combat/net transport、combat Session/receiver/replica、registry、公共 C++20 和 CI 执行语义。

新增一个 CTest 后，当前 657 项推导为 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL**；fuzz 仍为 36，macOS Snowflake 为 36。全部以实际输出为准，skip 不计 PASS。

执行全部 fuzz、适用 ASan+UBSan/LSan、直接/canonical TSan、两种 no-tests、完整普通构建、显式 fuzz targets、未过滤 CTest 和仓库合同。真实生产组合的 full-process TSan 在既有本机环境仍为 **NOT RUN（无通过证据）**，不得把新在飞用例写成 TSan PASS。

独立 whole-branch 评审检查首发存在、在飞窗口、无早退、事件/统计可区分性、fire-only 是否越权、直接测试是否证明 pending 释放、旧模式是否不变及证据边界。最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍是祖先时才 fast-forward，核对完整 SHA、Actions 和 PR。

## 6. 明确剩余边界

本切片不交付：

- 同时在飞多发、显式取消协议、自动重连、旧包注入、应用层 ACK/重试或 late-join 历史；
- 通用多人身份、生产客户端 BRCF/BRCE/Aspect 健康、伤害/死亡应用；
- 远端实体/资源/表现、Cry `PostRemoteSpawn()` 或远端 Launch；
- 位置/物理复制、预测/回滚、共享可变权威 World；
- 动态 Cry 差分、跨机、实体平台/GPU 或全进程 Lua/core_app TSan 通过证据。

长期 CryENGINE v3.1.2 Build 1742 精确行为 parity 继续 active。

## 7. Tasks 1–2 实测同步与 Task 3 当前状态

实现提交为 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1`，评审 BASE 为 `eb9119b201d092b772cf93d26eb59d0037fe15bb`，提交 parent 与该 BASE 一致。最终提交恰好包含六个测试/CMake/CI 文件，没有生产源码差异；现有生产行为在新增 INFLIGHT 调度 sibling 后直接通过。Tasks 1–2 任务级评审为 **spec compliant + quality Approved，无 findings**，与下述 Task 3 final whole-branch 结果分开记录。

### 真实拓扑与确定性的实际执行

实际拓扑为生产 core_app 服务端、经 remote launcher 启动的正式 `core_app --connect --world-replication` 生产接收端、独立 `test_core_app_net_client combat-projectile-fire-only-inflight`。复用既有 TLS/AUTH-v2、lifecycle scenario 和 EOF 清理，使用独立 WORK_DIR；原单发/RELOAD 保持且 INFLIGHT/RELOAD 互斥。两个连接共享同一 User 只是受控拓扑，不是通用多人身份。

实际状态机在初始 READY/25 帧后等到 level-1 CSNP `frame_id>=450` 才发 request sequence=1，随后必须收到真实 canonical SPAWN(event=1,projectile=1,level=1) 才允许 level 2；level 2 先到或任何 level-1 RETIRE 先到均失败。level 2 从新首帧建立 25 帧基线，再发 sequence=2 并等第二 RETIRE。fire-only 仅 decode 以调度，不创建或应用 receiver、不调用 `projectile_process()`、不输出 receiver stats；生产 receiver 是唯一接收证据。关闭保持 peer EOF → server `runtime_stopped` → launcher EOF，只有两次实际发送成功才允许正常关闭成功。

### 实际事件、统计与直接证明

生产 receiver 的实际顺序为：

```text
spawn event_id=1 projectile=1 level=1 active=1
projectile_rebaseline level=2 active=0
spawn event_id=3 projectile=1 level=2 active=1
retire event_id=6 projectile=1 level=2 active=0
```

换级没有旧代 RETIRE；旧 domain/pending 清槽不执行完成回调。receiver 清 active 槽、重置代内 projectile 高水位并保留 event 高水位。共享 Session 的事件为 BRPJ SPAWN=1/3、BRCE SHOT=2/4、BRCE DAMAGE=5、BRPJ RETIRE/IMPACT=6；两代新 kernel 的 projectile id/BRCE transaction 都为 1，与 request sequence=1→2 不混用。

生产最终为 `session=1 level=2`、本次 observed `applied=219 acks=219`、rebased=1、need_full/errors=0、spawned/retired=2/1、stale/rejected/overloaded/active=0、projectile level=2、initializations/rebaselines=1/1。219 仅是观测值，断言仍动态捕获 applied/acks 并要求 applied==acks>=2。server 精确为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=6 projectile_send_failed=0`。BRCE/BRPJ 6/6 各为三条对应事件发给两个连接的双份计数。fire-only 为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，有真实 session-2 welcome；三进程均返回 0，port 文件清理由 driver 检查。

直接 `projectile_replica_new_kernel_can_restart_projectile_ids` 将 replacement projectile domain 容量从 2 收紧为 1，第二发仍成功 launch 为 projectile 1，直接证明同容量下旧 pending 槽已释放；加强前直接基线也通过，因此没有生产修复。

### 有效 RED、保留异常与四项变异

Qualifying 行为 RED 暂让 INFLIGHT 选择既有 `combat-projectile-fire-only-reload`。三进程均先返回 0，旧行为实际为 level-1 SPAWN=1/RETIRE=4、level-2 SPAWN=5/RETIRE=8，receiver spawned/retired=2/2，server accepted/events/launched/impacts/BRPJ=2/8/2/2/8，最终由 INFLIGHT receiver stats 断言 RED。证据为 `build-baseline/inflight-evidence/initial-behavioral-red-attempt2.log` 和 `behavioral-red/`；没有用 unknown CLI、构建失败或提前退出代替行为 RED。

更早 `initial-behavioral-red.log`/`initial-attempt-receive-failure/` 虽完成既有 reload 两发，却观察到 fire-only receive failure 而非 clean EOF。该 attempt 被丢弃且 **root cause unestablished at that time（当时根因未确立；后续定位见文末）**，未作为 qualifying RED，没有改代码掩盖，也不声称后来已修复。unchanged RELOAD comparison 通过，同一临时 INFLIGHT→RELOAD dispatch 重跑得到上述有效 RED。CI 合同先因 workflow 缺新测试和 36 计数 RED，更新 35→36 后 GREEN；macOS Snowflake 36 项只是配置，不是远端执行。

四项生产变异均独立 RED、没有修改断言求绿，并经 SHA-256 精确恢复：

1. 删除 receiver rebaseline 的清槽 `memset`：直接 active=0 检查和生产 transition active=0 均 RED，生产残留 active=1；恢复后 INFLIGHT+replica **2/2 GREEN**。
2. 旧代 unbind/clear 额外发布 canonical RETIRE：旧代 event=3 在第二发前被无早退检查拒绝，server 只 accepted=1/events=2/launched=1；随后 receiver SIGPIPE 是 fire-only 退出后的次级现象。恢复后 INFLIGHT **1/1 GREEN**。
3. 保留代内 projectile 高水位：第二代 id=1 STALE，生产 spawned/retired=1/0、stale/errors=1/1；server/fire-only 仍完成第二发。恢复后 INFLIGHT **1/1 GREEN**。
4. 删除 transport unbind/bind 两处 combat key reset：第二请求 rejected，server accepted/rejected=1/1、只有一代 launch，第二 RETIRE RED。恢复后 INFLIGHT **1/1 GREEN**。

最终全部 before-file SHA-256 复核通过且生产 diff 为空。Tasks 1–2 integration/direct **4/4 PASS**，变异恢复后的精确 focused **19/19 PASS**，原始日志为 `initial-green.log` 与 `focused-final.log`；该 19/19 不是 Task 3 focused 复跑。

### 新 parity 与 final-code 门禁

`CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001` 已按实际结果新增，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目，不声明动态 Cry parity。

Task 3 Step 1 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 精确 19 项 focused 复跑 **19/19 PASS（28.61 秒）**，见 `build-baseline/inflight-final/01-focused.log`；fuzz-final **36/36 PASS（6.60 秒）**，见 `build-baseline/inflight-final/02-fuzz.log`。ASan+UBSan/LSan **15/15 PASS（24.71 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/inflight-final/`。

默认和 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 首轮完整 **658** 项实际 **3 FAIL**；修正与复跑证据见文末追加记录。**658 = 654 PASS + 4 个既有 SKIP + 0 FAIL** 仍为 projection，不是实测完成结果，SKIP 不计 PASS。仓库合同、文档 commits、最终 HEAD 三项合同、push/`ls-remote`/Actions/PR 与最终状态交付均为 **PENDING**，Steps 3–6 未完成，不得转记前一切片数字。macOS Snowflake 36 项只是配置，不是远端执行。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界保持 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不写成 PASS，也不外推为全进程 Lua/core_app TSan。长期精确 CryENGINE parity 继续 active。

## 追加：首轮全量失败与有界测试修正（2026-12-11）

首轮未过滤 **658** 项实际以 **3 FAIL** 结束，而非通过：两个 production projectile sibling 的 fire-only 在完整两发后得到非 EOF 接收失败，`prediction_context` 的重连失败。原始日志保存为 `build-baseline/inflight-final/00-full-before-close-fix.log`。先前三项串行通过不能反驳这次并行失败，也没有靠重试到绿交付。

- **弹丸关闭错误**：保留现场 `registered-repro-7.reload.log` 与其三端 trace 证明两次请求、两个 RETIRE、生产 receiver 与 server 精确统计均已完成，最终 `read()` 才返回 Linux `ECONNRESET=104`；同次 server 最终写出 `runtime_stopped`。本地真实 TCP listen/connect/accept 回归由客户端写入服务端未读的一字节，再用 `SO_LINGER(1,0)` 关闭服务端，实际走到同一 `ECONNRESET`，而不是以空 TLS 句柄伪造错误。新增 `receive_errno` 保存 `poll/read` 错误，普通 EOF、`EBADF`、TLS/帧错误及中途重置保持可区分。
- **接受范围**：`combat_fire_only_shutdown_complete()` 仅允许 `server_stopped && receive_errno == ECONNRESET`；只在预期发弹与相应 RETIRE 阶段都完成后的最终关闭等待调用。最终等待先观察到 server `runtime_stopped`，再按原合同等待 launcher EOF。接受的运行另输出 `fire_only_close result=reset_after_runtime_stopped`，不能吞掉中途传输/解码失败。`EBADF` 无论 server 是否停止都拒绝。该修正只改变测试客户端的关闭分类，不改变生产服务端、生产 receiver、wire 或 Snowflake。
- **预测场景终点**：`prediction-registered-28.log` 与保留 trace 中 `opened=2 authenticated=1`、第二个 TLS 已完成但在 CHALLENGE 前 EOF，最后实际 `frame frame=89`，与旧 scenario 的 `90 quit` 相符。新边界要求重连前实际观察到 level-1 `frame=90`，runtime 已停止则立即失败，不使用固定 sleep；scenario 的 quit 延至 1500、该用例 `net-poll-ms=1` 防止客户端完成后空转。输入、载具事件、revision/session/原子拒绝断言均保留。`CORE_APP_TEST_RECONNECT_SERVER_TRACE` 只在该模式设置并在进程结束后清除。
- **RED 证据**：`reset-classification-red.log` 先实际失败于 `fire_only_non_eof_is_never_expected_shutdown`、`fire_only_reset_observed`、`fire_only_reset_requires_stopped_server`；原始诊断同时显示 `EBADF=9` 与真实 `ECONNRESET=104`。`prediction-boundary-red.log` 用旧短场景实际失败于 `prediction_context_reconnect_fixture_boundary`。没有以编译失败充当 RED。
- **修正后证据**：`bounded-close-green.log` 为三用例串行 **3/3 PASS**；`bounded-close-stress.log` 为三用例并行 **60 轮全 PASS**。修正后的 focused **19/19 PASS（24.59 秒）**（`08-focused-after-fix.log`），fuzz **36/36 PASS（6.55 秒）**（`09-fuzz-after-fix.log`），扩展覆盖预测场景的 ASan+UBSan/LSan **16/16 PASS（28.40 秒）**（`04-asan-after-close-fix.log`），无 sanitizer/leak 诊断。TSan 直接 receiver/Session/replica **10/10、36/36、10/10**、canonical remote **1/1 PASS（0.28 秒）**，另编译了修正后的 TSan test client；完整生产 INFLIGHT TSan 仍 NOT RUN。

首轮全量还有过一次 `protocol_errors=1` 的预测报告形态；新边界的 60 轮没有复现它。该记录不单独证明另一个生产缺陷已经修复，也不得把“未复现”写成根因证明。后续未过滤全量、scoped 独立评审、提交与远端收据以最终实际结果为准。临时 `NETDBG` 插桩已移除。

### 同 tick 指纹与旧 tick 活动 World 边界

第二轮完整 **658** 项实际为 **1 FAIL（376.07 秒）**，只有 `prediction_context`；四个既有 SKIP 不计 PASS，见 `13-full-ctest-after-fix.log`。不能写成全量通过或仍在运行。定向复现再次得到 `protocol_errors=1`，所以继续定位而非重试交付。

`prediction-ordering-stress.log` 的实际顺序显示：tick 7 接受指纹 `4548830330211472361`，tick 8 接受 `2802720172251006250`（对应 context tick 9/revision 4），随后另一份 tick 8 权威状态携带 `14271799585024442455`；可用同 effective-tick-9 上下文仍是旧指纹。`character_prediction_flush()` 原先把这个已确认同 tick 的内容更新立即当协议错误。修正仅在 predictor 已存在且 `pending_tick == confirmed_tick` 时保留 pending，直到指纹匹配；不执行无匹配 reconcile，未创建 predictor 的恶意/错误指纹仍立即拒绝。

新增 `character_prediction_same_tick_revision()` 使用真实 `BreakPrediction`、canonical `PhysicsReplayContextHistory` 与不同内容 revision：先要求同 tick 更新保留 pending 且不校正，再追加匹配的同 tick 高 revision，最后才允许 confirmed state 更新。`prediction-same-tick-red.log` 在等待与最终应用两处实际 RED；单条件修正后 `prediction-same-tick-green.log` 的两个真实预测回路 **2/2 PASS**。没有改变服务器状态或公共生产 API。

后续压力还暴露了旧 tick 显式应用被判 STALE：`14-stress-after-fingerprint-fix.log` 与 `15-stress-after-history-fix.log` 都实际 RED。先检查活动 World 再决定，不再凭“旧项缺失”猜测。`16-old-tick-diagnostic.log` 明确为 history_select=OK、old/selected revision=2、相同指纹，但 active_before/active_after=4：旧 revision 2 对活动 revision 4 的 STALE 拒绝是正确的。

测试现在在显式历史应用前调用并检查 `physics_replay_context_world_reset()`，从 fresh World 应用旧 tick，再应用变化 tick，最后仍要求旧 revision 原子拒绝且活动内容不变。`17-stress-after-fingerprint-fix.log` 还证明固定 tick 1 不是合法裁剪后的永久前提：最终按 tick 顺序找到仍保留且早于变化点的真实项，复制其 canonical 字节并检查 old_revision<changed_revision；原有初始真实 body/vehicle 检查、世界内容比较、bounded 64 项历史和后续 stale 拒绝都保留。

曾尝试的 FULL 时重试、改变确认后裁剪时机以及重写 70 项夹具均已完整撤回；交付代码没有这些额外行为。原 `character_prediction_history_pruning()` 的直接 append/70 项/容量断言不变，因此复审指出的“STALE 也可计数”问题随错误重写一并消失。`prediction-fresh-world-green.log` 和最终 `prediction-retained-old-green.log` 分别为两个真实预测回路 **2/2 PASS**；没有修改生产源码、wire、公共 API 或固定 Snowflake。最终压力、全量、独立复审与远端交付仍以各自实际结果为准。


### 最终实测与代码提交定位

追加修正的代码提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`，只含 `test_core_app_net_client.c`、`test_core_app_network.cmake`、`core_app_prediction_context.scenario`。最终普通完整构建与未过滤 CTest 实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**，原始日志为 `build-baseline/inflight-final/20-full-final-code.log`。四个 SKIP 仍是 D3D12 依赖门和三个 core_app NM 能力合同，不计 PASS。最终独立 scoped 复审 **Ready=Yes，零 Critical/Important/Minor**。首轮验证提交 `1523f33649054c2918113fad1d56277909e44304` 的三项最终 HEAD 合同 **3/3 PASS（185.70 秒）**，日志为 `21-final-head-contract-1523f336.log`；已普通 fast-forward 到该完整 SHA，Actions **NOT RUN**、PR=`[]`，没有强推、master 合并或创建 PR。最终状态提交不预写自身 SHA，仍需在其自身 HEAD 重跑同一合同。