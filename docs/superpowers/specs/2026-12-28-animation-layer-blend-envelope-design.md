# Animation 线性 Layer Blend 包络设计

日期：2026-12-28
状态：Task 1–3 已按 TDD 实现、独立审查并普通推送；完整本地门禁、合并复验及实际远端收据见 `docs/Implementation_Status.md`。本切片只关闭层 1–15 线性 layer blend 包络，长期 CryENGINE parity 目标保持进行中。
基线：`c646e5c0b20903bda3c4b923bd318238d32708e2`。

## 1. 目标与参考证据

长期目标是与 CryENGINE 行为一致。本切片只交付层 1–15 的线性 layer blend-in/blend-out 包络，独立于现有 clip crossfade。基础层 fade、负 duration、多动画 FIFO、队列移除和 per-animation transition 不在本切片内。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/SkeletonAnim_BlendMan.cpp:269-295` 对非 0 层按 active 状态执行 `blend += dt/time` 或 `blend -= dt/time`，并 clamp 到 `[0,1]`。
- 同文件 `:277-282` 将计算用 duration 下限设为 `0.00001f`。
- 同文件 `:298-310` 在淡出到 0 后标记队列首项移除；Break 没有对应 FIFO，本切片只实现到零后停止贡献，不声称队列移除。
- `CryAnimation/SkeletonAnim.cpp:628-663` 在每层动画更新后调用 LayerBlendManager。
- `CryAnimation/SkeletonAnim_Queue.cpp:415-417` 在启动动画时设置 active 和 layer blending duration，`:428-447` 在停止时清 active 并设置 blend-out duration。
- `CryAnimation/CommandBuffer_Create.cpp:649-654` 将 `m_arrLayerBlending` 作为独立于 additive/layer weight 的 `w3`。

Break 现有 `AnimationLayer.active`、weight、additive weight 和 clip crossfade 没有独立的层包络。本切片新增显式 fade API，同时迁移旧入口，保证现有即时全权重行为不变。

## 2. 方案比较

1. **采用：每层保存当前 blend 与 duration，新增 fade-in/out API；旧 play、fresh-layer crossfade 和 locomotion 显式设置即时 blend=1。** 能独立验证线性包络且保持兼容。
2. **复用现有全局 clip crossfade。** 会混淆剪辑切换和整层包络，也无法表达淡出期间继续采样当前 clip。
3. **等完整 FIFO 后一次实现。** 多动画队列、transition 和移除生命周期范围过大，不是当前线性包络的必要条件。

选择方案 1。本项是独立 `w3` 包络，不是完整 FIFO 或完整五因子权重链。

## 3. 数据布局与 API

`AnimationLayer` 在 `disable_multilayer` 后新增：

```c
f32 layer_blend;
f32 layer_blend_time;
```

新增：

```c
bool anim_layer_fade_in(AnimBlendState *state, u32 layer,
                        u32 clip_index, f32 speed, bool loop,
                        f32 duration);
bool anim_layer_fade_out(AnimBlendState *state,
                         u32 layer, f32 duration);
