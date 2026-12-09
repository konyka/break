# 角色回放的 canonical 碰撞上下文设计

日期：2026-12-09

状态：前置切片已实现，并完成真实 Snowflake 闭环、确定性 fuzz、ASan+UBSan、适用 TSan 和独立评审；完整普通回归、最终 HEAD archive 与远端状态以 `Implementation_Status.md` 的实际记录为准。不包含角色预测或远端通过声明。

## 1. 目的与边界

为后续 `core_app` 真实角色预测/回放提供可传输、可验证、按输入 tick 选择的碰撞上下文。当前 `CharacterController` 使用真实 `PhysicsWorld`，但客户端没有权威动态墙、载具及其他角色的碰撞状态；只传角色位置/速度不足以正确回放。

本切片交付 canonical 碰撞状态编码、按 tick 的有界历史、客户端本地物理上下文应用，以及真实 `core_app` 经固定 Snowflake/TLS/AUTH-v2 的收发验收。

明确不包含角色预测本身的启用、完整生产客户端、约束/布娃娃的通用网络同步、跨机验收。本切片完成后，`docs/superpowers/specs/2026-12-09-core-app-physical-prediction-design.md` 才能转入实施计划。

## 2. 方案选择

1. **采用 canonical 上下文协议。** 逐字段编码刚体，支持动态变化和按 tick 回放，是推荐方案。
2. **复用 `physics_sync` 的 `physics_snapshot_save()`。** 该格式是进程内 ABI 快照，依赖结构体尺寸和填充，不作为本长期协议。
3. **只从资产重建静态场景。** 无法覆盖现有动态墙和载具变化，不采用。

本切片不修改 Snowflake，继续使用 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

## 3. 模块边界

- `physics_replay_context.{h,c}`：刚体 canonical 编解码、指纹、上下文历史的保存/选择，以及本地 `PhysicsWorld` 的失败原子应用。它不依赖网络或 Snowflake。
- `core_app_prediction_character` 后续消费该模块；本前置不实现角色步进。
- `core_app_net_transport`：从真实 `PhysicsWorld` 生成并发送上下文，不自己复制协议字段。
- `test_core_app_net_client`：严格解码、保存历史、在明确选择点应用；收到包本身不得修改正在进行的预测。

约束不由本上下文协议传输：本切片只服务于 `CharacterController` 的直接碰撞查询/步进。客户端不得拿这个不完整上下文运行全场景 `physics_step()`，并声称约束、车辆约束或布娃娃已同步。

## 4. BRCC/v1 线协议

新增 `BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT = 0x4022u`。现有身份目录使用 0x4010..0x4013，战斗使用 0x4020/0x4021；0x4022 当前未注册。

registry 项为版本 1、`AUTHENTICATED`、`IDEMPOTENT`，payload 上限精确为 **5840 字节**；默认 registry 在 crypto 开/关时由 38/35 调整为 **39/36**。`IDEMPOTENT` 只描述相同 revision 的重复上下文不重复提交；旧 revision、旧 level 和错误窗口仍必须拒绝，不得借此跳过状态校验。

### 4.1 固定头（48 字节）

| 偏移 | 字段 |
|---:|---|
| 0 | magic `"BRCC"`，4 字节 |
| 4 | version u8 = 1 |
| 5 | 保留 3 字节，全零 |
| 8 | level_generation，u64le，非零 |
| 16 | effective_input_tick，u64le，见 §6 |
| 24 | revision，u64le，见 §6 |
| 32 | body_count，u32le，0..32 |
| 36 | record_bytes，u32le，必须等于 181 |
| 40..47 | content_fingerprint，u64le；该字段占满尾部，不再另有保留 u32 |

`body_count` 是物理世界中需要保留槽身份的 body 数，包括 parked/retired 项；不得通过压缩删除旧槽后再复用身份。0 是合法空上下文。精确总长度为 `48 + body_count * 181`，上限 5840；任何截断、尾随、溢出、非法 count 或 record_bytes 均拒绝。

### 4.2 刚体记录（每个 181 字节）

以下偏移均相对记录起点。所有浮点以 IEEE-754 binary32 的位模式小端编码，整数显式逐字节读取；不对齐指针转换，不发送 padding。

