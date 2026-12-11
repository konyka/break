# core_app 生产 BRPJ 组合换代设计

日期：2026-12-11

状态：Tasks 1–2 已按 TDD 实现，任务级评审为 spec compliant + quality Approved 且无 findings；Task 3 Steps 1–5 已完成，whole-branch 独立评审 **Ready=Yes** 且 zero Critical/Important/Minor，本地完整门禁和首轮 fast-forward 远端交付已有实际收据。Step 6 正在执行最终状态事务。范围是同一真实生产服务端、生产接收端和独立 fire-only 端之间的两代两发回路；不覆盖在飞取消、重连、远端表现或完整 CryENGINE 完成。

## 1. 当前事实与目标

当前基线为 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f`。真实生产组合已证明双连接共享 User 的一发非致死弹丸，但现有 scenario 不换级。独立客户端已有换代证据，canonical 对端也驱动过生产 receiver 换代，不能替代这次真实生产服务端到生产客户端的组合换代。

源码审查表明当前生产机制已经具备：

- core_app 换级替换 kernel/projectile system，保留持久 Aspect 身份并 rebaseline Session；
- transport 对仍存活的两个 combat key 重新 open；
- 新 kernel 的 `fire_sequence` 从 0 开始，故新代首发 projectile id=1；
- Session event 高水位与统计不清零；
- 生产 remote 在严格更高 CSNP 上 rebaseline World 和 projectile receiver；
- receiver 清活跃槽和代内 projectile 高水位、保留 event 高水位。

因此本切片先添加真实验收，不假定必须修改生产代码。若实际测试暴露缺陷，再按根因最小修复；不得为制造 RED 故意破坏正确生产实现。

目标是证明：level 1 一发完整完成后换到 level 2，同一连接再完成一发，两个 projectile id 都是 1，event id 持续递增，World 和 projectile 最终都到 level 2，且没有新 session/receiver。

## 2. 方案比较与自动模式决策

### 采用：独立 reload CTest，复用现有 driver

给 `test_core_app_remote_projectile_production.cmake` 增加可选 `RELOAD=1`，默认仍执行现有单发路径。新增 `test_core_app_network_remote_projectile_production_reload`，使用独立的 WORK_DIR 和既有 `core_app_projectile_lifecycle.scenario`。

优点是复用三进程、精确统计、退出和 EOF 检查，同时保留原单发 CTest 的名称、scenario、work dir 和断言。新增分支只包含换代差异，不复制第二套网络驱动。

### 不采用：把单发 CTest 改成两发

直接改变原测试会丢失原单发基线并混淆其计数，不提供额外能力，因此拒绝。

### 不采用：只用 canonical 对端或独立客户端

这两类既有证据不回溯升级，也不冒充本次真实生产组合。不得拼接不同拓扑来宣称本回路已通过。

自动模式下不暂停提问；持续目标和连续继续指令授权推进这个明确切片。无需视觉辅助。

## 3. fire-only 双发 sibling 模式

新增 `combat-projectile-fire-only-reload`，CLI 参数与当前 fire-only 完全相同，原模式不变：

```text
test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only-reload SERVER_TRACE RECEIVER_SESSION [--trace PATH]
```

状态流：

1. 复用接收端 `network_clock_offset ... samples=4` READY 条件、真实 TLS/AUTH-v2、welcome、level 1 的初始 CSNP 和 25 个实际 fixture frames。
2. 确认初始 level=1，用既有 `combat_aim()`/canonical BRCF/`combat_send()` 发送 request sequence=1。
3. 等待本连接收到 canonical BRPJ RETIRE(projectile=1,level=1)。只用 `break_projectile_replica_decode()` 判断完成时序，不调用 `projectile_process()`，不创建 manager/store/receiver，不应用事件或生成 receiver 统计。
4. 如果 level 2 先于上述 RETIRE 到达，立即失败；不得把该情况变成在飞取消测试。
5. 用 snapshot-only 循环等待 CSNP level=2。收到该代首个 snapshot 时建立新的 `first_frame` 基线，再等待该代 25 帧；不得用 level 1 的 frame 与重置后的 level 2 frame 相减。
6. 发送 request sequence=2，由现有 `combat_aim()` 写入 level=2 和新 view tick。
7. 保持现有对端 EOF、server `runtime_stopped`、launcher-pipe EOF 的顺序；只有两次真实发送都成功才接受正常关闭。

最终报告：

```text
fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1
```

不报告伪造 receiver stats。生产 `core_app --connect` trace 是唯一被断言的接收端证据。

## 4. 真实换代序列与验收

使用现有 scenario 的 `500 level` 和 `1500 quit`，不修改共享 scenario。READY、首发、RETIRE 和 25 帧若无法可靠落在 level 1 内，测试必须失败并记录实际 trace；只有证实 tick 预算不足时才新增专用更长 scenario，不改变既有文件。

### 权威事件

| event id | 消息 | projectile id | level |
|---|---|---:|---:|
| 1 | BRPJ SPAWN | 1 | 1 |
| 2 | BRCE SHOT transaction=1 | 1 | 1 |
| 3 | BRCE DAMAGE transaction=1 | 1 | 1 |
| 4 | BRPJ RETIRE/IMPACT | 1 | 1 |
| 5 | BRPJ SPAWN | 1 | 2 |
| 6 | BRCE SHOT transaction=1 | 1 | 2 |
| 7 | BRCE DAMAGE transaction=1 | 1 | 2 |
| 8 | BRPJ RETIRE/IMPACT | 1 | 2 |

request sequence 1→2 只负责 fire-only 连接的去重；新 kernel 的 fire/projectile/BRCE transaction 在每代从 1 开始，不与请求序号混写。

### 生产接收端 trace 顺序

1. SPAWN event=1、projectile=1、level=1、active=1；
2. RETIRE event=4、active=0；
3. projectile rebaseline level=2、active=0；
4. SPAWN event=5、projectile=1、level=2、active=1；
5. RETIRE event=8、active=0。

最终 stats：

- `session=1 level=2 rebased=1 need_full=0 errors=0`；
- World `applied == acks`，两者至少为 2，以覆盖两代；snapshot/tick 只要求非零，不写常量；
- spawned/retired=2/2，active/stale/rejected/overloaded=0；
- projectile_level=2、initializations=1、rebaselines=1。

### 服务端与 fire-only

服务端仍只有两个 session，无重连：opened/closed/authenticated/session_welcomes_sent 均为 2。combat 精确为：

```text
accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0
aspect_errors=0 bind_errors=0 tick_errors=0
projectiles_launched=2 projectile_impacts=2
projectile_blocked=0 projectile_expired=0 projectile_errors=0
projectile_events_sent=8 projectile_send_failed=0
```

fire-only session=2、fire_sent=2、closed=1、protocol_errors=0、launcher_eof=1。三进程均退出 0，port 文件清理。

新增 parity id `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**。不回溯升级旧条目。

