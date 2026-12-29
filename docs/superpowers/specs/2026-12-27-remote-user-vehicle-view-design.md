# 远端载具进入的权威视角目标门设计

日期：2026-12-27

## 目标与参考行为

上一切片已让服务端读取每连接 authority merge 后的组件 19/20，并得到带 session/level 生命周期的 `CoreAppNetClientViewSnapshot`。本切片让该数据真实参与一个现有裁决：远端 level user 进入当前唯一载具时，除既有距离条件外，还必须通过视角目标选择。

CryENGINE v3.1.2 的默认 `CInteractor` 使用 `"p"` 查询，不是默认物理遮挡 raycast。`PerformViewCenterAndDotFilteredProximityQuery` 从眼位置和眼方向对邻近候选做点积过滤，初始阈值为 0.8，接受条件严格为 `dotToItem > bestDotResult`；目标点来自世界包围盒中心。眼位置/方向来自 Actor movement state。证据：

- `Code/CryEngine/CryAction/GameObjects/Interactor.cpp:32-36,255-325`
- `Code/CryEngine/CryAction/GameObjects/WorldQuery.cpp:108-123`
- `Code/CryEngine/CryAction/CryActionCVars.cpp:14`

Break 当前只有一个载具候选，没有对应世界 AABB 和通用 Usable 候选集。因此本切片只交付**现有 3 m 水平 reach + 眼到 chassis 中心的归一化三维方向 + 严格 dot > 0.8**。不冒充完整 CInteractor、AABB fallback 或通用 LOS。

## 方案比较

### 采用：intent 携带同 tick 权威视角，进入路径真实消费

transport 在生成 `CoreAppLevelUserIntent` 时附上当前 view required/valid 与方向，录像记录实际应用的同一份数据。`app_level_users_vehicle` 只在进入时增加视角门，移动和下车不变。

该方案不改 wire，能保证离线 replay 消费与录制完全相同的视角，而不是重新查询网络或猜测客户端按键瞬间。

### 不采用：再增加只读目标查询而不改变进入结果

这仍然只是数据面，无法满足本切片“真实消费者”的目标；若以后把查询结果接入模拟，仍需解决本设计中的 intent 与回放问题。

### 不采用：本切片改 BRCF 使用合并视角

BRCF `view_tick` 不是 BRWD view revision，combat shooter 与 prediction slot 身份也未统一。直接替换会使用上一批视角或改变 accepted/ammo/ACK，需要独立协议和时序设计。

依据当前自主继续授权，采用第一种方案。

## Intent 数据与同 tick 语义

在 `CoreAppLevelUserIntent` 末尾追加：

```c
#define CORE_APP_LEVEL_USER_VIEW_REQUIRED 1u
#define CORE_APP_LEVEL_USER_VIEW_VALID    2u

/* CoreAppLevelUserIntent tail */
u32 view_flags;
f32 view_direction[3];
```

- 未启用 `--world-client-view`：`view_flags=0`，方向全零，保留旧 reach 行为。
- 启用但当前没有有效快照：`REQUIRED`，方向全零；进入 fail-closed，防止客户端不发送视角就绕过目标门。
- 当前快照有效：`REQUIRED|VALID`，方向逐分量复制查询结果。transport 查询已保证 world open、session 和 level 属于当前代。
- 拒绝一次 merge 后，如果仍有同 session/level 的最后成功快照，可按上一切片合同继续使用；close、重连和 rebaseline 后无效。
- 视角与 interact 的保证是**同一服务端应用 tick**。它不被描述为“客户端按键那一瞬间的视角”，后者需要 BRPI/BRWD 关联 revision，不在本切片。

`core_app_level_users_apply` 预校验所有 view 字段：flags 只能为 0、1、3；VALID 必须伴随 REQUIRED；无 VALID 时方向必须全零；VALID 时三个分量必须有限且长度在 `1±1e-4`。非法 intent 按既有 rejected 路径处理，不得进入 applied 或录像。旧零初始化 intent 自动保持 legacy。

```mermaid
sequenceDiagram
    participant T as Transport
    participant V as Authoritative view query
    participant L as Level-user apply
    participant R as Record/Replay
    participant C as Vehicle interaction
    T->>V: 本应用tick查询slot当前view
    V-->>T: required/valid/direction或旧代无效
    T->>L: 同一Intent携带input+view
    L->>L: 预校验并产生applied/interact edge
    L->>R: 记录实际applied view bits
    L->>C: applied intent + interact slot
    alt enter且view REQUIRED
        C->>C: reach + valid + normalized dot > 0.8
    else legacy enter
        C->>C: 仅既有reach
    else exit
        C->>C: 不看view，保留旧下车
    end
```

## 目标选择函数

在 core_app simulation 内部提供一个可单测的纯函数，由真实 `app_level_users_vehicle` 调用：

```c
bool core_app_level_user_view_target_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye, Vec3 target);
```

