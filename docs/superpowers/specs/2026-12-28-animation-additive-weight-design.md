# Animation 单位区间 Additive Weight 设计

日期：2026-12-28
状态：Task 1–3 已按 TDD 实现、独立审查并普通推送；完整本地门禁、合并复验及实际远端收据见 `docs/Implementation_Status.md`。本切片只关闭有限单位区间 additive weight，长期 CryENGINE parity 目标保持进行中。
基线：`11927c540f30e6df3aea12684f094716d79a9663`。

## 1. 目标与参考映射

长期目标是与 CryENGINE 行为一致。本切片只交付 Cry 虚拟层路径中独立于现有 layer weight 的 **有限 `[0,1]` additive weight 乘子**，覆盖层 1–15 的实际 override 和 additive 姿态。原始越界/NaN 数值、完整五因子权重链和 FIFO 留作后续工作。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/CommandBuffer_Create.cpp:82-96` 对层 0 使用独立 `BasePlayback`，`:114-116,176-192` 对层 1–15 使用虚拟层路径。
- `CryAnimation/CommandBuffer_Create.cpp:649-654` 将层 1–15 权重计算为 `w0*w1*w2*w3*w4`，其中 `w1=m_arrAdditiveWeights[nVLayer]`、`w4=m_arrLayerBlendingMult[nVLayer]`。
- `CryAnimation/SkeletonAnim.cpp:159-169` 初始化 additive weight：层 0 为 0，层 1–15 为 1。
- `CryAnimation/SkeletonAnim_BlendMan.cpp:1064-1071` 的 `SetAdditiveWeight` 写入独立的 `m_arrAdditiveWeights`。
- `CryAnimation/SkeletonAnim_Queue.cpp:415-417` 与 `CryCommon/CryCharAnimationParams.h:671-674` 表明 `m_fLayerWeight` 写入的是 `m_arrLayerBlendingMult`，不是 additive weight。
- `CryAction/AnimationGraph/AGAdditive.cpp:137-158` 也明确把 layer weight 设为 1，再单独调用 `SetAdditiveWeight`。

Break 现有 `AnimationLayer.weight` 对应层权重，现有 `speed` 对应 update multiplier；不能把二者改名或复用为 additive weight。目前没有独立 additive weight 字段或 API。

## 2. 范围与方案比较

1. **采用：为每层增加固定 `f32 additive_weight`，公开有限单位区间 setter，层 1–15 求值时与现有 weight 相乘。** 默认输出不变，能独立验证实际姿态和生命周期。
2. **一次实现原始浮点五因子全链。** 需要同时处理现有最终 clamp、层 0 BasePlayback、动态 blending、transition 和 FIFO，无法作为小范围独立切片。
3. **把现有 weight 解释为 additive weight。** 会丢失其 layer-weight 含义，与参考的两个独立乘子冲突。

本切片有意限制输入域。Cry 原始 setter 本身不 clamp，但参考命令注释将最终权重称为 0–1 百分比；Break 现有 `anim_layer_set_weight` 也已限制到 `[0,1]`。因此本项只声称单位区间行为，不声称负数、大于 1、Inf 或 NaN 的原始数值 parity。

## 3. 数据布局与 API

`AnimationLayer` 在现有 `weight` 后新增：

```c
f32 additive_weight;
```

新增：

```c
bool anim_layer_set_additive_weight(AnimBlendState *state,
                                    u32 layer, f32 weight);
