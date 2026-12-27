# Animation 16 层 CPU 混合容量设计

日期：2026-12-28
状态：Task 1–3 已按 TDD 实现、独立审查并普通推送；完整本地门禁、合并复验及实际远端收据见 `docs/Implementation_Status.md`。本切片只关闭 16 层 CPU 混合容量，长期 CryENGINE parity 目标保持进行中。
基线：`7f4dc66d53b5263bc1a48f2580de39f1821f9014`。

## 1. 目标与证据边界

长期目标是与 CryENGINE 行为一致。本切片只把 Break 的固定 CPU 动画混合层从 8 扩为 Cry 使用的 16 层，并让现有播放、权重、模式、停止、crossfade、事件、locomotion 和逐关节遮罩在层 0–15 上遵守同一套既定语义。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/SkeletonAnim.h:27` 定义 `numVIRTUALLAYERS (0x10)`。
- `CryAnimation/SkeletonAnim.h:354-360` 为 16 层保存 FIFO、速度、混合和停止状态。
- `CryAnimation/SkeletonAnim.cpp:203-206` 将每个关节的层遮罩初始化为 `0xFFFF`，即 16 层默认启用。
- `CryAnimation/SkeletonAnim.cpp:213-245` 按层读取、设置单关节或整层遮罩，层 16 及以上失败。
- `CryAnimation/SkeletonAnim_Queue.cpp:86-87,428-433` 对播放和停止执行相同的 0–15 层范围检查。
- `CryAnimation/CommandBuffer_Create.cpp:211-213,631-654,671-674` 按 virtual layer 建立命令，并使用对应层的遮罩和权重。

这些源码同时证明 Cry 的完整 virtual-layer 体系还包括每层 FIFO 和额外权重因子。本切片只交付 **16 层 CPU 混合与遮罩容量**，不得写成完整 Cry virtual-layer 调度、完整 CryAnimation 或动态参考差分已经完成。

Break 当前 `engine/src/animation/animation.h:20` 为 `ANIM_MAX_LAYERS=8`，`animation.c:115,137,153,161,167,175,181,187,199,306` 均以该常量限制初始化和公开操作。255 关节容量及 current/previous GPU 布局已经交付，本切片不重复修改它们。

## 2. 方案比较

1. **采用：扩展现有 layer-major 固定数组到 16。** 保留公开 C 函数签名、现有混合顺序、旧掩码兼容和无动态分配约束。改动集中，可分别验证高层 API、最终姿态和 locomotion；代价是固定状态增加八个 `AnimationLayer`，最大层循环工作量增加。
2. **改为 Cry 式 joint-major `u16` 层位图。** 原始遮罩存储更少，但会改变公开 `layers[layer].joint_enabled[joint]` 的源级访问方式和当前按层遍历的访问局部性；还需重新证明全部旧掩码组合，容量收益不值得此次兼容性破坏。
3. **同时移植完整 FIFO、多层队列和额外权重。** 能覆盖更多 Cry 行为，但会把容量切片扩展到队列生命周期、过渡、事件和任务调度，无法用小范围回归独立证明。本切片不采用，后续必须另写规格。

选择方案 1，因为本切片的成功标准是“现有 CPU 动画语义在 16 层上可用且旧行为不回归”，不是更换数据结构或一次完成整个 CryAnimation。

## 3. 数据布局与公开 API

`ANIM_MAX_LAYERS` 改为 16，`AnimBlendState.layers` 因必有 16 项。`AnimationLayer` 字段、`joint_enabled[ANIM_BLEND_MAX_BONES]`、`ANIM_BLEND_MAX_BONES == SKELETON_MAX_JOINTS == 255` 均保持不变。

不新增公开函数，现有函数统一接受层 0–15：

```c
void anim_layer_play(AnimBlendState *, u32 layer, u32 clip, f32 speed, bool loop);
void anim_layer_set_weight(AnimBlendState *, u32 layer, f32 weight);
void anim_layer_set_bone_mask(AnimBlendState *, u32 layer, u64 mask);
bool anim_layer_set_joint_enabled(AnimBlendState *, u32 layer, u32 joint, bool enabled);
bool anim_layer_joint_enabled(const AnimBlendState *, u32 layer, u32 joint);
void anim_layer_set_mode(AnimBlendState *, u32 layer, AnimBlendMode mode);
void anim_layer_stop(AnimBlendState *, u32 layer);
void anim_crossfade(AnimBlendState *, u32 layer, u32 new_clip, f32 duration);
```

`anim_blend_state_init()` 必须初始化全部 16 层，即使 `bone_count` 小于 255：speed=1、weight=0、override、looping=true、inactive，并将每层全部 255 个 `joint_enabled` 字节置 1。destroy 继续清零整个状态。

公开 struct 因固定数组扩容而改变大小和后续字段偏移；树内及外部调用方必须整体重编译。源函数签名不变，不承诺旧二进制 ABI 兼容。无动态分配、I/O、线程所有权或新资源生命周期。

## 4. 层、遮罩与混合语义

- 有效层为 **0–15**；层 16 及更大不是有效 virtual layer。
- `anim_layer_play` 或任意 instant/gradual crossfade 在层 15 上将 `layer_count` 提升为 16；evaluate 遍历 `min(layer_count, 16)`。
- stop 保持现有高水位和权重清零行为，并只取消属于目标层的 crossfade；不重排其他层。
- 混合仍按层号从低到高执行。override 与 additive 的现有公式、执行顺序和输出 TRS 表示不变。
- 新启用位与旧 `bone_mask` 继续逻辑与：显式禁用优先；旧 mask=0 仍是不筛选；非零旧 mask 只筛选关节 0–63，64–254 保持直通。
- 在 `bone_count=255` 时，层 15／关节 254 的 set/get 和混合有效；关节 255 或 `joint>=bone_count` 仍失败。
- 对某一层禁用关节不得改变其他层；禁用父关节也不隐式变成子树开关。
- 未使用层 8–15 的调用方必须得到与基线相同的低层姿态、事件和既有 golden。

数据流保持：

```text
现有 C API -> layers[0..15] -> 按层采样/遮罩/override或additive
           -> local_positions/rotations/scales[0..254]
           -> 既有 Skeleton/IK/GPU 消费路径
