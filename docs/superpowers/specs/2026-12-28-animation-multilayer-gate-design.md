# Animation 二值 Multilayer 门控设计

日期：2026-12-28
状态：Task 1–3 已按 TDD 实现、独立审查并普通推送；完整本地门禁、合并复验及实际远端收据见 `docs/Implementation_Status.md`。本切片只关闭单基础 clip 二值 multilayer 门控，长期 CryENGINE parity 目标保持进行中。
基线：`804079559c9a6e4845872455d89d2763f81eb7c7`。

## 1. 目标与参考证据

长期目标是与 CryENGINE 行为一致。本切片只交付单基础 clip 条件下的二值 multilayer 门控：层 0 的 disable flag 屏蔽层 1–15，而不屏蔽基础层自身。多基础动画的 transition-weighted 分数汇总、from/to 独立 flags 和 FIFO 不在本切片内。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/CommandBuffer_Create.cpp:55-66` 在层 0 活动动画上，以 `CA_DISABLE_MULTILAYER` 和 `m_fTransitionWeight` 汇总 `m_fAllowMultilayerAnim`。
- `CryAnimation/CommandBuffer_Create.cpp:82-96` 对层 0 使用独立 BasePlayback，`:114-116,176-192` 对层 1–15 使用虚拟层路径。
- `CryAnimation/CommandBuffer_Create.cpp:649-654` 将汇总值作为 `w2` 乘入层 1–15 的最终权重。
- `CryAnimation/SkeletonAnim.cpp:183` 将初始 allow 值设为 1。
- `CryAnimation/SkeletonAnim_Queue.cpp:119-123` 将 `CA_DISABLE_MULTILAYER` 映射为不允许。
- `CryCommon/CryCharAnimationParams.h:654-657` 的新动画参数默认 allow=1。

因此该值不是一个可任意设置的普通全局浮点状态。本切片用层 0 的布尔 disable flag 表达无分数 transition 时的两种实际结果：允许为 1、禁用为 0。

## 2. 方案比较

1. **采用：每层存储 `bool disable_multilayer`，只有层 0 的 flag 参与全局门控；层 1–15 的有效权重乘 0/1。** 能交付单基础 clip 的真实行为并保持默认兼容。
2. **增加全局浮点 setter。** API 简单，但绕开参考的基础动画 flags/transition 汇总，错误建模状态来源。
3. **一次实现完整分数权重汇总。** 需要多基础动画 FIFO、独立 transition 和 from/to flags，超出独立切片范围。

选择方案 1，并明确不把二值门控称为完整 multilayer 权重链。

## 3. 数据布局与 API

`AnimationLayer` 在 `additive_weight` 后新增：

```c
bool disable_multilayer;
```

新增：

```c
bool anim_layer_set_multilayer_disabled(AnimBlendState *state,
                                        u32 layer, bool disabled);
```

- 有效层为 0–15；有效调用把目标层写成 `disabled ? true : false` 并返回 true，包括重复设置。
- NULL、层 16 及以上返回 false，整个 state 字节不变。
- 所有层都可存储 flag，但只有层 0 的值参与门控；其他层的 flag 不改变自身或其他层权重。
- 不新增 getter；调用方可读取公开字段。
- 无动态分配、I/O、线程所有权或新依赖。

公开 `AnimationLayer` 和 `AnimBlendState` 固定布局变化，树内及外部调用方必须整体重编译；不承诺旧二进制 ABI 兼容。

## 4. 初始化、播放与门控语义

- `anim_blend_state_init` 将全部 16 层 flag 置 false，即默认允许 multilayer。
- `anim_layer_play` 对目标层先重置 flag=false，再按现有规则启动 clip；需要禁用时按 play → setter 顺序设置，模拟新动画参数默认 allow=1 后附加 flags。
- `anim_layer_stop` 和 crossfade 不重置 flag；stop 后保留当前门控状态。
- crossfade 的 from/to 共用目标层当前 flag，不支持两个 clip 各自持有不同 flags；完整独立 flags 留给 FIFO/transition。
- destroy 继续清零整个状态。

每次 evaluate 读取层 0 当前 flag：

- flag=false：层 1–15 保持现有有效权重。
- flag=true：层 1–15 的有效权重乘 0，因而 override 和 additive 都不贡献。
- 层 0 不乘门控，基础 clip 的输出保持不变。
- 门控与现有 clamp 后 layer weight、单位区间 additive weight、逐关节/整层 mask 和 crossfade 结果组合；不改变 clip 采样、事件或 IK 顺序。
- 默认 false 使全部旧输出和 golden 不变。

## 5. TDD 设计

先在现有 `test_animation` 中加入字段/API和行为测试，在缺字段和符号时取得真实编译 RED，再实现最小字段、初始化、play 重置、setter 和求值门控。新增用例放入现有测试二进制，不新增 CTest 注册。

1. **默认与 API 边界**：全部层默认 false；0–15 可写 true/false 和重复写；NULL、16、17、`UINT32_MAX` 原子失败；setter 只改目标 flag。
2. **真实门控**：层 0 基础姿态保持不变；层 1 和 15 的 override/additive 在层 0 禁用时分别回到基础/bind 结果，恢复后回到手算值；其他层 flag 不影响门控。
3. **组合与生命周期**：与 layer weight、additive weight、mask 和 crossfade 组合；play 重置目标 flag，stop 保持，重新 init 恢复 false。
4. **兼容性**：16 层、255 关节、整层/逐关节 mask、additive weight、事件、locomotion 和旧 golden 不修改期望值。

至少实际验证以下变异判红并精确恢复：默认 true、层 0 自身也被屏蔽、求值忽略门控、只屏蔽 override 或 additive 之一、错误使用非 0 层 flag、play 不重置、stop 错误重置、setter 接受非法层或修改其他层。

## 6. 验证与文档

实施时执行 focused 动画、公开 C++20 API 和 core_app locomotion、完整普通 CTest、独立 fuzz、ASan+UBSan+显式 LSan、库级 TSan、七项合同和最终 HEAD archive/clean。普通基线为 703 个 CTest 注册，fuzz 基线为 37，本切片新增注册数为 0；实际 PASS/SKIP/耗时按输出记录。

真实 GPU、动态 Cry 可执行差分和完整分数权重/FIFO 不属于本切片交付声明；未运行平台不得写成 PASS。不修改网络或 Snowflake pin。

同步更新：

- `docs/design/animation_extended.md`；
- `docs/design/core_style_runtime.md`；
- `docs/design/core_app_integration.md`；
- `docs/design/cryengine_parity.md`，新增独立二值 multilayer 条目；
- `docs/cross_engine/cryengine_parity_status.md`，新增第 84 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md`；
- `docs/Engine_Modules.md`，保留日期历史并更新当前公开布局；
- `docs/Implementation_Status.md`，只记录实际 RED/GREEN、变异、测试、审查和远端收据。

交付行锚定新 API 名称和实际生产提交 SHA；14 open、32 kept 和 9 个合同文档不变。当前文档必须继续列出分数汇总、from/to 独立 flags、动态 blending、FIFO 和完整 parity 缺口。

## 7. 完成标准与非目标

完成必须同时具有：缺字段/符号 RED、行为 GREEN、基础层保留与层 1–15 屏蔽证明、组合/生命周期和失败原子性、关键变异判红、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。远端前进时正常集成，禁止强推。

本切片不交付多基础动画分数权重汇总、from/to 独立 flags、全局任意浮点 multilayer setter、动态 blending、transition/FIFO、多 crossfade、原始越界权重、255 以上关节、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
