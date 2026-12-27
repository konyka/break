# Cry 兼容整层关节遮罩 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 新增 Cry `SetLayerMask` 等价的整层关节启用/禁用 API，保留 `value & 1`、16 层、255 关节、旧掩码和真实混合兼容行为。

**Architecture:** 在现有 `AnimationLayer.joint_enabled` 上提供单个固定长度写入入口，不增加状态字段或混合分支。先让两个真实行为测试因缺符号失败，再添加最小声明与实现；后续用安全变异、文档台账和完整门禁交付。

**Tech Stack:** C11、`AnimationLayer`/`AnimBlendState`、现有 C test harness、CTest、CMake、Clang ASan/UBSan/LSan/TSan、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-whole-layer-mask-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-whole-layer-mask` 和同名分支，保留全部 sibling worktree；不 reset/rebase 已推送历史，不强推。
- 新 API 精确为 `bool anim_layer_set_all_joints_enabled(AnimBlendState *, u32 layer, u8 value)`；返回 true 表示 state/layer 有效，不表示 value 非零。
- 有效层 **0–15**；只写当前 `bone_count` 个关节，最大索引 **254**。NULL、层 16 及以上失败且整个 state 不变；空骨架成功且零写入。
- `value & 1u`：0/2 禁用，1/3 启用，其余值同样只取最低位；旧逐关节 API 继续接受 bool。
- 其他层、旧 `bone_mask`、clip/时间/权重/模式/crossfade/事件和超出当前 `bone_count` 的存储不变；公开 struct 布局不变。
- 不改混合算法、GPU、资产、网络、core_app 资产链或 Snowflake；Snowflake 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。
- 新用例只加入现有 `test_animation`，新增 CTest 注册数为 0；普通干净配置基线为 **703**，独立 fuzz 为 **37**。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须修复并范围化复审。
- 每层 FIFO、多动画队列、额外 Cry 权重、完整 virtual-layer 调度、QNX、`#326` 和完整 CryENGINE parity 保持开放。

---

### Task 1: 整层关节遮罩 API 与真实混合行为

**Files:**
- Modify: `engine/src/animation/animation.h`
- Modify: `engine/src/animation/animation.c`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: 现有 `joint_enabled[255]`、16 层、`anim_layer_set_joint_enabled`、`anim_layer_set_bone_mask`、`init_translation_clip` 和 `anim_clip_add_channel`。
- Produces: `bool anim_layer_set_all_joints_enabled(AnimBlendState *, u32 layer, u8 value)`。

