# Cry 兼容 16 层 CPU 动画混合容量 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将现有固定 CPU 动画混合、逐关节遮罩、crossfade、事件和相邻层 locomotion 从 8 层扩为 16 层（索引 0–15），保持 255 关节、旧低层行为和全部旧负例。

**Architecture:** 只扩大共享 `ANIM_MAX_LAYERS`，继续复用 `AnimBlendState.layers`、现有 API 和按层号求值路径；先让全部新增高层行为测试在 8 层生产代码上失败，再修改一个生产常量。每层 FIFO、额外 Cry 权重和完整动画调度不在本计划内。

**Tech Stack:** C11、`AnimationLayer`/`AnimBlendState`/`AnimLoco1D`、现有 C test harness、CTest、CMake、Clang ASan/UBSan/LSan/TSan、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-16-layers-design.md`；参考固定 CryENGINE v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-16-layers` 和分支 `animation-16-layers`，保留全部 sibling worktree；不 reset/rebase 已推送历史，不强推。
- 有效层为 **0–15**，层 16 及以上无效；有效关节保持 **0–254**，关节 255 及以上无效。
- 不新增公开函数；公开 struct 扩容要求树内和外部调用方整体重编译，不承诺旧二进制 ABI。
- 旧 `bone_mask` 的 0=不筛选、0–63 位选择、64–254 直通不变；逐关节启用位继续与它逻辑与。
- crossfade 仍为单全局槽，混合仍按层号升序；不实现每层 FIFO、多动画队列、多 crossfade 或额外 Cry 权重。
- 不改 GPU slot/shader、资产格式、网络 wire、core_app 资产链或 Snowflake；Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不得修改。
- 新用例只加入现有 `test_animation` 与 `test_anim_locomotion`，新增 CTest 注册数为 0；不预先登记最终测试耗时或远端状态。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须修复并范围化复审。
- 当前状态只能声称“16 层 CPU 混合与遮罩容量”；完整 virtual-layer FIFO/调度、255 以上关节、QNX、`#326` 和完整 CryENGINE parity 保持开放。

---

### Task 1: 16 层共享容量与全部高层行为

**Files:**
- Modify: `engine/src/animation/animation.h:20`
- Test: `engine/tests/test_animation.c`
- Test: `engine/tests/test_anim_locomotion.c`

**Interfaces:**
- Consumes: 现有 `AnimationLayer`、`AnimBlendState`、`AnimLoco1D`、`init_translation_clip`、`test_event_cb` 和 `init_constant_x_clip`。
- Produces: `#define ANIM_MAX_LAYERS        16`；现有动画 API 接受层 0–15，`anim_loco1d_init/apply` 接受相邻层对 14/15。

- [ ] **Step 1: 建立隔离树和未改测试基线**

```bash
git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD
# 必须输出 c72c6285fac34bd0e0f5c5086a1eb0468156d53d
cmake -S engine -B build-animation-16-layers \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-16-layers -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 \
  core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-16-layers \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-16-layers/test_animation
./build-animation-16-layers/test_anim_locomotion
```

预期四项 CTest 全过，现有直接计数分别为 animation **52/52**、locomotion **7/7**。若基线失败，停止本切片并记录实际失败，不修改期望逃避基线问题。

- [ ] **Step 2: 添加 16 层初始化、非法层原子性和 override 顺序 RED**

把下面测试加入 `test_animation.c` 的 `TEST_MAIN_BEGIN()` 之前。第一个测试先断言容量再直接访问高层数组，断言失败会立即返回，避免 8 层生产状态下越界读取。

