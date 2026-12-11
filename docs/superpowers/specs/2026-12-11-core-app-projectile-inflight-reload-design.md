# core_app 生产在飞弹丸换级设计

日期：2026-12-11

状态：设计待 TDD 实现。范围是真实生产服务端/生产客户端中，首发弹丸仍在飞行时换级，清理旧代镜像且不伪造完成，再由新代完成一发。不是通用取消、自动重连、远端表现或完整 CryENGINE parity 声明。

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
