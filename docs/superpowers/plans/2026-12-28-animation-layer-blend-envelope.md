# Animation 线性 Layer Blend 包络 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为层 1–15 交付线性 fade-in/out 包络，保持基础层、旧 play、fresh-layer crossfade、locomotion 和 golden 的即时全权重兼容。

**Architecture:** 每层保存 blend/duration；active 作为目标方向，包络在采样跳过判断前更新，淡出到零当帧完成最后采样。fade-in 复用 play 后恢复先前 blend，fade-out 保留 clip/weight；最终有效权重乘 layer_blend。

**Tech Stack:** C11、`AnimationLayer`/`AnimBlendState`/`AnimLoco1D`、现有 C test harness、CTest、CMake、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-layer-blend-envelope-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-layer-blend-envelope` 和同名分支，保留 sibling；不 reset/rebase 已推送历史，不强推。
- 新字段 `f32 layer_blend`、`f32 layer_blend_time` 位于 `disable_multilayer` 后。
- API 精确为 `bool anim_layer_fade_in(AnimBlendState *,u32,u32,f32,bool,f32)` 与 `bool anim_layer_fade_out(AnimBlendState *,u32,f32)`，参数顺序按规格。
- 只接受层 1–15 和有限非负 duration；NULL、层 0/16+、负数、NaN、±Inf false 且整个 state 不变。
- init 层 0 blend=1、层 1–15=0/time=0；旧 play 即时 1，stop 即时 0，fresh crossfade 在 blend=0 时即时 1，locomotion 激活层即时 1。
- fade-in 复用 play 后恢复先前 blend；fade-out active=false 但 blend>0 时继续采样，到零后后续帧跳过。
- 包络 time=max(duration,0.00001)，active 增、inactive 减并 clamp[0,1]；duration=0 无专门即时分支。
- 最终权重在现有 layer/additive weight 与 multilayer gate 后乘 blend，override/additive 共用；clip crossfade 正交。
- 公开 struct 变化要求整体重编译；无动态分配、getter、新依赖、基础层 fade、负 duration 或 FIFO 移除声明。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。
- 新用例只加入 `test_animation`，新增 CTest 注册数为 0；普通基线 703、fuzz 基线 37。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。

---

### Task 1: 包络状态、fade API、旧入口迁移与求值顺序

**Files:**
- Modify: `engine/src/animation/animation.h`
- Modify: `engine/src/animation/animation.c`
- Modify: `engine/src/animation/anim_locomotion.c`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: 现有 active/weight/additive weight/multilayer gate、play/stop/crossfade 和 locomotion。
- Produces: `layer_blend/layer_blend_time` 与两个 fade API。

- [ ] **Step 1: 隔离树基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-layer-blend \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-layer-blend -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-blend \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-layer-blend/test_animation
./build-animation-layer-blend/test_anim_locomotion
```

预期 focused **4/4**、animation **64/64**、locomotion **8/8**。

- [ ] **Step 2: 添加默认值、旧 play/stop 和输入原子性测试**

在 `test_animation.c` 的 `TEST_MAIN_BEGIN()` 前加入：

```c
TEST(layer_blend_defaults_and_atomic_fade_validation)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_FLOAT_EQ(st.layers[0].layer_blend, 1.0f, 0.0f);
    for (u32 layer = 1u; layer < 16u; ++layer) {
        ASSERT_FLOAT_EQ(st.layers[layer].layer_blend, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[layer].layer_blend_time, 0.0f, 0.0f);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    anim_layer_stop(&st, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.0f, 0.0f);

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    const f32 bad[4] = {-0.1f, NAN, INFINITY, -INFINITY};
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_FALSE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, bad[i]));
        ASSERT_FALSE(anim_layer_fade_out(&st, 1u, bad[i]));
    }
    ASSERT_FALSE(anim_layer_fade_in(NULL, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(NULL, 1u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 0u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, 16u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 16u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, 17u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 17u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, UINT32_MAX, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, UINT32_MAX, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 3: 添加线性渐入、渐出、中途恢复和到零冻结测试**

```c
TEST(layer_fade_in_out_matches_linear_envelope)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    const f32 stopped_time = st.layers[1].time;
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, stopped_time, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 4: 添加零 duration、additive/multilayer 组合测试**