```c
TEST(animation_16_layers_initialize_and_reject_layer_16)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    ASSERT_EQ(ANIM_MAX_LAYERS, 16u);
    for (u32 layer = 0u; layer < 16u; ++layer) {
        ASSERT_FLOAT_EQ(st.layers[layer].speed, 1.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[layer].weight, 0.0f, 0.0f);
        ASSERT_EQ(st.layers[layer].mode, ANIM_BLEND_OVERRIDE);
        ASSERT_TRUE(st.layers[layer].looping);
        ASSERT_FALSE(st.layers[layer].active);
        for (u32 joint = 0u; joint < 255u; ++joint)
            ASSERT_EQ(st.layers[layer].joint_enabled[joint], 1u);
    }
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, false));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 15u, 254u));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, true));

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 16u, 0u, false));
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 17u, 0u, false));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 16u, 0u));
    anim_layer_play(&st, 16u, 0u, 1.0f, false);
    anim_layer_set_weight(&st, 16u, 1.0f);
    anim_layer_set_bone_mask(&st, 16u, 1u);
    anim_layer_set_mode(&st, 16u, ANIM_BLEND_ADDITIVE);
    anim_layer_stop(&st, 16u);
    anim_crossfade(&st, 16u, 1u, 1.0f);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(high_layers_preserve_override_order)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 7u, 1u, 1.0f, false);
    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_weight(&st, 0u, 1.0f);
    anim_layer_set_weight(&st, 7u, 0.5f);
    anim_layer_set_weight(&st, 8u, 0.5f);
    anim_layer_set_weight(&st, 15u, 0.25f);
    ASSERT_EQ(st.layer_count, 16u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    /* 4 -> lerp(4,8,.5)=6 -> lerp(6,4,.5)=5 -> lerp(5,8,.25)=5.75. */
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.75f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 3: 添加层 15、关节 254、additive 与旧掩码组合 RED**

```c
TEST(layer_15_additive_and_joint_254_mask)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    init_translation_clip(&g_clips[0], 254u, 1.0f, 5, 0, 0, 5, 0, 0);
    init_translation_clip(&g_clips[1], 254u, 1.0f, 3, 0, 0, 3, 0, 0);
    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_EQ(st.layer_count, 16u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 6.5f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, false));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 8u, 254u));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 14u, 254u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 5.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, true));
    anim_layer_set_bone_mask(&st, 15u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 6.5f, 1e-6f);
    anim_layer_set_bone_mask(&st, 15u, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 6.5f, 1e-6f);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 15u, 255u, false));
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 4: 添加层 15 crossfade、单槽冲突和层 8/15 事件 RED**

```c
TEST(layer_15_crossfade_and_high_layer_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 0, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 30, 0, 0, 30, 0, 0);
    anim_clip_add_event(&g_clips[0], 0.25f, "high_layer");
    ASSERT_EQ(g_clips[0].event_count, 1u);
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);

    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    anim_crossfade(&st, 15u, 1u, 1.0f);
    ASSERT_EQ(st.layer_count, 16u);
    ASSERT_TRUE(st.crossfade.active);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 1e-5f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "high_layer");
    ASSERT_FLOAT_EQ(g_evt_time, 0.25f, 0.001f);
    anim_blend_evaluate(&st, 0.6f, g_clips, 3u);
    ASSERT_FALSE(st.crossfade.active);
    ASSERT_EQ(st.layers[15].clip_index, 1u);
    ASSERT_EQ(g_evt_count, 1);

    anim_crossfade(&st, 15u, 0u, 1.0f);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    ASSERT_FALSE(st.crossfade.active);
    anim_crossfade(&st, 15u, 1u, 1.0f);
    anim_layer_stop(&st, 15u);
    ASSERT_FALSE(st.crossfade.active);

    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    anim_crossfade(&st, 15u, 1u, 1.0f);
    anim_crossfade(&st, 8u, 2u, 1.0f);
    ASSERT_EQ(st.layers[15].clip_index, 1u);
    ASSERT_EQ(st.crossfade.layer_index, 8u);
    ASSERT_TRUE(st.crossfade.active);

    anim_blend_state_init(&st, 4u);
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_blend_evaluate(&st, 0.6f, g_clips, 3u);
    ASSERT_EQ(g_evt_count, 1);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 5: 添加 locomotion 14/15 与层 15 原子拒绝 RED**

把下面测试放在 `test_anim_locomotion.c` 的 `init_constant_x_clip` 之后、`TEST_MAIN_BEGIN()` 之前：

```c
TEST(loco_uses_layers_14_and_15)
{
    init_constant_x_clip(&g_loco_clips[0], 2.0f);
    init_constant_x_clip(&g_loco_clips[1], 6.0f);
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 14u, samples, 2u));
    AnimBlendState state;
    anim_blend_state_init(&state, 4u);
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_EQ(state.layer_count, 16u);
    ASSERT_EQ(state.layers[14].clip_index, 0u);
    ASSERT_EQ(state.layers[15].clip_index, 1u);
    ASSERT_FLOAT_EQ(state.layers[14].weight, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(state.layers[15].weight, 0.25f, 1e-6f);
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2u);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5f);

    AnimLoco1D rejected;
    memset(&rejected, 0x33, sizeof(rejected));
    ASSERT_FALSE(anim_loco1d_init(&rejected, 15u, samples, 2u));
    const unsigned char *bytes = (const unsigned char *)&rejected;
    for (u32 i = 0u; i < sizeof(rejected); ++i) ASSERT_EQ(bytes[i], 0x33u);

    AnimBlendState before;
    memcpy(&before, &state, sizeof(state));
    loco.layer = 15u;
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_TRUE(memcmp(&before, &state, sizeof(state)) == 0);
    anim_blend_state_destroy(&state);
}
```

在 `test_animation.c` 的测试列表开头注册：

```c
RUN_TEST(animation_16_layers_initialize_and_reject_layer_16);
RUN_TEST(high_layers_preserve_override_order);
RUN_TEST(layer_15_additive_and_joint_254_mask);
RUN_TEST(layer_15_crossfade_and_high_layer_events);
```

在 `test_anim_locomotion.c` 的测试列表末尾、`TEST_MAIN_END()` 前注册：

```c
RUN_TEST(loco_uses_layers_14_and_15);
```

- [ ] **Step 6: 构建并确认全部新增行为真实 RED**

```bash
cmake --build build-animation-16-layers -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-16-layers \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
./build-animation-16-layers/test_animation
./build-animation-16-layers/test_anim_locomotion
```

预期两个 CTest 都 exit 1；animation 的四个新用例和 locomotion 的一个新用例失败，52 个旧 animation 与 7 个旧 locomotion 用例继续通过。必须保存实际输出；若只有编译失败，先修正测试代码使其可运行并得到行为 RED。

- [ ] **Step 7: 最小生产实现**

`engine/src/animation/animation.h` 只做：

```c
#define ANIM_MAX_LAYERS        16
```

不逐函数把 8 改成 16，不改 `anim_locomotion.c` 或 `animation.c` 算法。它们已经共享该常量。

- [ ] **Step 8: GREEN、旧兼容和提交**

```bash
cmake --build build-animation-16-layers -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 \
  core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-16-layers \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-16-layers/test_animation