| 偏移 | 字段 |
|---:|---|
| 0..47 | position、velocity、acceleration、half_extent，共 4 个 Vec3 |
| 48 | mass，f32le |
| 52 | inv_mass，f32le |
| 56 | restitution，f32le |
| 60 | is_static，u8，0/1 |
| 61 | spawn_frame，u32le |
| 65 | generation，u32le |
| 69 | retired，u8，0/1 |
| 70 | rest_frames，u32le |
| 74 | sleeping，u8，0/1 |
| 75 | contact_active，u8，0/1 |
| 76 | contact_normal，Vec3 |
| 88 | contact_speed2，f32le |
| 92 | collision_count，u32le |
| 96 | shape，u32le，只接受 `SHAPE_BOX=0`、`SHAPE_SPHERE=1`、`SHAPE_CAPSULE=2` |
| 100 | radius，f32le |
| 104 | half_height，f32le |
| 108 | ccd，u8，0/1 |
| 109 | orientation，4 个 f32le，按 x/y/z/w |
| 125 | angular_velocity，Vec3 |
| 137 | inertia_diag，Vec3 |
| 149 | step_start_position，Vec3 |
| 161 | collision_layer，u32le |
| 165 | collision_mask，u32le |
| 169..180 | spawn_pos，Vec3；首次实现曾漏掉该原生字段，实体的 parked/复位语义不得丢失 |

所有浮点必须有限；radius、half_height 和 half_extent 各轴不得为负。布尔只接受 0/1，未知 shape 拒绝。其余数值保持权威内容，不在 decode 中擅自归一化四元数、限制质量或修正物理状态。有效 body 的语义由应用时的 `physics_body_resolve()` 和现有物理规则再次检查。

`content_fingerprint` 为所有 canonical body 记录的 FNV-1a 64，初始值 `14695981039346656037ull`、乘数 `1099511628211ull`，逐字节计算。它只用于一致性和变化检测，不是安全认证；level、tick、revision 不混入指纹。

## 5. 本地物理上下文

新增不透明 `PhysicsReplayContext` 或等价封装，创建时指定 body 上限和固定历史容量，所有内存有界。

- 保存完整的 BRCC 记录及其规范化解码结果；不能只保存最新指纹。
- 同 level、同 effective tick 的更新必须 revision 递增；完全相同 revision/指纹/内容重复接受且不增加历史。同 tick 的更高 revision 替换同 tick 旧项，因为该 tick 执行前只应使用最新状态。
- 旧 level、较低 revision、不同 revision 但同指纹时被篡改的计数、错误内容均拒绝且不改变现有历史。
- 历史满返回 OVERLOAD，不静默驱逐仍可能用于回放的项。消费方在确认 tick 前进后调用显式 `discard_before()`；已经确认的旧项可以释放。
- 查询输入 tick 时，选择 `effective_input_tick <= tick` 的最后一项；无匹配返回 STALE，不借用未来状态。
- 本地应用先在独立 spare `PhysicsWorld` 中构建全部 body，再原子切换活动上下文。失败不改变当前活动 world、历史或游标。活动/spare 各创建一次，不在每 tick 反复分配。
- 不包含回调、worker pool、并行 solver 状态或进程指针。客户端 replay world 默认串行，不能复制服务进程地址。

历史容量默认 64；body 上限为 32。64 个满上下文约为 365 KiB，另加固定封装状态，不允许随网络流量无限增长。

实现复核修正（2026-12-09）： parked 记录可先于普通记录出现，因此应用时必须用非 parked 占位帧创建全部槽，再统一覆盖 canonical 内容，不能让后续 create 回收该槽。BVH refresh 必须验证完整树；分配失败返回 OOM，active 指针、内容和 revision 不变。Linux GNU/Clang 用例通过链接器分配包装实际覆盖 leaf map 和索引数组失败，另有非末槽 parked、超容量 FULL 和 fuzz 固定种子回归。

## 6. 服务端发布时序

`effective_input_tick` 使用该输入通道的**下一个可应用 tick**，不是把任意渲染帧号冒充输入 tick。每个连接独立计算该值：共享同一 body 内容和 revision 的不同连接可以处于不同输入 tick，但各自的首发/重试必须使用自己的 effective tick。待发送字节在 reactor 接受前不可改写；只有成功入队后才允许该连接推进到下一 revision。