```

## 5. Crossfade、事件与 locomotion

crossfade 仍是 **一个全局槽**，不是每层一个槽：

- 层 15 的 gradual crossfade 必须采样 from/to、在完成后提交 to clip，并遵守现有 looping 时间规则。
- 对另一层启动 crossfade 时，仍按现有规则提交上一个未完成的 fade，不能因扩容而并发保留两个 fade。
- `anim_layer_play` 和 `anim_layer_stop` 在层 15 上仍取消该层未完成的 fade。
- 事件继续在各自层采样时触发；层 8 和 15 不得被跳过，也不得重放其他层事件。

`AnimLoco1D` 继续占用相邻两层：

- `layer=14` 是合法起点，写入 14 和 15，并把 `layer_count` 提升到 16。
- `layer=15` 非法，因为 `layer+1=16` 越界；init 返回 false 且目标对象不变，apply 不写状态。
- 权重插值、样本排序、速度上下端 clamp 和 NaN 处理不变。

## 6. 错误处理与兼容性

NULL state、非法层和非法关节沿用各现有 API 的失败形式：void 函数无操作，bool setter/getter 返回 false。失败不得修改 state；locomotion init 失败不得修改输出对象。

本切片不改变：

- 255 关节有效索引 0–254、骨架/LOD/GPU 容量和 32640-byte 双姿态 slot；
- 64 个 animation channels 及 keyframe/event/socket 上限；
- BANM、BSCN、glTF 资产接受域和顶点格式；
- 旧 64 位 `bone_mask` 的零值与高关节兼容规则；
- IK、ragdoll、网络 wire、Snowflake pin 或 core_app 资产链。

## 7. TDD 设计

先在现有测试二进制中增加行为测试，并在生产常量仍为 8 时取得真实 RED；不得先改实现再补测试。

1. **初始化与边界**：先断言 `ANIM_MAX_LAYERS == 16`，再以独立的字面量 16 和索引 15 编写新测试，不能用被测宏生成期望上界；检查 16 层全部字段及 255 个启用位初始化，层 8、15 可 set/get，层 16、17 失败且 state 字节不变。
2. **高关节遮罩**：层 15／关节 254 禁用、恢复和重复设置；层 7、8、14 隔离；旧 mask 组合不变。
3. **真实混合**：在层 0、7、8、15 放具有不同手算结果的 clip，证明高层 override/additive 顺序和权重；缺实现时层 8、15 必须失败，而不是只检查字段。
4. **crossfade 与事件**：层 15 gradual/instant、stop/play 取消、跨层单槽冲突及高层事件顺序。
5. **locomotion**：14+15 合法且输出手算权重，15 起点失败且原子；旧低层用例不变。
6. **兼容性**：既有低 8 层、64 位 mask、255 关节和 golden 测试不修改期望值。

至少实际验证以下变异能够判红后恢复：高层范围仍限 8、只初始化低 8 层、evaluate 提前停在 8、层 15 忽略逐关节禁用、locomotion 上界仍拒绝 14。

## 8. 验证与文档

实施时依次执行 focused 动画和 locomotion、相关动画/资产/GPU 编译回归、完整普通 CTest、全部 fuzz、适用的 ASan+UBSan+显式 LSan、库级 TSan、最终 HEAD archive/clean 与七项合同。新增用例放入现有测试二进制，不预先宣称 CTest 注册总数或耗时。

真实 GPU 不是此 CPU 容量切片的交付前提；不得因此把 D3D12、Metal 或其他未运行平台写成 PASS。动态 Cry 可执行差分若未运行，证据等级只能是 source-derived + Break 单元/集成测试。

同步更新：

- `docs/design/animation_extended.md`；
- `docs/design/core_style_runtime.md`；
- `docs/design/core_app_integration.md`；
- `docs/design/cryengine_parity.md`，新增独立的 16 层容量条目；
- `docs/cross_engine/cryengine_parity_status.md`；
- `docs/cross_engine/missing_capabilities.md`；
- `docs/Engine_Modules.md`，同时纠正示例中的旧层数和关节容量；
- `docs/Implementation_Status.md`，只记录实际 RED、GREEN、审查、测试和远端收据。

历史规格和按日期追加的交付日志保持原文；当前状态文档必须区分“16 层容量已交付”和“完整 virtual-layer FIFO/调度仍开放”。

## 9. 完成标准与非目标

完成本切片必须同时具有：真实 RED→GREEN、关键变异判红、低层兼容证明、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同和普通推送后的远端核对。若远端前进则正常集成，禁止强推。

本切片不交付每层 FIFO、单 layer 多动画队列、Cry 全部权重乘子、多 crossfade、完整动画图、255 以上关节、动态参考引擎差分、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