./build-animation-16-layers/test_anim_locomotion
git diff --check
git add engine/src/animation/animation.h \
  engine/tests/test_animation.c engine/tests/test_anim_locomotion.c
git commit -m "feat: support 16 CPU animation layers"
```

预期四项 CTest 全过，直接 animation **56/56**、locomotion **8/8**；旧 golden hash 和测试期望不变。取得生产提交完整 SHA，交给审查者与后续台账步骤。

- [ ] **Step 9: 独立任务审查**

派生新 reviewer 检查 Task 1 diff 和实际 RED/GREEN 输出：16/15 边界、初始化覆盖、手算 5.75/6.5/2.625、事件次数、单槽 crossfade、旧掩码、255 关节、原子失败和无额外生产改动。Critical/Important 逐项修复，相关测试重新 RED→GREEN，并派生范围化复审。

### Task 2: 变异敏感性、当前文档与交付台账

**Files:**
- Modify only during mutation and restore exactly: `engine/src/animation/animation.h`
- Modify only during mutation and restore exactly: `engine/src/animation/animation.c`
- Modify only during mutation and restore exactly: `engine/src/animation/anim_locomotion.c`
- Modify: `engine/tests/test_status_ledger.py`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1 生产 SHA、四项 focused GREEN、56/56 与 8/8。
- Produces: 第 **81** 个 delivered“Cry兼容16层CPU动画混合容量”；14 open、32 kept 和 9 个合同文档保持不变。

- [ ] **Step 1: 五种生产变异必须判红并精确恢复**

在 Task 1 已提交的干净树上依次单独变异，每次只运行指定测试，随后用 Edit 恢复原源码；最终 `git diff` 不得残留生产变异。

1. `ANIM_MAX_LAYERS` 改回 8：四个新 animation 用例与 locomotion 14/15 用例 RED。
2. `anim_blend_state_init` 初始化循环上界临时改 `8u`，但宏保持 16：`animation_16_layers_initialize_and_reject_layer_16` RED。
3. evaluate 循环临时增加 `&& li < 8u`：override、additive、crossfade/event 和 locomotion 姿态 RED。
4. `layer_includes_bone` 临时删除 `!layer->joint_enabled[bone]` 条件：层 15/254 禁用断言及旧逐关节用例 RED。
5. `anim_loco1d_init` 的层检查临时改 `layer >= 8u`：`loco_uses_layers_14_and_15` RED。

每轮运行：

```bash
cmake --build build-animation-16-layers -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-16-layers \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