- `intent == NULL` 返回 false，防止内部缺少 applied intent 时绕过；非空 intent 且 `view_flags == 0` 才返回 true，表示 legacy 不做视角限制。reach 仍由调用者独立检查，函数只消费已通过 apply 校验的 intent。
- REQUIRED 但没有 VALID：返回 false。
- VALID：计算 `to_target = target-eye`。长度 `<=1e-6` 时返回 false，不用零向量绕过；否则单位化并与 `view_direction` 点积，只有严格 `>0.8f` 才返回 true。
- 调用者的 eye 为 `slot.character.position + (0,0.25,0)`，与 core_app 现有战斗眼位高度一致；target 为权威 chassis body position。
- 原 `dx²+dz² <= CORE_APP_VEHICLE_REACH²` 保持不变，先 reach 后 view；local user 进入路径不改。
- 当前 driver 的 exit 不调用该门，避免无视角把用户锁在车内；session leave 释放载具也不变。

本函数不执行物理 raycast，不选择其它实体，不实现 Cry 的 AABB overlap fallback。

## 录像格式与兼容

新记录每行固定 **12 个整数位域字段**：

```text
generation tick slot session has_input ax ay buttons view_flags view_x_bits view_y_bits view_z_bits
```

三个方向分量用 `memcpy` 在 f32 与 u32 bit pattern 间转换，以无符号十进制记录，避免浮点文本舍入或 locale 改变回放。header 仍为 `core-app-level-users 1`，沿用此前 7→8 字段的尾部扩展兼容策略。

- whole-file 和 streaming parser 都接受旧 **7/8** 字段与新 **12** 字段；其它字段数拒绝。
- 旧 7/8 字段解析为 `view_flags=0`、方向全零，明确走 legacy reach，现有 `core_app_level_users_vehicle.log` 保持原样并继续验证 tick 80/250 可进入。
- 新 12 字段保留 buttons，不增加另一种 11 字段变体。parser 校验 flags 形态和 bit pattern；单位长度等语义由 apply 预校验再次强制。
- 新录制无论是否启用 client-view 都写 12 字段；未启用时尾部为 `0 0 0 0`。
- replay 直接使用记录的方向，不读取 transport、不重新量化、不根据当前时间重算。
- 既有 generation/tick/slot 顺序、byte/entry caps、迟到失败和未消费失败不变。

## TDD 与验收

### Task 1：intent、transport 取样与 12 字段回放

先写缺字段/API 的直接 RED：

- transport 在有效、未 merge、rejected、close/reconnect/rebaseline 时生成正确 view flags/方向；view 与本 tick BRPI input 在同一个 applied intent。
- simulation 预校验接受 legacy、required-invalid 和合法单位方向，拒绝未知 flags、VALID 无 REQUIRED、非有限、非单位及无效状态下的非零方向。
- whole-file/streaming 对同一 7/8/12 行得到相同结果，f32 bits 精确往返；9/11/13 字段、非法 flags 和无效 bit 组合拒绝。
- record 写 12 字段，旧录像行为不变，新录像 record→replay 的 intent bits 和 trace 一致。

### Task 2：真实进入裁决与离线确定性

先在纯函数和 replay 场景写 RED：

- legacy 不受方向影响；required-invalid、背向、零长度、恰好 `dot=0.8` 均拒绝进入，略大于 0.8 才接受。
- 新 12 字段录像：看向目标可进入，背向在既有 reach 内也拒绝；下车即使 view 无效仍成功；out-of-reach 即使看向目标也拒绝。
- 旧 7/8 字段 fixture 的原有五个事件和占用状态完全不变。
- 变异“只看 reach”“无效视角也允许”“>=0.8”“回放重算方向”“exit 也受门控”分别 RED 并恢复。

### Task 3：正式 Snowflake 生产回路

新增一个 CTest，使用真实 core_app server、正式 remote、TLS/AUTH、固定 Snowflake、`--prediction --level-users --world-client-view`：

- 对照组未启用 client-view，保留旧 reach 进入。
- client-view 组在尚未成功 merge 视角时进入失败；有效且看向 chassis 时进入成功；背向在 reach 内失败；无效视角不能阻止已坐下用户 exit。
- 服务端录制的新 12 字段日志可离线 replay，并复现相同 enter/exit 事件，不把网络到达时序当作确定性来源。
- 不用测试 peer 代替正式 remote，不伪造 trace。新增 CTest **1**，注册数 **733→734**。

### Task 4：文档、审查与完整门禁

新增第 **78** 个 delivered“远端载具进入的权威视角目标门”，锚定真实行为实现 SHA；**14 open、32 kept** 不变。“交互与视线”开放项保留，因为通用目标、AABB fallback、物理 LOS 和 BRCF 尚未交付。

