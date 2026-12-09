# Animation 全关节逐层遮罩设计

日期：2026-12-10
状态：Task 1–2 已按 TDD 实现并提交；独立复审无剩余 Critical/Important，评审覆盖补强已落入测试与计划。全部 fuzz、适用 sanitizer、完整普通构建与 647 项 CTest（0 失败、4 项条件跳过）、no-tests 构建均已完成；最终 HEAD 合同与远端交付仍在进行。长期 CryENGINE parity 目标保持进行中。

## 1. 目标与参考证据

长期目标是与 CryENGINE 行为一致。本切片只解决 `AnimationLayer` 的 64 位遮罩无法逐骨选择 64–127 号关节的问题，并补齐参考实现已有的“显式禁用”能力，不改动画 wire、资源编解码、GPU 蒙皮、IK 或骨骼容量。

固定参考为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/SkeletonAnim.cpp:203-206` 为每个实际关节初始化 `0xffff`，即各层默认启用。
- 同文件 `:213-223` 以 `joint` 和 `layer` 读写一个位；显式 `val=0` 清除该层启用位。
- `CryCommon/ICryAnimation.h:842` 暴露按名称、层和启用值的 `SetJointMask`。
- `CommandBuffer_Create.cpp:671-673` 把对应关节/层的位送入采样掩码，0 不是“全部启用”的别名。

Break 当前 `animation.h:11` 只允许 0–63，`animation.c:92-95` 对更高关节直接返回 true，且旧 `bone_mask=0` 表示不筛选。骨架上限是 `SKELETON_MAX_JOINTS=128`，混合层上限仍为 8。本切片不声称实现 Cry 的全部 virtual-layer 体系。

## 2. 方案比较

1. **直接以两个 `u64` 替换旧字段。** 改动最小，但沿用 mask 0=全部，仍不能表达参考的显式禁用；直接改 0 的含义又会破坏现有调用与金标准。
2. **采用：每层增加固定 128 项启用数组，与旧位掩码组合。** 新 API 默认全部启用，可独立禁用/恢复任意 0–127 关节；旧 `bone_mask` 的 0=全部和既有低关节行为保持不变。代价是每层固定增加 128 字节，且需要清楚定义两个入口的组合关系。
3. **动态位图或按名称解析。** 可节省少量存储或更接近 Cry 的字符串入口，但破坏当前无动态分配约束，并引入名称表生命周期；本切片不采用。

选择方案 2，因为兼容现有行为与覆盖参考语义必须同时成立。新 API 是明确的逐关节控制面，不把旧接口的不同零值语义冒充为参考等价。

## 3. 数据布局与 API

`AnimationLayer` 新增：

```c
u8 joint_enabled[ANIM_BLEND_MAX_BONES];
```

`AnimBlendState` 仍完全固定尺寸，不动态分配。新增：

```c
bool anim_layer_set_joint_enabled(AnimBlendState *state, u32 layer,
                                  u32 joint, bool enabled);
bool anim_layer_joint_enabled(const AnimBlendState *state,
                              u32 layer, u32 joint);
```

约束：

- `anim_blend_state_init()` 对八层、全部 128 项都写 1；不能因初始 `bone_count` 较小而留下未初始化项。
- 有效 set 写入 `enabled ? 1 : 0` 并返回 true，包括重复设置相同值。NULL、`layer>=8`、`joint>=bone_count` 或 `joint>=128` 返回 false，不改变状态。
- getter 对同样非法输入返回 false；有效关节返回实际 0/1。
- destroy 继续清零整个状态；不引入资源所有权或新线程。
- 旧 `anim_layer_set_bone_mask()` 签名、字段和无效 layer 处理不变。

## 4. 混合语义

最终包含条件是“新逐关节启用 **且** 旧位掩码允许”：

1. 新启用位为 0 时，该层不采样/贡献此关节，无论旧掩码为何。
2. 新启用位为 1 且旧 `bone_mask=0` 时允许，保持旧零值行为。
3. 旧掩码非零且关节 0–63 时仍由原 bit 决定；64–127 不受旧位掩码限制，保持现有高关节直通行为。
4. 所有输入仍受 `bone_count<=128` 上限约束；越界读取/写入和 64 位移位均不允许。

默认新位全 1，因此未调用新 API 的动画输出、确定性哈希和现有事件/IK 顺序必须不变。新 API 只改变目标层的关节贡献，不修改其他层、clip 时间、权重、crossfade 或事件。

## 5. 错误与兼容性

非法输入仅返回 false，不写局部或全局状态。无分配失败、I/O、网络或平台分支。旧调用不需要迁移；需要参考式显式禁用的调用方改用新 API。文档必须区分“旧位掩码兼容入口”和“逐关节启用入口”，不得笼统称二者零值相同。新增数组使每层增加 128 字节、`AnimBlendState` 增加 1024 字节并移动后续字段偏移；树内静态链接调用方全部重编译，旧二进制调用方也必须重编译，本项不声称二进制 ABI 兼容。公共 C++20 测试只是一般回归，不能冒充新头的直接 C++ 或 ABI 证明。

本项是 CPU 混合层行为，不把现有软件/CI 渲染结果写成真实 GPU 验收，也不扩展到 16 个 Cry virtual layers、动画资源格式或跨平台实体机结论。

## 6. TDD 与验收

先新增测试并观察缺 API/桩行为 RED，再实现最小代码：

- 初始化后 0、63、64、127 在每个层均启用；destroy 后查询为 0。
- 对 64 和 127 分别禁用、查询、恢复；其他关节及其他层不变。
- 新启用位为 0 时，即使旧 mask=0 也排除该关节；重新启用后恢复采样贡献。
- 高关节只禁用目标层，另一层仍按原权重贡献，证明不是全局关节开关。
- 旧 0/63 位掩码、mask=0、全零新位和高低混合组合都有直接断言；既有动画金标准不修改期望值。
- NULL、层 8、关节等于/大于 bone_count、128 均 false 且状态不变；有效重复 set 返回 true。
- 至少把“64–127 永远包含”和“禁用后立即恢复包含”两种变异实际判红，再恢复。

验证依次包括 `test_animation`、相关动画/公共 API 回归、全部 fuzz、适用的 ASan+UBSan/LSan 与库级 TSan、完整普通 CTest、no-tests 和最终 HEAD archive。只有实际输出才能写入状态文档。

## 7. 文档与完成标准

实施同步更新 `docs/design/animation_extended.md`、`docs/design/cryengine_parity.md`、`docs/cross_engine/missing_capabilities.md` 和 `docs/Implementation_Status.md`。历史记录保持原貌，当前状态不得再写“只能逐骨选择 0–63”。

完成必须同时有：真实 RED→GREEN、兼容/非法/高关节/分层证明、完整验证、独立评审无剩余 Critical/Important、最终 HEAD 合同和实际远端状态。即使全部完成，也只关闭这个动画遮罩缺口，不关闭完整 CryENGINE parity。