恢复五项后重跑两项，必须 GREEN；再跑四项 focused。若某变异等价而不红，不删除原测试，记录等价原因并增加能区分行为的断言后重新执行 RED→GREEN。

- [ ] **Step 2: 先改交付合同并取得唯一缺行 RED**

取得实际引入 `#define ANIM_MAX_LAYERS        16` 的八位生产 SHA，不能使用可能位于其后的测试或文档修复提交：

```bash
TASK1_SHA8=$(git log --reverse --format='%H' \
  -G'^#define ANIM_MAX_LAYERS[[:space:]]+16$' -- engine/src/animation/animation.h \
  | head -n 1 | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容16层CPU动画混合容量'),\n" "$TASK1_SHA8"
```

使用 Edit 把命令实际打印的完整 tuple 加到 `test_status_ledger.py` 的 `('467bfb17', 'Cry兼容255关节容量')` 后，不使用手写或猜测 SHA。

```bash
python3 engine/tests/test_status_ledger.py
```

预期 exit 1，唯一 finding 是 `cryengine_parity_status.md` 缺“Cry兼容16层CPU动画混合容量”行；实际为 80 个文档 delivered 对 81 个合同要求，14 open、32 kept 不变。

- [ ] **Step 3: 同步当前文档并使台账 GREEN**

在 `cryengine_parity_status.md` 的 255 关节行后插入由下面命令实际打印的完整行；使用 Edit 原样插入，不手写或猜测 SHA：

```bash
printf '| Cry兼容16层CPU动画混合容量 | `%s` | `engine/src/animation/animation.h` | `#define ANIM_MAX_LAYERS        16` | `test_animation` |\n' "$TASK1_SHA8"
```

其余文档写入以下已验证事实，不预写全量或远端结果：

- 16 层、索引 0–15、255 关节、层 16 和关节 255 拒绝；旧低层 API/golden/掩码不变。
- 高层 override 顺序、additive、单槽 crossfade、事件和 locomotion 14/15；15 起点 locomotion 因需要层 16 而失败且原子。
- 公开 struct 扩容及整体重编译；无动态分配。
- `docs/design/cryengine_parity.md` 新增 `CRY-ANIM-LAYER-CAPACITY-001`，引用 `SkeletonAnim.h:27`、`SkeletonAnim.cpp:203-245`、`SkeletonAnim_Queue.cpp:86-87,428-433` 和 `CommandBuffer_Create.cpp:211-213,631-654,671-674`，证据只写 source-derived + unit/CTest。
- `docs/Engine_Modules.md` 示例改为 `ANIM_MAX_LAYERS 16`、`ANIM_MAX_JOINTS 255`，数组名称若与当前头文件不同则同步为当前 `AnimationLayer`/`Vec3` 表示。
- `Implementation_Status.md` 记录真实五个新测试 RED、一次共享常量 GREEN、五项变异和 focused 数字。
- 所有当前说明继续保留每层 FIFO、多动画队列、额外 Cry 权重、动态参考差分和完整 parity 为开放项；历史日期段落不改写。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **81 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **81 rows + 0 findings**。

- [ ] **Step 4: 提交文档与台账**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record 16 layer animation capacity"
```

### Task 3: 完整门禁、独立审查、普通集成与远端收据

**Files:**
- Modify as required by review or actual results: `docs/Implementation_Status.md`
- Modify as required by actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify only to keep current design truthful: Task 2 的当前设计文档
- Modify only if review finds a Task 1 defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、五项变异和 81-row 台账。
- Produces: 完整验证证据、whole-branch 审查、最终 HEAD 普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: 配置并运行 ASan/UBSan/LSan 与 TSan focused**