```

共同边界：

- 只接受层 1–15；层 0、16 及以上和 NULL state 返回 false。
- duration 必须有限且 `>=0`；负数、NaN、±Inf 返回 false。
- 所有验证在写入前完成，失败时整个 state 字节不变。
- 无动态分配、I/O、线程所有权、getter 或新依赖。

公开 `AnimationLayer` 和 `AnimBlendState` 固定布局变化，树内及外部调用方必须整体重编译；不承诺旧二进制 ABI 兼容。

## 4. 初始化与旧入口兼容

- init：层 0 `layer_blend=1`，层 1–15 为 0，全部 `layer_blend_time=0`。
- `anim_layer_play` 保持旧即时行为：目标层 `layer_blend=1`、`layer_blend_time=0`，active 和 clip 等原逻辑不变。
- `anim_layer_stop` 保持旧立即停止：active=false、weight=0，并设置 blend=0/time=0。
- `anim_crossfade` 在目标层 blend=0 时，为旧 fresh-layer 调用设置即时 blend=1/time=0；若 blend>0，则保留当前包络，clip crossfade 与层包络正交。
- `anim_loco1d_apply` 对激活的相邻层设置即时 blend=1/time=0；未激活层 weight=0 且 blend=0，保持旧 locomotion 姿态。
- 默认路径因此保持全部旧 golden 和直接输出，不要求旧调用方手工初始化新字段。

## 5. Fade-in/out 与逐帧顺序

### Fade-in

1. 验证完成后保存目标层当前 blend。
2. 按 `anim_layer_play` 的现有语义启动 clip，包括 speed/loop/weight、目标层 disable_multilayer 重置和同层 clip-crossfade 取消。
3. 恢复保存的 blend，不从 1 开始；设置 `layer_blend_time=duration`、active=true。

因此 fresh layer 从 0 渐入，淡出中途重新渐入时从当前值恢复，而不是重置为 0 或 1。

### Fade-out

- 设置 active=false 和 `layer_blend_time=duration`。
- 保留 clip、time、speed、weight、additive weight、disable flag 和 clip crossfade 状态。
- active=false 在这里是包络目标状态；只要 blend>0，仍继续采样、推进 clip 时间和触发既有事件，再按计算后的 blend 混合。
- 到 blend=0 后该层停止贡献，后续帧不再采样；Break 不宣称 FIFO 节点被移除。

### Evaluate

对层 1–15，在决定是否跳过采样前更新包络：

```text
time = max(layer_blend_time, 0.00001)
active   -> layer_blend = clamp(layer_blend + dt/time, 0, 1)
inactive -> layer_blend = clamp(layer_blend - dt/time, 0, 1)
```

只有 active 或更新前/后的 blend>0 的层才进入现有采样路径；weight<=0 仍按旧规则跳过贡献。层 0 不更新也不乘包络。

最终有效权重在现有 layer weight、additive weight 和 multilayer 门控之后再乘 `layer_blend`，override 和 additive 共用。clip crossfade from/to 先按旧规则采样，再乘当前层包络。

duration=0 不另设即时分支：计算 time 使用 0.00001；dt=0 时 blend 不变，正 dt 按下限完成跳变。负 duration 不支持，避免混淆 Cry start/stop 对负值处理的差异。

## 6. TDD 设计

先在现有 `test_animation` 中加入字段/API、旧入口兼容和包络行为测试，在缺字段/符号时取得真实编译 RED，再实现最小状态、API、入口迁移和求值顺序。新增用例放入现有测试二进制，不新增 CTest 注册。

1. **默认与输入原子性**：init 默认值；旧 play/stop 的即时值；NULL、层 0、16、17、`UINT32_MAX`、负 duration、NaN、±Inf 对 fade-in/out 均失败且 state 不变。
2. **Fade-in 手算序列**：基础 4、目标 8，fresh layer duration=1，在 dt 0/0.25/0.25/0.5 后输出 4/5/6/8，blend 为 0/0.25/0.5/1。
3. **Fade-out 与中途恢复**：从 8 开始 duration=1，在两个 0.25 步后输出 7/6，再 0.5 后输出 4；中途 fade-in 保留当前 blend，下一 0.25 步按恢复值增长；到零后停止贡献。
4. **组合与零 duration**：override/additive、layer/additive weight、multilayer gate、mask 和 clip crossfade；duration=0 在 dt=0 不变、正 dt 完成。
5. **旧入口兼容**：fresh-layer crossfade、locomotion、整层/逐关节 mask、16 层、255 关节、事件和全部旧 golden 不修改期望值。

至少实际验证以下变异判红并精确恢复：fade-in 错误从 1 开始、fade-out 立即停止采样、遗漏 duration 下限、未 clamp、active 方向反了、层 0 错误参与、只乘 override 或 additive、旧 play/crossfade/locomotion 未迁移、非法 duration 被接受。

## 7. 验证与文档

实施时执行 focused 动画、locomotion、公开 C++20 API 和 core_app locomotion、完整普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同和最终 HEAD archive/clean。普通基线为 703 个 CTest 注册，fuzz 基线为 37，本切片新增注册数为 0；实际 PASS/SKIP/耗时按输出记录。

真实 GPU、动态 Cry 可执行差分、基础层 fade 和 FIFO 不属于本切片交付声明；未运行平台不得写成 PASS。不修改网络或 Snowflake pin。

同步更新：

- `docs/design/animation_extended.md`；
- `docs/design/core_style_runtime.md`；
- `docs/design/core_app_integration.md`；
- `docs/design/cryengine_parity.md`，新增独立线性 layer-blend 条目；
- `docs/cross_engine/cryengine_parity_status.md`，新增第 85 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md`；
- `docs/Engine_Modules.md`，保留日期历史并更新当前公开布局；
- `docs/Implementation_Status.md`，只记录实际 RED/GREEN、变异、测试、审查和远端收据。

交付行锚定新 API 名称和实际生产提交 SHA；14 open、32 kept 和 9 个合同文档不变。当前文档必须继续列出基础层 fade、负 duration、FIFO/移除、per-animation transition 和完整 parity 缺口。

## 8. 完成标准与非目标

完成必须同时具有：缺字段/符号 RED、行为 GREEN、线性渐入/渐出手算序列、中途恢复、旧入口兼容、组合和失败原子性、关键变异判红、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。远端前进时正常集成，禁止强推。

本切片不交付基础层 fade、负 duration、多动画 FIFO、队列移除、from/to 独立动画参数、per-animation transition、多 crossfade、原始越界权重、255 以上关节、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