更新 core_app integration、items_weapons、online_session_network、ecs replication、两份 cross-engine 文档和 Implementation_Status。运行 focused、ASan+UBSan+LSan、适用 TSan、默认全部目标和 30 个 fuzz targets、完整 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**、逐任务/whole-branch 审查、archive/clean。普通推送后按实际 run/job/steps 记录远端；skipped 或未进入选择器的场景为 NOT RUN。

## 权威视角生命周期修订（2026-12-29）

载具消费者仍只读取当前 session/level 已合并的 `CoreAppNetClientViewSnapshot`，不直接读取客户端 inbound。transport 现在以 drain 前后的 `applied_packets` 实际增加作为 merge 前提；fresh `written!=0` 路径不变，完整 unchanged 合并只在 `entities==1、skipped==0、written==0、unchanged+kept==2` 时发布。因此初始 0/0 可在真实合并后成为合法 +Z，换代/重连的同值视角也能重新建立快照；无新包、malformed、rejected、close 或 rebaseline 不会借旧 diagnostic 复活视角。

正式 remote 在每个成功呈现的服务端 World 包后最多发送一次 view full，不再要求值变化，也不再猜唯一 key-id 槽。它给所有实际具有 19/20 的固定候选槽 staging 当前值，由服务端每连接 grant 只合并当前连接获授权的槽。unchanged full 会增加编码、分片和网络流量，但不增加 BRPI/BRWD 关联 revision，也不把视角变成“客户端 interact 按键瞬间”的证据。

record/replay 字段、同服务端应用 tick 语义、reach/dot/box、enter/exit 与本地用户路径均不变。初始 +Z 有效后，原生产 fixture 的第一个 enter 不再能依赖“尚未 merge”拒绝；scenario 在 tick 150 先转向背面，tick 170 转回目标，tick 230 再转向背面，保留 enter/exit 结果精确为 **0/1/1/0**，使两次拒绝都仍受真实视角门约束。尚未合并的 fail-closed 继续由 direct intent/生命周期测试覆盖。

发送编码 self-test、真实 full transport 测试和正式 remote 回路分别验证各自层级；匿名发送编码或 direct full 不得冒充匿名正式 remote 生产回路。`remote_prediction_project` 与 prediction-world getter 对唯一 `remote_own_slot` 的依赖是独立保留限制。

## 测试 supervisor 回收可靠性修订（2026-12-29）

测试 supervisor 增加可选 `--stop-file`，供共享 PSK 双客户端场景在两个 launcher 都写完成文件后显式请求服务端回收。guardian 检测到文件后走既有有界 SIGCONT/SIGKILL/direct-kill 和 wait 路径，状态保留真实 returncode/reaped；只有 `requested` 且确认 reaped 才返回成功，未传 stop-file 的旧用法和自然退出返回码不变。

Darwin 在进程组 SIGSTOP/SIGCONT 与退出竞争时可能返回 EPERM。旧实现只等待 10ms，退出清理稍慢便会进入 guardian-error，即使随后真实回收得到 rc0。现在有界宽限为 100ms；若超时且进程仍运行，重新抛出原 PermissionError，不无限等待，也不把未回收写成成功。受控 fake 分别检查宽限内退出与持续运行两个分支，真实 stop-file 检查 requested/reaped 和实际信号返回码。

这些变化仅提高测试生命周期与回收可靠性，不改载具视角裁决、record/replay、BRPI/BRWD/BRCF、Snowflake 或任何产品协议语义，也不以 retry 或延长场景充当修复。

受控 fake 已验证 100ms 内退出与持续 EPERM 两个分支；真实 stop-file 得到 supervisor rc0、`requested/reaped=true`，同时保留子进程 SIGKILL 的 returncode -9，无 stop-file 的自然 rc7 也保持。最终无并行 ASan 任务的普通 vehicle 单次 **1/1 PASS（5.00s）**；ASan/UBSan 在 `detect_leaks=0` 下 `--repeat until-fail:2` 为 **2/2 PASS（33.90s、29.39s，合计63.31s）**。最终普通九项 focused **9/9 PASS（21.99s）**。

限制：与其它 ASan 重复任务并行施压时，曾保留一次 vehicle 输入/视角时序失败，两个 supervisor 均为正常 `exit/reaped=true`，并非 EPERM 或回收失败。本切片不宣称消除该独立的场景时序敏感性；上述数字对应最终无并行 ASan 任务的实际运行，不用 repeat-until-pass 掩盖它。

## 非目标

- 不实现通用 Interactor、多候选优先级、世界 AABB、AABB fallback 或物理遮挡 LOS；
- 不改变本地用户载具进入、3 m reach、驾驶、退出、session leave 或载具物理；
- 不把服务端应用 tick 视角冒充客户端按键瞬间视角，不新增 BRPI/BRWD/BRCF 字段或 revision；
- 不改 Snowflake、消息 ID、schema、BRCF 伤害或 projectile；
- 不关闭完整“交互与视线”、共享 live World、QNX、`#326` 或完整 CryENGINE parity。
