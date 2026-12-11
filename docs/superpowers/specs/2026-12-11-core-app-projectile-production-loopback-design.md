# core_app 生产服务端到生产客户端的 BRPJ 组合回路设计

日期：2026-12-11

状态：Tasks 1–2 与最终 whole-branch 评审修复已完成；Task 3 的 focused、fuzz、ASan+UBSan/LSan、直接/canonical TSan、no-tests、普通/显式 fuzz 构建、完整 656 项和仓库合同已有最终代码证据。真实生产组合 TSan 因既有 server Lua longjmp 环境边界为 NOT RUN，不能算作通过。首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的三项最终 HEAD 合同及 fast-forward 远端交付已完成；当前执行 Step 6 最终状态事务。只覆盖一个受控双连接场景中的一发非致死弹丸，不构成通用多人身份、完整战斗客户端或完整 CryENGINE parity 声明。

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
- 删除 `runtime->connection` 字段及 open/close/unbind 中所有 scalar 单连接匹配、赋值和清零；open 直接委托 `break_combat_session_open()`，合法 close 委托 `break_combat_session_close()`。
- `core_app_combat_close()` 保留基础 null/zero guard：既有非 combat transport 会以 null combat runtime 调用该 wrapper；这不是恢复 scalar 单连接状态。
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
6. 只有在成功发出请求后，才把服务端正常关闭视为成功退出。报告实际 welcome session、fire_sent、closed、protocol_errors 和 launcher_eof。
7. 正常与拒绝路径都先观察到 fire-only socket 的对端关闭/EOF，再等待服务端 `runtime_stopped`，再以 30 秒 deadline 直接 drain 既有 launcher 的 stdin 到真实 EOF；这证明中间 launcher 已写完最终状态并退出，不能只用服务端停止事件代替。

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

- 评审修复后的报告为 welcome session=2，fire_sent=1、closed=1、protocol_errors=0、launcher_eof=1；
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

新增一个 CTest 后，未过滤 CTest 最终实测 **656 项 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**。四个 SKIP 为 `test_d3d12_dependency_gate` 和三个 core_app NM 能力合同（`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），skip 不计 PASS。36 个 fuzz 已在最终代码实测 **36/36 PASS（6.71 秒）**。macOS Snowflake 选择配置为 34，配置不等于远端运行。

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


## 8. Tasks 1–2 实际实现、评审修复与证据（2026-12-11）

实现提交为 `7b7661900861912e6099ef26fb64a12f3f33c34a`，Tasks 1–2 评审修复提交为 `d18439fa52e8a43a67706595632912c1940c7867`，最终 whole-branch 修复提交为 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404`。本节同步任务报告和 `production-loopback-final/` 原始日志；本次文档修改没有重跑这些测试。

### 实际生产拓扑与共享 User 边界

`core_app_combat.c` 实际配置两个 Session 连接并删除 scalar `runtime->connection`；open/close/unbind 不再保存、匹配或清理单连接 key。两个连接受控地共享 `runtime->user`、弹匣、共享 kernel 的 fire/projectile id 和继承速度，但各自拥有 connection key、request replay window、FIFO 和 close 生命周期。这不是通用多人身份或按账号分配 Actor。`BreakCombatSession` 生产实现未改，既有 fan-out 按打开 slot 发布。

`core_app_combat_close()` 保留基础 null/zero guard，因为非 combat transport 的真实释放路径会传入 null combat runtime。该 guard 不保存连接状态，也不恢复第二连接拒绝。

直接表征 `two_connections_have_independent_replay_and_projectile_identity` 使用既有真实 fixture、认证、deliver、pump、replica 和 close：两个连接可以提交相同的 request sequence，一次 pump 接受两份请求并得到不同 projectile/fire id；关闭一个 key 不影响另一个。最终直接 Session 为 **36/36 PASS**。计划示例的两处转录问题只在测试中修正：pump 参数改为 `fixture.session`；launch/pump 时健康保持 **100**，伤害在后续 `advance()` 才发生，因此没有沿用不一致的 86 断言或修改库实现。

两个旧生产合同被有意更新：`test_core_app_combat` 的第二连接由预期 open 失败改为成功，并保留重复 open 拒绝、第三连接容量拒绝和独立 close/reopen；`test_core_app_net_transport` 的第二连接由 `BREAK_SESSION_CLOSING` 改为 `BREAK_SESSION_AUTHENTICATED`。普通/drop/lifecycle、remote 早期拒绝及其它单连接精确断言没有因此改写。

### fire-only、READY 与直接 EOF