- 初始上下文为第一个输入 tick 1。
- 已收到/登记输入 tick N 后发生的上下文变化，对 N+1 生效。
- 如果 owner tick 在真正角色步进前后改变物理状态，发布点必须与角色实际查询使用同一提交边界。
- revision 从每个 level 的 1 开始；canonical body 内容改变时递增，未改变时重复发布不增加 revision。revision 加法溢出时停止发布并计错，不回绕。
- level 改变清空旧历史并从新 level 的初始上下文开始。旧 level 的包永远不能修改新 level 的上下文。

`CoreAppNetworkHooks` 新增可选的真实物理上下文发布回调；CoreAppThread 在当前 `CoreLevel.physics` 上调用，禁止 network worker 取得 `World*` 或 `PhysicsWorld*`。配对的 unbind 回调在旧 level 销毁前清掉 transport 的待发送与 revision 状态，旧指针不得留在 transport。

只有显式 `--level-users` 组合启用该路径。默认 network、普通 prediction、world-only 和 combat 的 wire registry 数量之外，其运行时行为、trace 和快照均不变。

## 7. 后续预测器接口要求

现有 `BreakPredictionStepFn` 没有 tick 参数，无法让回放选择不同历史上下文。后续角色切片需新增兼容的 tick-aware 回调，例如：

```c
typedef bool (*BreakPredictionStepTickFn)(void *user, u64 tick,
                                          const void *state, const void *input,
                                          void *out_state);
```

配置末尾新增可选 `step_tick`；NULL 保留原 `step` 行为。`apply_input()` 与 replay 均把正在执行的真实输入 tick 交给回调。不得把全局“当前 tick”用于回放，也不要求把 tick 加入角色状态字节。

该通用接口的 RED、兼容性和实现属于后续角色切片，不在本前置中提前添加未使用 API。

## 8. TDD 验收

1. **固定 golden**：48 字节头、181 字节记录和 5840 最大长度；偏移表中每个字段均有非零区分值。
2. **严格负例**：全部截断、尾随、非法 magic/version/count/record size、非法 bool/shape、非有限浮点、负几何尺寸、错误指纹、保留位和输出原子性。
3. **真实物理 roundtrip**：地面、墙、载具 body、不同 shape、过滤、朝向、generation、retired/parked；编码后解码与直接状态一致。
4. **历史选择**：同 tick 修订替换、不同 tick 的选择、重复幂等、旧 level/低 revision 拒绝、容量满、安全裁剪和未来上下文不提前应用。
5. **应用原子性**：无效 body/超容量不替换当前活动 world；有效更新后真实 `character_update()` 使用对应墙/载具状态，而不是仍用旧碰撞环境。
6. **真实 Snowflake**：生产 `core_app` 发出的初始上下文和实际变化经 TLS/AUTH-v2 到独立客户端；确认只在明确选择点应用，重连不继承旧历史。
7. **回归与变异**：移除指纹、允许尾随、忽略 revision、收到即应用、历史满覆盖未确认项分别判红。普通 prediction、World、level-users、combat 和 transport 既有测试不删断言。
8. **最终门禁**：fuzz、ASan+UBSan、适用 TSan、完整普通 CTest、最终 HEAD archive 合同均实际执行。真实 Lua/core_app 进程不记为 TSan 通过。

不得通过禁用墙/载具、只比较指纹、硬编码测试客户端命中结果或扩大排除列表来取得通过。

## 9. 文档和验证边界

同步 `docs/design/client_prediction.md`、`core_app_integration.md`、`online_session_network.md`、`runtime_network.md` 与状态/缺口文档。历史“未交付”段落保留时间语义，当前入口明确指向本前置的最终状态。

本协议提供可移植的显式线编码，不等于已证明跨平台浮点逐位一致。真实 GPU、实体 Windows/macOS、跨机/公网、完整生产客户端仍 NOT RUN。当前 PAT 不能创建 PR 或 dispatch Actions；若权限不变化，远端 CI 继续 NOT RUN。

完成本前置或后续角色切片均不关闭完整 CryENGINE 全模块行为一致目标。