## 5. TDD、变异与回归

1. 先注册 reload CTest 和两发精确断言，但最初仍调用当前单发 fire-only 行为。它真实完成首发、经过换级后以 fire_sent=1 退出；driver 因 server accepted/launch/impact=1、缺第二代事件和 fire_sent≠2 而取得真实行为 RED。不得用 unknown CLI 作为 RED。
2. 完成双发 sibling 模式。如果当前生产组合无需修改即 GREEN，如实记录，不伪造生产修复。
3. CI 执行语义先因 workflow 缺新 CTest 而 RED，再把 macOS Snowflake 选择从 34 改为 35 并重跑 GREEN。配置不是远端执行。
4. 至少四项真实变异，每项精确恢复并重跑 GREEN：
   - 跳过第二次 `combat_send()`：fire_sent=1、server 计数和缺失 event 5/8 必须 RED；
   - 省略 transport 换级后的 combat key 重新 open：第二请求必须被拒绝或对端失败；
   - 跳过生产 remote 的 projectile rebaseline：第二代 id=1 必须 STALE/协议失败；
   - receiver store 换代时保留代内 projectile 高水位：第二代 id=1 必须被拒绝。
5. 回归现有 production 单发、remote auth/world/projectile、独立普通/drop/lifecycle、hitscan、core_app combat/net transport、combat Session/receiver/replica、registry、公共 C++20 和 CI 执行语义。

新增一个 CTest 后，当前 656 项推导为 **657 = 653 PASS + 4 个既有 SKIP + 0 FAIL**；fuzz 仍为 36，macOS Snowflake 为 35。全部以实际输出为准，skip 不计 PASS。

执行全部 fuzz、适用 ASan+UBSan/LSan 与直接 TSan、两种 no-tests、完整普通构建、显式 fuzz targets、未过滤 CTest 和仓库合同。canonical remote TSan 与直接库结果单独记录。真实生产组合的 full-process TSan 在本机 GCC/Clang 均有既有 Lua longjmp 环境边界，必须为 **NOT RUN（无通过证据）**，不得把新增 reload 用例写成 TSan PASS。