```bash
cmake -S engine -B build-a16-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a16-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 \
  core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a16-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-a16-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a16-tsan -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-a16-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**。保留真实工具诊断；不得关闭 LSan 或把工具失败写成产品 PASS。若既有外部驱动需要 suppression，只能复用仓内已有规则并如实记录。

- [ ] **Step 2: 默认全量构建、完整 CTest、fuzz 与七项合同**

```bash
cmake --build build-animation-16-layers -j2
cmake -S engine -B build-a16-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a16-fuzz -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  test_core_app_checkpoint_mutator \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-animation-16-layers \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-a16-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-16-layers \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

本切片新增 CTest 注册数为 0，本次主工作树和隔离干净配置均实测普通注册基线为 **703**；最终必须保持 703、0 FAIL，四个既有条件 SKIP 逐项核对，实际 PASS 数与耗时只按最终输出记录。独立 fuzz 配置已实测注册 **37**，预期 **37/37**；合同预期 **7/7**。只有实际输出符合才能写入文档；新失败必须归因，不能把 SKIP 当 PASS。

- [ ] **Step 3: whole-branch 审查与修复波次**

新 reviewer 检查从计划基线到最终 HEAD 的全部 diff，重点：一个生产常量、16/15 与 255/254 不混淆、公开 struct 重编译、低层 golden、单槽 crossfade、locomotion 14/15、完整 FIFO 未伪称交付、文档计数和 Snowflake pin。

Critical/Important 逐项修复；行为修复先增加或恢复能判红的测试，再改生产代码，重跑 focused、相关完整门禁并范围化复审。审查无剩余阻断项后才进入集成。

- [ ] **Step 4: 最终 HEAD archive/clean 验证**

对最终 HEAD 建立不含 `.git` 的 archive 并构建 `core_app`，再建立独立 clean clone；以下目录均固定在本切片工作树内，执行前确认它们只属于本验证：

```bash
rm -rf build-a16-archive-src build-a16-archive \
  build-a16-clean-src
mkdir build-a16-archive-src
git archive HEAD | tar -x -C build-a16-archive-src
test ! -e build-a16-archive-src/.git
cmake -S build-a16-archive-src/engine -B build-a16-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a16-archive -j2 --target core_app
ctest --test-dir build-a16-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-16-layers \
  "$PWD" build-a16-clean-src
cmake -S build-a16-clean-src/engine -B build-a16-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a16-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a16-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 的 compat/config 注册若为 0，则写构建成功和注册 0，不写 2/2；clean 必须实际 **2/2 PASS**。验证后删除 `build-a16-archive-src`、`build-a16-archive` 和包含内部 `r` 构建目录的 `build-a16-clean-src` 这三个固定顶层目录，不把构建产物带入提交。

- [ ] **Step 5: 普通 fast-forward、推送与远端核对**

```bash
cd /home/timeshift/opensource/break
git status --short
git fetch origin master
git rev-parse origin/master
```

若远端前进，先调查并普通集成，绝不强推。主工作树在计划提交之后无其他本地提交时：

```bash
git merge --ff-only animation-16-layers
git push origin master
test "$(git ls-remote origin refs/heads/master | cut -f1)" = "$(git rev-parse HEAD)"
```

推送后按实际 run/job/step 收集主 CI、Windows、Proton、QUIC、Snowflake 和平台 GPU 状态；skipped/cancelled/not triggered 均为 NOT RUN，不把 Windows/Proton 工作流成功写成 16 层 D3D12/Metal 实机验收。本 CPU 切片不要求重跑 joint254 GPU，但也不能撤回既有证据或改写历史。

- [ ] **Step 6: 最终文档收据、复验和普通推送**

把最终生产 SHA、完整 CTest、focused、sanitizer、fuzz、合同、审查、archive/clean 和实际远端状态追加到 `Implementation_Status.md` 与当前状态文档。纯收据提交后运行七项合同，必须 **7/7 PASS**，普通推送并用 `git ls-remote` 核对；收据提交自身 CI 不循环追加。

- [ ] **Step 7: 只清理本切片资源**

确认主工作树与远端一致且干净后，删除本切片临时 SDD 状态，执行：

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-16-layers
git worktree prune
git branch -d animation-16-layers
git status --short --branch
```

保留所有 sibling worktree。每层 FIFO/调度、完整 CryAnimation、255 以上关节、多平台真实 GPU、QNX、`#326` 和完整 CryENGINE parity 继续开放，长期 goal 不 complete。