实际 `combat-projectile-fire-only` 先以 1 KiB 追加读取缓冲和 30 秒 deadline 等待指定生产接收 session 的服务端 `network_clock_offset` 且 `samples=4`，再打开并认证独立第二连接。随后只通过 `client_recv()` 解码/校验 CSNP，等待首个 snapshot 后的 25 个实际 fixture frames，复用 `combat_aim()`/canonical BRCF/`combat_send()` 恰好发射一次。它不调用 `combat_process()`，不创建 AspectPeer 或 projectile receiver，BRPJ/BRCE/Aspect/World 等非 CSNP 流量只丢弃，因而不是接收端证据。

评审修复后，25 帧计算先拒绝 `frame_id < first_frame`，避免无符号回绕；字面回归 `100→99` 必须拒绝，边界 `100→125` 必须接受。receiver session 仍须严格非零十进制并拒绝溢出；空 `SERVER_TRACE`、零、负数、非数字和溢出参数均实际退出 2。

关闭同步不能停在服务端 `runtime_stopped`：观察到 fire-only socket 的对端关闭/EOF且服务端停止后，helper 以既有 `poll()`/`read()`、EINTR 重试和 30 秒 deadline 直接 drain launcher stdin 到 EOF。成功报告新增实际 `launcher_eof=1`，driver 保留原 socket/server-stop 断言并新增 EOF 断言；没有 sleep、无界读取或放宽旧字段。

真实 CTest 并发三个测试角色：生产 `core_app` 服务端、由既有 remote launcher 启动的正式 `core_app --connect --world-replication` 生产接收端，以及独立 fire-only 端。driver 检查三者返回码、port 文件删除、两个不同 authenticated/welcomed session、生产接收端事件与统计以及 fire-only 报告。只有这个拓扑支持 **real core_app production-server/production-client Linux loopback**；fire-only 只是开火触发器。

### 初始 RED、GREEN 调试与三项生产变异

旧合同先取得 deliberate focused RED：Session 表征通过，但 combat 第二 `core_app_combat_open()` 为 false，transport 第二 session 为 CLOSING 而非 AUTHENTICATED，总体 **1/3 PASS**。transport 断言宏提前返回导致后续清理级联/segfault；这些级联不算独立生产失败，恢复后的套件完整通过。

CI 执行语义先因 workflow 缺少新 production 测试和两项 34 计数而 RED，仅更新选择配置后 **1/1 PASS**。macOS Snowflake **34** 项仅是选择配置，不是远端执行。

第一次旧生产尝试虽无 fire，但 fire-only 提前退出令 pipelined receiver 得到 SIGPIPE；只增加等待服务端完成的测试同步，没有放宽行为断言。有效旧生产 RED 的实际结果为：server=0、生产 receiver=0、fire-only=1；接收端四样本 clock-offset 已存在，两个 session 均 authenticated，但第二连接未获 welcome，报告 `fire_only session=0 fire_sent=0 closed=1 protocol_errors=1`。服务端 `opened=2 closed=2 authenticated=2`、`session_welcomes_sent=1`，accepted/events_sent/launched/impacts/projectile_events_sent 全为 0；生产接收端 spawned/retired/initializations 全为 0 且无 BRPJ 事件。这是实际行为 RED，不是构建或未知 CLI 失败。

GREEN 调试没有删除断言：fire-only trace 轮询暂停只从 20 ms 调为 1 ms，使受控 shooter 在有效区域及时开火并保留 event 4/impact 断言；真实非 combat close 崩溃通过恢复上述基础 null/zero guard 修复；后续并行 launcher SIGPIPE 风险先由 server-stop 等待暴露，最终由直接 EOF 同步关闭。

三项必需生产变异均实际执行并以 SHA-256 精确恢复：

1. 仅把 `config.max_connections` 从 2 改回 1：直接第二 open、transport 第二 session 和真实 production fire-only 均 RED，Session 表征保持 GREEN，总体 **3/4 FAILED**；恢复后 **4/4 PASS**。
2. 容量保持 2，仅临时恢复 scalar 字段及旧 open guard/assignment/close check/cleanup，unbind 不变：同类直接和真实生产断言 RED，含 `fire_sent=0`，总体 **3/4 FAILED**；精确移除后 **4/4 PASS**。
3. 仅让 `break_combat_session_publish_projectile_all()` 在首次成功发送后 break：生产 CTest 因 `projectile_events_sent=2` 而非 4  RED，driver 未改；恢复后 production+Session **2/2 PASS**。

### 最终精确事件、统计与证据分层

最终生产接收端为 session 1，fire-only 为 session 2，两个不同 session 均 authenticated/welcomed。生产接收端依次应用 `SPAWN event_id=1 projectile=1 level=1 active=1` 与 `RETIRE event_id=4 projectile=1 level=1 active=0`；共享 Session 的中间事件为 BRCE SHOT=2、DAMAGE=3。