独立 whole-branch 评审检查第二发是否真实发生、RETIRE 屏障是否越权成为接收证据、frame 重置、双份统计、旧断言是否弱化、生产代码是否被无必要修改，以及 TSan/平台边界。最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍是祖先时才 fast-forward，核对完整 SHA、Actions 和 PR。

## 6. 明确剩余边界

本切片不交付：

- 在飞弹丸换级取消、自动重连、跨连接旧包注入、应用层 BRPJ ACK/重试或 late-join 历史；
- 不同账号到不同 Actor 的通用多人身份或权限分配；
- 生产客户端 BRCF、BRCE/Aspect 健康、伤害/死亡应用；
- 远端实体/资源/表现、Cry `PostRemoteSpawn()` 或远端 Launch；
- 位置/物理状态复制、预测/回滚、共享可变权威 World；
- 动态 Cry 差分、跨机、实体平台/GPU 或全进程 Lua/core_app TSan 通过证据。

长期 CryENGINE v3.1.2 Build 1742 精确行为 parity 继续 active。

## 7. Tasks 1–2 实测同步与 Task 3 当前状态

实现提交为 `75c9bb3291e17d5f9ef34c8768afd0cadae84320`，Tasks 1–2 评审 BASE 为 `9c0d4124b12cdb46eac26b0e2b80d3b04ba3e0c1`。任务级评审结果为 **spec compliant + quality Approved，无 findings**；controller 已核对当时 HEAD、ancestry、规格与 Snowflake 状态。这个结果不是 Task 3 whole-branch 评审。

### 实际拓扑与生产差异

实际 CTest 同时运行生产 core_app 服务端、经既有 remote launcher 启动的正式 `core_app --connect --world-replication` 接收端、独立 `test_core_app_net_client combat-projectile-fire-only-reload`。新 CTest 复用既有 driver 和 lifecycle scenario，使用独立 WORK_DIR；原单发 CTest 的名称、WORK_DIR、scenario 与断言均保留。共享 User 仍是两个连接的受控安排，不是通用多人身份。

提交只含 `engine/tests/test_core_app_net_client.c`、`engine/tests/test_core_app_remote_projectile_production.cmake`、`engine/CMakeLists.txt`、`engine/tests/test_ci_execution_semantics.cmake`、`.github/workflows/ci.yml`。**没有生产代码修改**；wire、公共 API、生产 CLI、receiver、prediction、damage、reconnect、在飞取消和 remote presentation 均无最终变化。

### 实际双发状态机

1. 在既有接收端 clock-offset READY、TLS/AUTH-v2/welcome 和 level-1 初始 25 帧后，发送 request sequence=1。
2. 以 30 秒有界 `combat_fire_only_wait_retire()` 复用 `client_recv()` 和 snapshot processor，只解码等待 level-1 RETIRE(projectile=1)。fire-only 不创建 manager/store/receiver、不调用 `projectile_process()`、不应用事件、不生成 receiver stats，因此 RETIRE 仅是调度屏障，生产接收端 trace/stats 才是接收证明。
3. 若 level 2 先于首发 RETIRE 到达则失败；否则在 RETIRE 后用 snapshot-only 循环接受 level 2。从该代首个 snapshot 建立新的 `first_frame`，再等待该代 25 个实际 fixture frames，不跨代复用 frame 基线。
4. 发送 request sequence=2，等待 level-2 RETIRE，随后才执行既有 peer EOF → server stop → launcher EOF。新 kernel 每代 fire/projectile/BRCE transaction 从 1 开始，与每连接 request sequence=1→2 不混用。

### 实际事件和精确统计

原 production 单发与 reload integration 实测 **2/2 PASS**。生产接收端严格观察到：

```text
spawn event_id=1 projectile=1 level=1 active=1
retire event_id=4 projectile=1 level=1 active=0
projectile_rebaseline level=2 active=0
spawn event_id=5 projectile=1 level=2 active=1
retire event_id=8 projectile=1 level=2 active=0
```

最终生产 stats 包含 `session=1 level=2`、该次实际观察到 `applied=203 acks=203`、`rebased=1 need_full=0 errors=0`、spawned/retired=2/2、stale/rejected/overloaded/active=0、projectile level=2、initializations/rebaselines=1/1。**203 只是观测值**；断言捕获 applied/acks，要求二者相等且至少为 2，不固定成 203。

