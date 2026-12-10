# core_app 生产服务端到生产客户端的 BRPJ 组合回路设计

日期：2026-12-11

状态：设计待 TDD 实现。只覆盖一个受控双连接场景中的一发非致死弹丸，不构成通用多人身份、完整战斗客户端或完整 CryENGINE parity 声明。

## 1. 当前事实与目标

当前基线为 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a`。已有：

- 生产 core_app 服务端产生 BRPJ，独立客户端完成真实接收、换代和重连；
- 正式生产 `core_app --connect` 接收 canonical 测试对端的 BRPJ，支持惰性初始化、早期拒绝和换代；
- 但尚无真实生产 core_app 服务端与生产客户端同时参与的 BRPJ 回路。

直接阻塞来自两个独立的单连接限制：`core_app_combat.c` 创建 `BreakCombatSession` 时固定 `max_connections=1`，并用 `runtime->connection` 再拒绝第二个 open。开火端又必须占用 combat slot，因而不能另有一个被动生产接收端。

目标是在受控场景下允许恰好两个 combat 连接：先连接实际生产接收端，再连接独立 fire-only 端，由后者通过真实 BRCF 触发权威弹丸，前者通过真实生产 remote receiver 应用 SPAWN/RETIRE。两端保持到正常场景退出，并核对双接收者发布计数。

## 2. 方案比较与范围决策

### 采用：生产 combat 双连接 + 既有 Session fan-out

把 `BreakCombatSessionConfig.max_connections` 改为 2，移除 `runtime->connection` 的第二个单连接守卫及对应状态清理，让既有 Session 自己处理：

- 每连接 connection key、shooter Entity、持久 id、replay window 和 FIFO；
- duplicate open、容量上限与独立 close；
- BRCE/BRPJ 按 slot 顺序向所有当前打开接收者发布。

`core_app_combat_open()` 仍使用 `runtime->user`。**两个连接在本切片中有意共享同一本地权威 User、弹匣、fire sequence 和继承速度。** 这是“一个 fire-only 端 + 一个被动接收端”的受控拓扑，不是按账号分配不同 Actor，也不是通用多人身份完成。

### 不采用：新增 scenario 开火后门

当前 scenario 没有 combat fire 事件，combat 只经网络 Session pump 执行。新增固定 tick 开火既扩大生产场景格式，也不能解决接收端 READY 的同步问题，因此不是更小或更诚实的方案。

### 不采用：继续只用 canonical 测试对端

既有 `test_core_app_network_remote_projectile` 保留，但它只证明生产客户端/canonical peer，不证明生产服务端实际产生和 fan-out 本次弹丸。不得用该结果替代新组合回路。

自动模式下不暂停提问；持续目标与连续继续指令授权推进这个明确切片。无需视觉辅助。

## 3. 生产连接与库级行为

### core_app_combat

- `max_connections` 从 1 改为 2。
- 删除 `runtime->connection` 字段及 open/close/unbind 中所有单连接匹配、赋值和清零；close 直接委托 `break_combat_session_close()`。
- 不改变 `core_app_combat_open/close` 的公共签名，不改变其它 runtime 所有权。
- 两个代理、两个 Aspect 对象和 entity/lag-compensation 映射仍是 User 与 Chaser，不按连接复制。
- 已有 `CoreAppNetTransport` 的八个传输槽、`combat_keys` 移动、两个 close 路径和 level rebind 遍历保持不变。

### BreakCombatSession 不需要生产改动

现有库已经支持两个独立连接和第三连接容量拒绝。新增直接测试只补充既有行为的组合表征：

- 两个 key 可同时 open，即使 shooter Entity 相同；
- 两个连接各自提交相同 `request.sequence`，均须被接受，不发生跨连接 replay 误判；
- 一次 pump 后 accepted=2，两个 projectile/fire id 不同；
- 两个接收者都按同一 Session 事件顺序得到各自 canonical 输出；
- close 一个 key 不影响另一个 key 的队列、授权或后续 open。

这是一项现有库行为的测试加强，不为组合场景引入第二套网络实现。

### 有意改变的旧合同

- `test_core_app_combat` 中第二连接 open 的旧失败断言改为成功；保留重复 open 拒绝，新增第三连接拒绝，验证关闭第一连接不影响第二连接。
- `test_core_app_net_transport` 中第二 combat 连接的旧 CLOSING 断言改为保持 AUTHENTICATED。容量拒绝由上述 combat/Session 直接测试覆盖，不为本切片额外引入第三个传输夹具。
- 现有普通/drop/lifecycle 的精确计数、remote projectile 的早期拒绝和所有单连接场景保持不变。

## 4. fire-only 客户端与 READY 屏障

新增 `test_core_app_net_client` 模式 `combat-projectile-fire-only`。它：

1. 在连接前等待专用 driver 传入的接收端 session 已出现在服务端 `network_clock_offset` trace 中。服务端 trace 每次写入后 `fflush()`，该信号来自四个匹配的时钟 probe 样本。
2. 只在此时进行真实 TLS/AUTH-v2 和 welcome。初始 RED 时，它将成为被旧生产守卫拒绝的第二 combat 连接。
3. 使用 snapshot-only 接收循环等待首个 CSNP，再从该帧起等待既有 25 个 fixture frames；不得调用需要 AspectPeer 的 `combat_process()`。
4. 复用既有 `combat_aim()`、canonical BRCF encoder 和 `combat_send()` 只发一次请求。不得初始化 projectile receiver，也不得断言自己收到/应用 BRPJ。
5. 发射后继续 `client_recv()`，让现有公共路径处理 welcome/clock probe；其它应用消息只丢弃，不交给 `combat_process()`。
6. 只有在成功发出请求后，才把服务端正常关闭视为成功退出。报告实际 welcome session、fire_sent、closed 和 protocol_errors。

READY 屏障只证明生产接收端在有序 TLS 流上已处理足够多的早期消息，满足“CSNP 先于 BRPJ”的要求。它不是 BRPJ ACK、严格 World-full 屏障或通用生产 readiness API。不得读取生产客户端尚未 flush 的 trace 作为同步信号，不用固定 sleep 猜测。

CLI 采用测试专用参数：

```text
test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only SERVER_TRACE RECEIVER_SESSION [--trace PATH]
```

`RECEIVER_SESSION` 必须为非零十进制；driver 在正常场景中传实际第一会话的预期值 1，并同时验证生产客户端 stats 的 session=1 和 fire-only welcome=2。所有等待都有 wall-clock deadline 和有限轮次，文件只追加读取，不修改生产日志。

## 5. 三进程真实组合 CTest

新增 `test_core_app_network_remote_projectile_production` 和专用 CMake driver，不扩展现有 generic network driver 的 peer-session 假设。

并发现三个真实进程：

1. core_app 服务端：`--aspect-replication --combat --combat-projectile --world-replication`、既有 record/fixed-step、TLS fixture、临时端口和 `core_app_network_loopback.scenario`；
2. 实际生产 `core_app --connect --world-replication`，经既有 remote launcher，不带 `--frames`，直到服务端正常关闭；
3. 新 fire-only `test_core_app_net_client`，在等待接收端 clock-offset 条件后才连接和开火。

fire-only 自身等待 READY，因此 CTest 启动调度不决定正确性。真实生产接收端必须先建立会话，旧实现上第二开火端会在 combat open 时被关闭，形成真实行为 RED。

使用既有 `1500 quit`，不新增生产退出后门。服务端正常 drain/close 两端；生产 remote 因已有 World application 而把正常关闭映射为成功，fire-only 只在已发射后接受关闭。

### 最终精确结果

服务端：

- 两个不同非零 session，opened/closed/authenticated/welcome 均为 2；
- combat accepted=1、rejected=0、duplicates=0；
- BRCE events_sent=4，BRPJ projectile_events_sent=4；send_failed/projectile_send_failed=0；
- 既有 aspect/bind/tick/projectile 错误、blocked/expired 均为 0，launched/impacts=1/1。

生产接收端：

- stats session=1，applied World 数等于 ACK 数且大于 0，errors=0；
- SPAWN event_id=1、projectile=1、level=1、active=1；随后 RETIRE event_id=4、active=0；
- spawned/retired=1/1，stale/rejected/overloaded=0，initializations=1、rebaselines=0；
- 不把 BRCE 接收或伤害应用当作本切片能力。

fire-only：

- welcome session=2，fire_sent=1、closed=1、protocol_errors=0；
- 不报告伪造的 receiver stats。

双份 events_sent=4/4 是必需断言，可检出只向第一接收者发布或漏发 BRPJ 的变异。生产 trace 中 event 1→4 的间隔来自真实共享 Session：BRPJ SPAWN=1、BRCE SHOT=2、BRCE DAMAGE=3、BRPJ RETIRE=4。

新增 parity id `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**。不回溯升级旧条目。