- [ ] **Step 1: 建立隔离树和未改基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-layer-mask \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-layer-mask -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-mask \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-layer-mask/test_animation
```

预期 focused **4/4 PASS**、direct animation **56/56**。若基线失败，停止并记录实际失败，不修改期望逃避问题。

- [ ] **Step 2: 添加整层位图、低数位、当前数量和失败原子性测试**

把下面测试加入 `test_animation.c` 的 `TEST_MAIN_BEGIN()` 之前：

```c
TEST(whole_layer_joint_mask_values_and_atomic_bounds)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 14u, 64u, false));
    const u64 legacy_mask = (1ULL << 0) | (1ULL << 63);
    anim_layer_set_bone_mask(&st, 15u, legacy_mask);
    const u8 values[4] = {0u, 2u, 1u, 3u};
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, values[i]));
        ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, values[i]));
        const u8 expected = (u8)(values[i] & 1u);
        for (u32 joint = 0u; joint < 255u; ++joint)
            ASSERT_EQ(st.layers[15].joint_enabled[joint], expected);
        ASSERT_FALSE(anim_layer_joint_enabled(&st, 14u, 64u));
        ASSERT_EQ(st.layers[15].bone_mask, legacy_mask);
    }

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(NULL, 0u, 0u));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(&st, 16u, 0u));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(&st, 17u, 1u));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(&st, UINT32_MAX, 1u));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    AnimBlendState small;
    anim_blend_state_init(&small, 4u);
    memset(small.layers[15].joint_enabled + 4u, 0xa7, 251u);
    memset(small.layers[14].joint_enabled, 0x5c, 255u);
    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&small, 15u, 0u));
    for (u32 joint = 0u; joint < 4u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 0u);
    for (u32 joint = 4u; joint < 255u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 0xa7u);
    for (u32 joint = 0u; joint < 255u; ++joint)
        ASSERT_EQ(small.layers[14].joint_enabled[joint], 0x5cu);
    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&small, 15u, 3u));
    for (u32 joint = 0u; joint < 4u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 1u);
    for (u32 joint = 4u; joint < 255u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 0xa7u);
    anim_blend_state_destroy(&small);

    AnimBlendState empty;
    anim_blend_state_init(&empty, 0u);
    memcpy(&before, &empty, sizeof(empty));
    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&empty, 15u, 2u));
    ASSERT_TRUE(memcmp(&before, &empty, sizeof(empty)) == 0);
    anim_blend_state_destroy(&empty);
}
```

- [ ] **Step 3: 添加整层遮罩驱动真实姿态的测试**

```c
TEST(whole_layer_joint_mask_controls_evaluated_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    const f32 times[2] = {0.0f, 1.0f};
    const f32 v63[2][4] = {{6, 0, 0, 0}, {6, 0, 0, 0}};
    const f32 v64[2][4] = {{8, 0, 0, 0}, {8, 0, 0, 0}};
    const f32 v254[2][4] = {{10, 0, 0, 0}, {10, 0, 0, 0}};
    anim_clip_add_channel(&g_clips[0], 63u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)v63);
    anim_clip_add_channel(&g_clips[0], 64u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)v64);
    anim_clip_add_channel(&g_clips[0], 254u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)v254);
    init_translation_clip(&g_clips[1], 1u, 1.0f, 12, 0, 0, 12, 0, 0);
    anim_layer_play(&st, 14u, 1u, 1.0f, false);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    ASSERT_EQ(st.layer_count, 16u);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 0u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 12.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 1u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 6.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 10.0f, 1e-6f);

    anim_layer_set_bone_mask(&st, 15u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 10.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 2u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 12.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 3u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 10.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 12.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

在测试列表开头注册：

```c
RUN_TEST(whole_layer_joint_mask_values_and_atomic_bounds);
RUN_TEST(whole_layer_joint_mask_controls_evaluated_pose);
```

- [ ] **Step 4: 缺符号 RED**

```bash
cmake --build build-animation-layer-mask -j2 --target test_animation
```

预期编译或链接失败，错误明确指出 `anim_layer_set_all_joints_enabled` 未声明或未定义。不得先添加生产声明/实现；保存实际日志。若构建意外通过，停止并检查是否已有同名实现或测试未被目标编译。

- [ ] **Step 5: 最小声明和实现**

在 `animation.h` 的逐关节 setter 后添加：

```c
bool anim_layer_set_all_joints_enabled(AnimBlendState *state,
                                       u32 layer, u8 value);
```

在 `animation.c` 的逐关节 setter 后添加：

```c
bool anim_layer_set_all_joints_enabled(AnimBlendState *state,
                                       u32 layer, u8 value) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    memset(state->layers[layer].joint_enabled, value & 1u,
           state->bone_count * sizeof(state->layers[layer].joint_enabled[0]));
    return true;
}
```

`animation.c` 已包含 `string.h`；不增加 include、字段、混合分支或其他 API。

- [ ] **Step 6: GREEN、兼容回归和提交**

```bash
cmake --build build-animation-layer-mask -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-mask \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-layer-mask/test_animation
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/tests/test_animation.c
git commit -m "feat: add whole layer animation joint masks"
```

预期 focused **4/4 PASS**、direct animation **58/58**，旧 golden 和期望不变。记录生产完整 SHA并派发独立任务审查；Critical/Important 修复后重复相应 RED→GREEN 和范围化复审。

### Task 2: 安全变异、当前文档与第 82 行台账

**Files:**
- Modify only during mutation and restore exactly: `engine/src/animation/animation.c`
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
- Consumes: Task 1 生产 SHA、缺符号 RED、focused 4/4 和 direct 58/58。
- Produces: 第 **82** 个 delivered“Cry兼容整层关节遮罩”；14 open、32 kept 和 9 个合同文档不变。

- [ ] **Step 1: 六种变异均安全判红并恢复**

每次只改一处，构建 `test_animation` 并运行；记录失败后用 Edit 精确恢复，最终生产 diff 为空。

1. `value & 1u` 改成 `value != 0`：0/2/1/3 位图测试 RED。
2. 把 memset 临时替换为 `for (u32 joint = 0u; joint + 1u < state->bone_count; ++joint) state->layers[layer].joint_enabled[joint] = value & 1u;`：安全覆盖空骨架，同时关节 254 和较小状态最后一项 RED。
3. 长度临时改成 `ANIM_BLEND_MAX_BONES`：较小 `bone_count` 的 0xa7 尾部哨兵 RED。
4. 临时对全部 16 层执行同一 memset：层 14 的 0x5c 隔离哨兵 RED。
5. 在函数入口临时加入 `if (layer == ANIM_MAX_LAYERS) return true;`：不写越界数据，但层 16 错误返回 true，原子边界测试 RED。
6. 临时从 `layer_includes_bone` 删除 `!layer->joint_enabled[bone]`：整层禁用后的姿态及旧逐关节用例 RED。

每轮变异都执行同一聚焦命令：

```bash
cmake --build build-animation-layer-mask -j2 --target test_animation
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-mask \
  --output-on-failure --no-tests=error -R '^test_animation$'
```

恢复后运行完整 focused 和直接计数：

```bash
cmake --build build-animation-layer-mask -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-mask \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-layer-mask/test_animation
```

direct 必须恢复 **58/58**。若变异等价，不删除测试，记录原因并增加区分行为的断言后重新 RED→GREEN。

- [ ] **Step 2: 合同-only RED**

从实际引入新 API 的生产提交生成 tuple：

```bash
TASK1_SHA8=$(git log --reverse --format='%H' \
  -G'anim_layer_set_all_joints_enabled' -- engine/src/animation/animation.h \
  | head -n 1 | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容整层关节遮罩'),\n" "$TASK1_SHA8"
```

用 Edit 把实际打印的 tuple 加到 `test_status_ledger.py` 的 16 层容量行后，运行：

```bash
python3 engine/tests/test_status_ledger.py
```

预期 exit 1，唯一 finding 为缺“Cry兼容整层关节遮罩”行；实际 81 个文档 delivered 对 82 个合同要求，14 open、32 kept 不变。

- [ ] **Step 3: 同步文档与合同 GREEN**

用下面命令实际打印的完整行替换 `cryengine_parity_status.md` 中 16 层行之后的位置，使用 Edit 原样插入：

```bash
printf '| Cry兼容整层关节遮罩 | `%s` | `engine/src/animation/animation.h` | `anim_layer_set_all_joints_enabled` | `test_animation` |\n' "$TASK1_SHA8"
```

其余当前文档写入已验证事实：新签名、成功返回值含义、0/1/2/3 低数位、0–15/0–254、当前数量写入、空骨架、失败原子性、旧 mask 组合、其他层隔离、struct 不变和真实姿态结果。`cryengine_parity.md` 新增 `CRY-ANIM-WHOLE-LAYER-MASK-001`，引用 `SkeletonAnim.cpp:203-245` 和 `CommandBuffer_Create.cpp:671-674`，证据只写 source-derived + unit/CTest。

保留日期历史；继续列出 FIFO、多动画队列、额外 Cry 权重、动态差分和完整 parity 为开放项，不预写全量、sanitizer 或远端结果。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **82 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **82 rows + 0 findings**。

- [ ] **Step 4: 提交 Task 2**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record whole layer animation masks"
```

派发独立 Task 2 审查，历史原文、当前事实和合同范围有任何 Critical/Important 都修复并范围化复审。

### Task 3: 完整门禁、终审、普通集成与远端收据

**Files:**
- Modify with actual local/remote results: `docs/Implementation_Status.md`
- Modify with actual local/remote results: `docs/cross_engine/cryengine_parity_status.md`
- Modify only to keep current design truthful: Task 2 的当前设计文档
- Modify only if review finds a defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、六种变异和 82-row 台账。
- Produces: 完整本地证据、whole-branch 审查、最终 HEAD 普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-alayer-mask-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayer-mask-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-alayer-mask-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-alayer-mask-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayer-mask-tsan -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-alayer-mask-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**，不关闭 LSan，不把工具失败写成产品 PASS。

- [ ] **Step 2: 全量构建、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-layer-mask -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-mask \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-alayer-mask-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayer-mask-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-alayer-mask-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-mask \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册必须保持 **703**、0 FAIL，四个既有 SKIP 逐项核对；fuzz **37/37**、合同 **7/7**。实际 PASS 和耗时按输出记录，不能把 SKIP/Not Run 当 PASS。

- [ ] **Step 3: whole-branch 审查**

新 reviewer 检查从分支基线到最终 HEAD：一个集中整层写入、低数位、当前数量/空骨架、失败原子性、其他层与旧 mask 隔离、真实姿态、struct 不变、无生产变异、82-row 台账、历史文档和开放边界。Critical/Important 逐项 TDD 修复并范围化复审；无阻断项后才集成。

- [ ] **Step 4: 最终 HEAD archive/clean**

先记录本地验证文档并用 `docs: record whole layer mask validation` 提交，再对同一 HEAD 执行：

```bash
rm -rf build-alayer-archive-src build-alayer-archive build-alayer-clean-src
mkdir build-alayer-archive-src
git archive HEAD | tar -x -C build-alayer-archive-src
test ! -e build-alayer-archive-src/.git
cmake -S build-alayer-archive-src/engine -B build-alayer-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayer-archive -j2 --target core_app
ctest --test-dir build-alayer-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-whole-layer-mask \
  "$PWD" build-alayer-clean-src
cmake -S build-alayer-clean-src/engine -B build-alayer-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayer-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-alayer-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册 0 只写构建成功和注册 0；clean 必须实际 **2/2 PASS**。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 普通 fast-forward 与推送**

```bash
cd /home/timeshift/opensource/break
git status --short
git fetch origin master
git rev-parse origin/master
```

若远端前进，调查并普通集成，禁止强推。主工作树无额外本地提交时：

```bash
git merge --ff-only animation-whole-layer-mask
```

在合并结果执行完整 focused+合同复验：

```bash
cmake --build build-aoi-net -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-aoi-net \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion|test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **11/11 PASS**，随后：

```bash
git push origin master
test "$(git ls-remote origin refs/heads/master | cut -f1)" = "$(git rev-parse HEAD)"
```

按实际 run/job/step 收集主 CI、Windows、Proton、QUIC、Snowflake 和平台 GPU 状态；cancelled/skipped/not triggered 均为 NOT RUN，不把通用工作流成功写成整层遮罩实机 GPU 验收。

- [ ] **Step 6: 最终收据复验与普通推送**

追加最终生产 SHA、完整测试、审查、archive/clean 和实际远端状态。纯收据提交后复验七项合同，必须 **7/7 PASS**，普通推送并核对 `ls-remote`；收据提交自身 CI 不循环追加。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-whole-layer-mask
git worktree prune
git branch -d animation-whole-layer-mask
git status --short --branch
```

只删除本切片 SDD 和工作树，保留全部 sibling。完整 virtual-layer FIFO/调度、255 以上关节、多平台真实 GPU、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