服务端精确为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 的 8/8 是两代、每代两个接收者各一份的双份发送统计。fire trace 有真实 session-2 welcome，报告精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`；三进程均返回 0。

### qualifying 初始 RED 与四项变异

初始行为 RED 暂让 reload 调用既有单发模式。该次单发正常完成并关闭，`fire_only session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`，server、生产 receiver、fire-only 均先返回 0；server 仅 accepted/events/launched/impacts=1/4/1/1，生产只有 level-1 event 1/4，rebaseline 后无 event 5/8，最终 spawned/retired=1/1，新最终生产 receiver stats 断言因此 RED。两个更早 `protocol_errors=1` 的初步尝试没有正常关闭基线，未用作 qualifying RED。原始输出为 `build-baseline/task-2-evidence/diagnostic-one-shot-red.log`。

CI 执行语义另因 workflow 缺新选择及两个 34 计数先 RED，加入选择并改为 35 后 GREEN；macOS Snowflake **35** 项只是配置，不是远端通过。

四项要求变异均实际 RED、SHA-256 精确恢复，并在下一项前重跑 reload **1/1 GREEN**：

1. 只跳过第二次 `combat_send()`：`fire_only_two_requests` 与正常关闭检查失败，`fire_sent=1`；server accepted/events/launched/impacts=1/4/1/1，生产无 event 5/8、spawned/retired=1/1。
2. 只删除 unbind 与 generation-change bind 两处 `combat_keys` reset：第二请求实际发送（`fire_sent=2`）但第二 RETIRE 失败；server `accepted=1 rejected=1`、events=4、launch/impact=1/1，生产无 event 5/8。只删 bind-time `memset` 的校准因 unbind 已清 key 而 GREEN，不计入四项。
3. 只跳过 `core_app_remote.c` 的生产 projectile rebaseline：fire-only 两发及两个 RETIRE 完成，生产 receiver 将 level-2 id=1 判 STALE，`projectile_stale=1 errors=1`、退出 REJECTED，无已应用 event 5/8、最终 1/1。
4. 只在 `break_projectile_replica_rebaseline()` 保留 `largest_projectile_id`：server accepted=2、launches/impacts=2/2，生产 receiver 仍以 `projectile_stale=1 errors=1` 拒绝第二代 id=1 并退出 REJECTED，证明 restart-at-1 断言有效。最终无临时生产变异残留。

Task 2 当时精确 focused 实测 **18/18 PASS**，直接空 trace、零 session 和 usage 参数检查均退出 2；这些不是 Task 3 focused 复跑。新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001` 只含本切片 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback** 证据，不回溯升级任何旧条目。

### Task 3 Steps 1–5 final-code/首轮交付实测与 Step 6 执行中

Task 3 Step 1 的 whole-branch 独立评审已返回 **Ready=Yes，zero Critical/Important/Minor**。Step 2 的精确 18 项 focused 复跑为 **18/18 PASS（28.44 秒）**，原始输出为 `build-baseline/production-reload-final/01-focused.log`；fuzz-final 为 **36/36 PASS（6.58 秒）**，原始输出为 `build-baseline/production-reload-final/02-fuzz.log`。

ASan+UBSan/LSan 为 **14/14 PASS（25.13 秒）**，无 sanitizer/leak 诊断，原始输出为 `build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`。直接 TSan receiver、Session、replica 分别为 **10/10、36/36、10/10**；canonical remote TSan CTest 为 **1/1 PASS（0.28 秒）**。直接和 canonical 的原始日志位于 `build-combat-tsan/production-reload-final/`。

默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 现已完成：未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，原始输出为 `build-baseline/production-reload-final/07-full-ctest.log`。四个 SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。

仓库 naming/source-encoding/CI semantics 实测 **3/3 PASS（3.58 秒）**，原始输出为 `build-baseline/production-reload-final/08-repo-contracts.log`。默认 no-tests `core_app` 在全量后复建成功，见 `build-baseline/production-reload-final/09-no-tests-after-full.log`；Snowflake-enabled no-tests 此前已通过。

Steps 4–5 已完成。首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，原始输出为 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 为本地祖先且工作区干净；fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`，无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不包含自身 SHA，必须在该提交重跑同一三项合同后才 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。macOS Snowflake 35 项仅为配置。新增 production reload 的 full-process TSan 因已知 Lua `longjmp` 边界保持 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不记作 PASS，也不外推为全进程 Lua/core_app TSan。
