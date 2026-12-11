# core_app 生产 BRPJ 组合换代设计

日期：2026-12-11

状态：设计待 TDD 实现。范围是同一真实生产服务端、生产接收端和独立 fire-only 端之间的两代两发回路；不覆盖在飞取消、重连、远端表现或完整 CryENGINE 完成。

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