```

- 有效层为 0–15；weight 必须有限且位于 `[0,1]`。
- 有效调用写入并返回 true，包括重复写相同值。
- NULL、层 16 及以上、负数、大于 1、NaN、±Inf 返回 false，整个 state 字节不变。
- 不新增 getter；调用方可读取现有公开 `AnimationLayer.additive_weight`。
- 无动态分配、I/O、线程所有权或新依赖。

公开 `AnimationLayer` 和包含它的 `AnimBlendState` 固定布局发生变化，树内及外部调用方必须整体重编译；不承诺旧二进制 ABI 兼容。原始乘子存储为 16 个 `f32`，不引入变长状态。

## 4. 初始化、求值与生命周期

`anim_blend_state_init` 对全部 16 层初始化：层 0 `additive_weight=0`，层 1–15 为 1。destroy 继续清零整个状态。

求值规则：

- 层 0 不乘 additive weight，保持现有基础层行为；其存储值用于参考式默认表示和后续完整权重链接线。
- 层 1–15 的有效权重为现有 clamp 后 `weight` 与 `additive_weight` 的乘积。
- override 与 additive 两条路径都使用该有效权重；现有 clip 采样、关节遮罩、crossfade from/to、事件和输出 TRS 公式不变。
- 默认 additive weight=1，因此所有未使用新 API 的层 1–15 输出和 golden 不变；层 0 始终不变。
- `anim_layer_play`、`anim_layer_stop`、clip 切换和 crossfade 不改变 additive weight；init 恢复默认值，destroy 清零，setter 显式修改目标层数值。
- setter 只改目标层的 additive weight，不改其他层、现有 weight、speed、mode、mask、clip、时间或 crossfade。

## 5. TDD 设计

先在现有 `test_animation` 中加入字段/API和行为测试，在缺少字段和符号时取得真实编译 RED，再实现最小字段、初始化、setter 和有效权重计算。新增用例放入现有测试二进制，不新增 CTest 注册。

1. **默认值与输入边界**：层 0 为 0、层 1/8/15 为 1；0、0.25、1 写入和重复写入成功；NULL、16、17、`UINT32_MAX`、负数、大于 1、NaN、±Inf 原子失败。
2. **真实 override 与 additive**：常量 clip 在层 1 和 15 上分别验证 additive weight 0 屏蔽、0.25 得到手算四分之一贡献、1 恢复原结果；层 0 的存储值不改变基础姿态，其他层隔离。
3. **生命周期与 crossfade**：play、stop、重新 play 和 crossfade 前后乘子保持；from/to 使用同一目标层乘子，旧单槽规则不变。
4. **兼容性**：16 层、255 关节、整层/逐关节 mask、事件、locomotion 和全部旧 golden 不修改期望值。

至少实际验证以下变异判红并精确恢复：层 1–15 默认成 0、层 0 错误参与乘法、求值忽略 additive weight、override 或 additive 任一路径漏乘、play/stop 重置乘子、setter 接受 NaN 或越界值、setter 修改其他层。

## 6. 验证与文档

实施时执行 focused 动画、公开 C++20 API 和 core_app locomotion、完整普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同和最终 HEAD archive/clean。普通干净配置基线为 703 个 CTest 注册，本切片新增注册数为 0；fuzz 基线为 37。实际 PASS/SKIP/耗时只按输出记录。

真实 GPU、动态 Cry 可执行差分和完整五因子权重链不是本切片的交付声明；未运行平台不得写成 PASS。不修改网络或 Snowflake pin。

同步更新：

- `docs/design/animation_extended.md`；
- `docs/design/core_style_runtime.md`；
- `docs/design/core_app_integration.md`；
- `docs/design/cryengine_parity.md`，新增独立单位区间 additive-weight 条目；
- `docs/cross_engine/cryengine_parity_status.md`，新增第 83 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md`；
- `docs/Engine_Modules.md`，保留日期历史并更新当前公开布局；
- `docs/Implementation_Status.md`，只记录实际 RED/GREEN、变异、测试、审查和远端收据。

交付行锚定新 API 名称和实际生产提交 SHA；14 open、32 kept 和 9 个合同文档不变。当前文档必须继续列出原始越界数值、全局 multilayer、动态 blending、transition/FIFO 和完整 parity 缺口。

## 7. 完成标准与非目标

完成必须同时具有：缺字段/符号 RED、行为 GREEN、单位区间真实姿态、层 0/15 和生命周期证明、关键变异判红、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。远端前进时正常集成，禁止强推。

本切片不交付原始越界/NaN 权重语义、全局 multilayer 权重、动态 blending 权重、transition/FIFO、多 crossfade、255 以上关节、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