## 6. TDD、变异与完整门禁

1. 先增加库表征测试、两个旧合同的新预期、fire-only 模式、CTest/driver 和 CI 合同；在生产改动前取得真实第二连接拒绝/无弹丸 RED。
2. CI 执行语义先因缺少新 CTest 而 RED，再把 macOS Snowflake 选择从 33 改为 34 并重跑 GREEN。配置不是远端执行。
3. 实现双连接，取得组合 GREEN。
4. 至少三项生产变异，每项精确恢复并重跑：
   - 仅把 `max_connections` 恢复为 1；
   - 仅恢复 `runtime->connection` 单连接守卫；
   - 仅向一个接收者发布 BRPJ或完全跳过该发布。
   前两项必须被新组合及更新后的旧合同检出；第三项必须被生产接收事件和双份发送计数检出。
5. 回归现有 remote auth/world/projectile、普通/drop/lifecycle、hitscan、core_app combat/net transport、combat Session/receiver/replica、registry、公共 C++20 和 CI 执行语义。
6. 执行全部 fuzz、适用 ASan+UBSan/LSan 与 TSan、默认和 Snowflake-enabled no-tests、完整普通构建、显式 fuzz targets、未过滤 CTest 和仓库合同。

新增一个 CTest 后，当前 655 项推导为 **656 = 652 PASS + 4 个既有 SKIP + 0 FAIL**；fuzz 仍为 36，macOS Snowflake 为 34。全部以实际输出为准，skip 不计 PASS。

独立 whole-branch 评审必须检查共享 User 的安全边界、每连接 replay/close、READY 是否可造成假绿、双发布计数、旧合同是否有意修改、以及证据是否被扩大。最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍是祖先时才 fast-forward，核对完整 SHA、Actions 和 PR。

## 7. 明确剩余边界

本切片不交付：

- 不同账号到不同 Actor 的通用多人身份、权限或资源分配；
- 生产客户端 BRCF 开火、BRCE/Aspect 健康、伤害/死亡应用；
- 远端实体/资源/表现、Cry `PostRemoteSpawn()` 或远端 Launch；
- 位置/物理状态复制、预测/回滚、共享可变权威 World；
- 在飞换级取消、自动重连、跨连接旧包注入、应用层 ACK/重试或 late-join 历史；
- 任意多客户端 admission 加固、动态 Cry 差分、跨机、实体平台/GPU 或全进程 Lua/core_app TSan。

长期 CryENGINE v3.1.2 Build 1742 精确行为 parity 继续 active。
