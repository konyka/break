# Animation 整层关节遮罩设计

日期：2026-12-28
状态：Task 1–3 已按 TDD 实现、独立审查并普通推送；完整本地门禁、合并复验及实际远端收据见 `docs/Implementation_Status.md`。本切片只关闭整层关节遮罩，长期 CryENGINE parity 目标保持进行中。
基线：`051dbab37840f40977e0dcc991fdc57912f3dffe`。

## 1. 目标与参考证据

长期目标是与 CryENGINE 行为一致。本切片只补齐 Cry 已有的整层关节启用/禁用入口，使调用方不必逐个关节循环，同时保留参考的整数低数位语义。16 层 CPU 混合容量和 255 关节容量已经交付，本切片不重复扩容。

参考固定为 CryENGINE v3.1.2 Build 1742：

- `CryAnimation/SkeletonAnim.cpp:203-206` 将每个实际关节的 16 层位默认置为启用。
- `CryAnimation/SkeletonAnim.cpp:218-223` 通过 `val & 0x1` 写入目标层位，因此偶数值禁用、奇数值启用。
- `CryAnimation/SkeletonAnim.cpp:237-245` 的 `SetLayerMask` 拒绝层 16 及以上，对当前全部关节调用同一写位操作，并返回成功。
- `CryAnimation/CommandBuffer_Create.cpp:671-674` 将目标关节/层位送入实际采样遮罩。

Break 当前有 `anim_layer_set_joint_enabled(state, layer, joint, bool enabled)` 和旧 `anim_layer_set_bone_mask(state, layer, u64 mask)`，没有整层逐关节启用入口。旧 `bone_mask=0` 表示不筛选、非零 mask 只覆盖关节 0–63，不能模拟 Cry 的整层显式禁用。

本切片只交付整层关节遮罩，不声称每层 FIFO、多动画队列、额外 Cry 权重、完整 virtual-layer 调度或完整 CryAnimation 已完成。

## 2. 方案比较

1. **采用：新增整层 API，参数使用 `u8 value` 并按 `value & 1u` 写入。** 同时满足明确的全关节操作和参考整数语义；实现复用现有固定数组，无状态布局变化。
2. **新增 `bool enabled` 便捷接口。** 与现有逐关节布尔 API 更一致，但 C 调用边界会把任意非零整数转成 true，使 Cry 的 `nVal=2` 从禁用变成启用，不满足本切片的参考等价目标。
3. **复用旧 64 位 `bone_mask` 或让调用方自行循环。** 前者无法改变高关节且零值语义冲突；后者虽能组合出结果，却没有参考式的单层成功/失败边界，也不能提供集中验证的公开能力。

选择方案 1，因为行为等价和现有兼容性可以同时保留，无需改动混合算法或数据结构。

## 3. 公开 API 与数据布局

新增：

```c
bool anim_layer_set_all_joints_enabled(AnimBlendState *state,
                                       u32 layer, u8 value);
```

返回 true 表示层和 state 有效，不表示 `value` 非零；返回 false 表示 NULL state 或 `layer>=ANIM_MAX_LAYERS`。

不新增 getter，不改变 `AnimationLayer`、`AnimBlendState` 或其他公开 struct 的字段和布局。继续使用每层 `joint_enabled[ANIM_BLEND_MAX_BONES]`，其中 `ANIM_BLEND_MAX_BONES == SKELETON_MAX_JOINTS == 255`、`ANIM_MAX_LAYERS == 16`。

无动态分配、I/O、线程所有权、资源生命周期或新依赖。

## 4. 写入语义与边界

实现先验证 state 和 layer，再计算 `enabled = value & 1u`，最后只写当前 `state->bone_count` 个字节：

```c
memset(state->layers[layer].joint_enabled, enabled,
       state->bone_count * sizeof(state->layers[layer].joint_enabled[0]));
```

`anim_blend_state_init` 已把 `bone_count` 截断到 255，因此写入长度始终受固定数组容量约束。

- 有效层为 **0–15**，当前有效关节为 **0..bone_count-1**，最大为 254。
- `value=0` 和 `value=2` 禁用全部当前关节；`value=1` 和 `value=3` 启用全部当前关节。其余值同样只取最低位。
- 只修改目标层前 `bone_count` 个 `joint_enabled` 字节。其他层、旧 `bone_mask`、clip、时间、速度、权重、模式、crossfade、事件回调及超出当前 `bone_count` 的存储不变。
- 重复调用返回 true 且幂等；先逐关节产生混合位图后，整层操作覆盖当前所有位。
- `bone_count=0` 是有效空骨架：有效层返回 true，执行零长度写入，state 字节不变。destroy 后的零状态同样安全地表现为空状态，不引入独立有效位。
- NULL、层 16、17、`UINT32_MAX` 返回 false，整个 state 保持字节不变。