```c
TEST(layer_fade_zero_duration_and_weight_chain)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 15u, 1u, 1.0f, false, 0.0f));
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.5f));
    anim_blend_evaluate(&st, 0.001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 15u, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[15].layer_blend, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 5: 添加 clip crossfade 与层 fade-out 正交测试**

```c
TEST(layer_fade_out_composes_with_clip_crossfade)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 0.0f));
    anim_blend_evaluate(&st, 0.001f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 10.0f, 1e-5f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 9.25f, 1e-5f);
    anim_blend_evaluate(&st, 0.75f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

在测试列表开头注册四个测试：

```c
RUN_TEST(layer_blend_defaults_and_atomic_fade_validation);
RUN_TEST(layer_fade_in_out_matches_linear_envelope);
RUN_TEST(layer_fade_zero_duration_and_weight_chain);
RUN_TEST(layer_fade_out_composes_with_clip_crossfade);
```

- [ ] **Step 6: 缺字段/符号 RED**

```bash
cmake --build build-animation-layer-blend -j2 --target test_animation
```

预期缺少字段和两个 fade API 的编译失败。保存日志，不先加生产桩。

- [ ] **Step 7: 最小生产实现**

`animation.h` 在 `disable_multilayer` 后添加两个 `f32`，并声明：

```c
bool anim_layer_fade_in(AnimBlendState *state, u32 layer,
                        u32 clip_index, f32 speed, bool loop,
                        f32 duration);
bool anim_layer_fade_out(AnimBlendState *state,
                         u32 layer, f32 duration);
```

`animation.c`：

1. init 设层 0 blend=1、其他层 0，全部 time=0。
2. play 设目标 blend=1/time=0；stop 设 blend=0/time=0。
3. crossfade 取得有效 L 后，仅在 `L->layer_blend<=0` 时设 blend=1/time=0。
4. 添加共同验证和两个 API：

```c
static bool layer_fade_valid(const AnimBlendState *state,
                             u32 layer, f32 duration) {
    return state && layer > 0u && layer < ANIM_MAX_LAYERS &&
           isfinite(duration) && duration >= 0.0f;
}

bool anim_layer_fade_in(AnimBlendState *state, u32 layer,
                        u32 clip_index, f32 speed, bool loop,
                        f32 duration) {
    if (!layer_fade_valid(state, layer, duration)) return false;
    f32 blend = state->layers[layer].layer_blend;
    anim_layer_play(state, layer, clip_index, speed, loop);
    state->layers[layer].layer_blend = blend;
    state->layers[layer].layer_blend_time = duration;
    return true;
}

bool anim_layer_fade_out(AnimBlendState *state,
                         u32 layer, f32 duration) {
    if (!layer_fade_valid(state, layer, duration)) return false;
    state->layers[layer].active = false;
    state->layers[layer].layer_blend_time = duration;
    return true;
}
```

5. fade-in 必须保留 play 的 clip/time/weight、disable flag 重置和同层 clip-crossfade 取消语义；fade-out 不改这些字段。
6. evaluate 用以下顺序替换原 active 跳过判断：

```c
bool had_pose = (li == 0u) ? L->active
                           : (L->active || L->layer_blend > 0.0f);
if (li > 0u && had_pose) {
    f32 time = L->layer_blend_time;
    if (time < 0.00001f) time = 0.00001f;
    L->layer_blend += L->active ? dt / time : -dt / time;
    L->layer_blend = clampf(L->layer_blend, 0.0f, 1.0f);
}
if (!had_pose || L->weight <= 0.0f) continue;
```

7. 最终权重在现有非基础层乘法后加 `w *= L->layer_blend`。
8. `anim_locomotion.c` 对 primary/secondary 在写 active/weight 后设置：

```c
primary->layer_blend = primary->active ? 1.0f : 0.0f;
primary->layer_blend_time = 0.0f;
secondary->layer_blend = secondary->active ? 1.0f : 0.0f;
secondary->layer_blend_time = 0.0f;
```

不改层 0 包络、FIFO 或 clip crossfade 公式。

- [ ] **Step 8: GREEN、兼容回归与提交**

```bash
cmake --build build-animation-layer-blend -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-blend \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-layer-blend/test_animation
./build-animation-layer-blend/test_anim_locomotion
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c
git commit -m "feat: add linear animation layer blending"
```

预期 focused **4/4**、animation **68/68**、locomotion **8/8**，旧 golden 不变。独立 Task 1 审查关闭 Critical/Important。

### Task 2: 变异、当前文档与第 85 行台账

**Files:**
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
- Consumes: Task 1 生产 SHA、缺字段/符号 RED、focused 4/4、animation 68/68、locomotion 8/8。
- Produces: 第 **85** 个 delivered“Cry兼容线性layer blend包络”；14 open、32 kept 和 9 个合同文档不变。

- [ ] **Step 1: 关键变异判红并恢复**

每次只改一处，运行聚焦命令，记录 RED 后精确恢复：

1. fade-in 不恢复先前 blend：fresh layer 从 1 开始，首个 4/5/6 序列 RED。
2. evaluate 对 inactive 直接跳过：fade-out 不采样且 time 提前冻结，7/6/9.25 和到零顺序 RED。
3. 删除 0.00001 下限：零 duration 序列出现除零/非有限或错误输出。
4. 删除 clamp：超过 1/0 的 blend 和手算输出 RED。
5. active 增减方向反转：fade-in/out 序列 RED。
6. 层 0 也更新/乘包络：基础层输出 RED。
7. 只让 override 或 additive 乘 blend：两个方向分别验证另一路径 RED。
8. 分别撤销 play、fresh-crossfade、locomotion 的即时 blend 迁移：对应旧测试和 direct 输出 RED。
9. fade API 接受非法 duration：原子验证 RED。

```bash
cmake --build build-animation-layer-blend -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-blend \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

全部恢复后运行：

```bash
cmake --build build-animation-layer-blend -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-blend \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-layer-blend/test_animation
./build-animation-layer-blend/test_anim_locomotion
```

预期 **4/4、68/68、8/8**。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log --reverse --format='%H' \
  -G'anim_layer_fade_in' -- engine/src/animation/animation.h \
  | head -n 1 | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容线性layer blend包络'),\n" "$TASK1_SHA8"
```

将实际 tuple 加到 `test_status_ledger.py` 的 multilayer-gate 行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，84 个文档 delivered 对 85 个合同要求。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容线性layer blend包络 | `%s` | `engine/src/animation/animation.h` | `anim_layer_fade_in` | `test_animation` |\n' "$TASK1_SHA8"
```

将实际行插入 `cryengine_parity_status.md` 的 multilayer-gate 行后。其余当前文档记录字段/API、线性公式/下限/clamp、fade 手算序列、到零冻结、零 duration、权重链、旧入口迁移、原子失败、struct 重编译和旧 golden。`cryengine_parity.md` 新增 `CRY-ANIM-LAYER-BLEND-001`，引用规格中的 LayerBlendManager、调用顺序、start/stop 和 w3 证据，只写 source-derived + unit/CTest。

保留日期历史；继续列出基础层 fade、负 duration、FIFO/移除、per-animation transition 和完整 parity，不预写全量或远端结果。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **85 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **85 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record linear animation layer blending"
```

独立 Task 2 审查确认变异、历史保留、当前事实和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify only if review finds a defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、变异证据和 85-row 台账。
- Produces: 完整本地证据、whole-branch 审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-alayerblend-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayerblend-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-alayerblend-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-alayerblend-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayerblend-tsan -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-alayerblend-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**；真实诊断如实记录，不关闭 LSan。

- [ ] **Step 2: 全量、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-layer-blend -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-blend \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-alayerblend-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayerblend-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-alayerblend-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-layer-blend \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch 审查**

检查包络顺序、到零最后采样/后续冻结、duration 下限、active 方向、clamp、层 0 豁免、两条混合路径、权重链、旧 play/crossfade/locomotion、原子失败、公开布局、85-row 台账和 FIFO 开放边界。Critical/Important 逐项 TDD 修复并范围化复审。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record layer blend validation` 提交本地验证文档，再执行：

```bash
rm -rf build-alayerblend-archive-src build-alayerblend-archive build-alayerblend-clean-src
mkdir build-alayerblend-archive-src
git archive HEAD | tar -x -C build-alayerblend-archive-src
test ! -e build-alayerblend-archive-src/.git
cmake -S build-alayerblend-archive-src/engine -B build-alayerblend-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayerblend-archive -j2 --target core_app
ctest --test-dir build-alayerblend-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-layer-blend-envelope \
  "$PWD" build-alayerblend-clean-src
cmake -S build-alayerblend-clean-src/engine -B build-alayerblend-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-alayerblend-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-alayerblend-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册 0 不计 PASS；clean 必须 **2/2 PASS**。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git status --short
git fetch origin master
git rev-parse origin/master
```

远端前进则普通集成，禁止强推。主工作树无额外本地提交时：

```bash
git merge --ff-only animation-layer-blend-envelope
cmake --build build-aoi-net -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-aoi-net \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion|test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **11/11 PASS** 后：

```bash
git push origin master
test "$(git ls-remote origin refs/heads/master | cut -f1)" = "$(git rev-parse HEAD)"
```

按实际 run/job/step 记录主 CI、Windows、Proton、QUIC、Snowflake 和平台 GPU；cancelled/skipped/not triggered 不计 PASS。

- [ ] **Step 6: 收据复验与推送**

追加最终生产 SHA、本地/合并/审查/archive/clean 和实际远端状态。纯收据提交后七项合同必须 **7/7 PASS**，普通推送并核对 `ls-remote`；不循环等待收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-layer-blend-envelope
git worktree prune
git branch -d animation-layer-blend-envelope
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。基础层 fade、负 duration、FIFO/移除、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