- 服务端：`opened=2 closed=2 authenticated=2 session_welcomes_sent=2`，`accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0`，`projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`；aspect/bind/tick、blocked/expired/projectile errors 全为 0。
- 生产接收端：`errors=0`，World `applied=acks` 且均大于 0；`spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`。
- fire-only：`session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`，不生成 receiver 统计。

BRCE `events_sent=4` 与 BRPJ `projectile_events_sent=4` 是两个接收者各一份的精确双份计数，不是四条不同弹丸。

Tasks 1–2 初始精确 focused 命令在评审修复前实测 **17/17 PASS、0 FAIL（29.28 秒）**。评审随后确认一项 Important 的 launcher EOF 竞态和两项 Minor 的 frame 下溢、空 `SERVER_TRACE` 验证；新增检查先 RED，修复后 production **1/1 PASS**，skip-EOF 变异也因 `launcher_eof=0` RED、恢复后 1/1 GREEN。错误 PSK 的临时拒绝路径另实测 server=0、receiver=0、fire-only=1，且 `closed=1 fire_sent=0 protocol_errors=1 launcher_eof=1`。覆盖这些评审修复的后续精确回归为 **8/8 PASS、0 FAIL（22.75 秒）**；它不是另一个 17 项结果，也不是 Task 3 focused 复跑。

`CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001` 只继承本切片实际取得的 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback** 证据，不回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE 或 REMOTE-PROJECTILE。长期 CryENGINE parity 继续 active。

### Task 3 whole-branch 与最终代码门禁证据

最终 whole-branch 独立评审没有 Critical/Important。三项 Minor——null-open、非 EOF 接收错误分类和 peer-close 顺序措辞——均由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped reviewer 全部标记 **ADDRESSED**，无残余发现。null-open 在旧实现实际 SIGSEGV，最小 `!runtime` guard 后通过；非 EOF poll/read/TLS/协议失败现在增加 `protocol_errors` 且不得冒充正常关闭，真实 EOF 仍保持 `protocol_errors=0`；文档顺序统一为先观察 peer close/EOF，再等待 server stop/launcher EOF，最后才 local `client_close()`。没有改变共享 User、容量或精确计数语义。

最终代码的 direct/production/remote 集合实测 **6/6 PASS（7.17 秒）**，精确 17 项 focused 复跑为 **17/17 PASS、0 FAIL（29.57 秒）**。此前 **17/17（29.28 秒）** 与 fix-only **8/8（22.75 秒）** 仍是各自独立的历史证据，不被本次数字覆盖或混写。

全部 fuzz/fuzz-final 实测 **36/36 PASS（6.71 秒）**。ASan+UBSan 且 `detect_leaks=1` 的 13 项为 **13/13 PASS（23.95 秒）**，没有 sanitizer/leak 诊断。

TSan 直接 receiver **10/10**、Session **36/36**、replica **10/10**；canonical production-client/canonical-peer `test_core_app_network_remote_projectile` 为 **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan **NOT RUN（无通过证据）**：既有 GCC 16 树和新 Clang 23.1.6 树都在 server Lua `longjmp` 处以 `can't find longjmp buf` 中止，server exit 66 且尚未达到 receiver READY。原始日志为 `build-combat-tsan/production-loopback-final/05-remote-ctest.log` 与 `build-baseline/production-loopback-final/06-clang-tsan-production.log`。这是既有 Fedora/glibc 全进程环境边界，不是 BRPJ 断言失败、SKIP 或 PASS；不得据此宣称所有本地 sanitizer 或全进程 Lua/core_app 已通过。

默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告；默认 no-tests `core_app` 在全量后再次构建成功。未过滤 CTest 实测 **656 = 652 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**，skip 不计 PASS；仓库命名、源码编码和 CI 执行语义 **3/3 PASS（3.60 秒）**，`git diff --check` 通过。

首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的 crash-build/contract-compat/CTest-config 为 **3/3 PASS（166.44 秒）**，原始日志为 `build-baseline/production-loopback-final/14-final-head-contract-11883279.log`。推送前远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 是本地祖先且工作区干净；fast-forward 后远端为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`，没有强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。macOS Snowflake 34 项仍只是选择配置，不是远端执行。

当前八份文档执行最终状态事务：最终状态提交不得包含自身 SHA；必须在该提交上重跑同一 crash-build/contract-compat/CTest-config 三项合同，再进行 fast-forward。最终完整 SHA 只由最终 `ls-remote` 和交付回复记录。