## 5. 混合与兼容语义

最终包含条件仍是“逐关节启用位允许 **且** 旧 `bone_mask` 允许”：

- 整层禁用后，即使旧 mask=0，目标层的全部当前关节也不贡献姿态。
- 整层恢复后，旧 mask=0 时不筛选；非零旧 mask 对关节 0–63 的位选择和 64–254 直通规则不变。
- 目标层整层操作不影响其他层的贡献，禁用父关节不隐式变成子树开关。
- 16 层、255 关节、单全局 crossfade、事件顺序、override/additive 公式和旧 golden 不变。
- 旧逐关节 API 继续使用 bool；本切片不改它的签名，也不把新 API 的 `u8 value` 规则倒灌到旧调用方。

## 6. TDD 设计

先在现有 `test_animation` 中增加测试，生产头文件和实现尚无新符号时取得真实编译 RED；随后增加最小声明和实现取得行为 GREEN。新增用例放入现有测试二进制，不新增 CTest 注册。

1. **整层位图与低数位**：在 255 关节状态上先制造混合位图，层 15 分别写 0、2、1、3，逐项检查 0、63、64、128、254 和全部当前位；重复调用、其他层隔离和旧 mask 不变。
2. **当前数量与失败原子性**：较小 `bone_count` 下验证只写当前项，尾部哨兵不变；NULL、16、17、`UINT32_MAX` 均 false 且整个 state 不变；空骨架有效调用 true 且字节不变。
3. **真实混合**：用常量 clip 覆盖低关节和关节 254，整层禁用后输出 bind pose，恢复后得到手算值；旧 mask 非零时低位筛选和高位直通保持，另一层仍可贡献。
4. **兼容性**：现有 16 层、255 关节、64 位 mask、事件、crossfade、locomotion 和 golden 测试不修改期望值。

至少实际验证以下变异判红并精确恢复：忽略最低位而直接按非零判断、只写 `bone_count-1` 项、写入所有 255 项而不顾当前数量、同时修改其他层、接受层 16、绕过整层启用位的混合路径。不得把测试增强写在首次 GREEN 之后来替代真实 RED。

## 7. 验证与文档

实施时依次执行 focused 动画、公开 C++20 API 和 core_app locomotion、完整普通 CTest、独立 fuzz、适用的 ASan+UBSan+显式 LSan、库级 TSan、七项合同和最终 HEAD archive/clean。当前普通干净配置基线为 703 个 CTest 注册，本切片新增注册数为 0；实际 PASS/SKIP/耗时只按最终输出记录。

真实 GPU 和动态 Cry 可执行差分不是本 CPU API 切片的交付前提；未运行平台不得写成 PASS。网络继续使用固定 Snowflake pin，本切片不修改网络或 Snowflake。

同步更新：

- `docs/design/animation_extended.md`；
- `docs/design/core_style_runtime.md`；
- `docs/design/core_app_integration.md`；
- `docs/design/cryengine_parity.md`，新增独立整层遮罩条目；
- `docs/cross_engine/cryengine_parity_status.md`，新增第 82 个 delivered 行；
- `docs/cross_engine/missing_capabilities.md`；
- `docs/Engine_Modules.md`，保留日期历史并追加当前 API；
- `docs/Implementation_Status.md`，只记录实际 RED/GREEN、变异、测试、审查和远端收据。

交付行锚定新 API 名称和实际生产提交 SHA；14 open、32 kept 和 9 个合同文档保持不变。历史日期段落不改写，当前状态必须继续区分整层遮罩与完整 virtual-layer FIFO/调度。

## 8. 完成标准与非目标

完成必须同时具有：缺符号 RED、行为 GREEN、低数位/高关节/空骨架/失败原子性证明、关键变异判红、完整验证、独立审查无剩余 Critical/Important、最终 HEAD 合同、普通推送和实际远端核对。远端前进时正常集成，禁止强推。

本切片不交付每层 FIFO、多动画队列、额外 Cry 权重、多 crossfade、完整动画图、255 以上关节、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 或完整 CryENGINE parity。长期 goal 不因此标记 complete。
