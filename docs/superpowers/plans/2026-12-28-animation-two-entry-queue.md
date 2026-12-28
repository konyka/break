# Animation 两项顺序动画队列 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 每层提供当前 clip+一个待播 clip 的真实顺序队列，支持首次启动、追加、非循环到尾/淡出到零后的默认推进，并保持旧入口和 golden 兼容。

**Architecture:** 复用 AnimationLayer 当前项，新增固定待播元数据。evaluate 先记录 promote_mask，旧采样/事件和全局 fade-done 完成后才调用 play 推进；旧 play/stop/fade/crossfade/locomotion 按规格清理或保留队列。

**Tech Stack:** C11、`AnimationLayer`/`AnimBlendState`/`AnimLoco1D`、现有 C test harness、CTest、CMake、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-two-entry-queue-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-two-entry-queue` 和同名分支，保留 sibling；不 reset/rebase 已推送历史，不强推。
- 新字段精确为 `u32 queued_clip_index; f32 queued_speed; bool queued_looping; bool has_queued_clip;`。
- API 精确为 `bool anim_layer_queue_clip(AnimBlendState *,u32,u32,f32,bool)` 与 `u32 anim_layer_queue_count(const AnimBlendState *,u32)`。
- 有效层 0–15；当前项由 `active || weight>0` 判定；count 为当前0/1+待播0/1。空层首次 queue 立即 play，第二次保存待播，第三次原子失败。
- 非 looping 当前 clip 到尾或 fade-out 到零后推进；looping 不自动推进。旧结尾输出/事件和全局 fade-done 必须先完成，新 clip 下次求值才显示。
- play 替换并清待播，stop 清当前/待播，fade-in 保留待播和 blend，fade-out 保留并在到零推进/无待播移除，clip crossfade 保留，locomotion 覆盖清待播。
- 推进后新 clip time=0/blend=1，保留层 weight/additive weight，重置 disable flag并取消旧同层 crossfade。
- 公开 struct 变化要求整体重编译；无动态分配、八项容量、同时活动动画、复杂 flags、独立 transition 或 deferred queue 声明。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。
- 新用例只加入现有 `test_animation` 和 `test_anim_locomotion`，新增 CTest 注册数为 0；普通基线 703、fuzz 基线 37。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。

---

### Task 1: 待播元数据、queue API、旧入口与末尾推进

**Files:**
- Modify: `engine/src/animation/animation.h`
- Modify: `engine/src/animation/animation.c`
- Modify: `engine/src/animation/anim_locomotion.c`
- Test: `engine/tests/test_animation.c`
- Test: `engine/tests/test_anim_locomotion.c`

**Interfaces:**
- Consumes: 当前 AnimationLayer、play/stop/fade/crossfade、layer_blend 和 locomotion。
- Produces: 两个 queue API 和当前+待播两项队列。

- [ ] **Step 1: 隔离树基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-two-entry-queue \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-two-entry-queue -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-entry-queue \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-entry-queue/test_animation
./build-animation-two-entry-queue/test_anim_locomotion
```

预期 focused **4/4**、animation **68/68**、locomotion **8/8**。

- [ ] **Step 2: 添加首次、追加、满队列和 looping 保持测试**

在 `test_animation.c` 的 `TEST_MAIN_BEGIN()` 前加入：

```c
TEST(animation_queue_start_append_full_and_loop_hold)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    ASSERT_EQ(anim_layer_queue_count(NULL, 1u), 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 16u), 0u);
    ASSERT_FALSE(anim_layer_queue_clip(NULL, 1u, 0u, 1.0f, false));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 16u, 0u, 1.0f, false));

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, true));
    ASSERT_TRUE(st.layers[1].active);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, false));
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.5f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);

    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 4, 0, 0);
    anim_blend_evaluate(&st, 1.25f, g_clips, 1u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 3: 添加非循环到尾、旧结尾事件和新项下次求值显示测试**

```c
TEST(animation_queue_nonloop_advances_after_old_end)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.0f, "old_end");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));

    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "old_end");
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 4: 添加 fade-out 推进、无待播移除和后续冻结测试**

```c
TEST(animation_queue_fadeout_advances_or_removes)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    anim_layer_play(&st, 0u, 2u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 3.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    anim_layer_stop(&st, 1u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 2u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 2u, 1.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[2].weight, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 2u), 0u);
    const f32 stopped_time = st.layers[2].time;
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[2].time, stopped_time, 0.0f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 5: 添加旧入口清理/保留和 fade-done 后推进测试**

```c
TEST(animation_queue_lifecycle_and_fade_done_order)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    anim_layer_play(&st, 1u, 2u, 1.0f, false);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    anim_layer_stop(&st, 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    anim_layer_stop(&st, 1u);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    st.layers[1].time = 0.75f;
    anim_crossfade(&st, 1u, 2u, 0.5f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

在测试列表开头注册四个测试。

- [ ] **Step 6: 添加 locomotion 覆盖清队列测试**

在 `test_anim_locomotion.c` 的 `TEST_MAIN_BEGIN()` 前加入并注册：

```c
TEST(loco_apply_clears_queued_clips)
{
    init_constant_x_clip(&g_loco_clips[0], 2.0f);
    init_constant_x_clip(&g_loco_clips[1], 6.0f);
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    AnimBlendState state;
    anim_blend_state_init(&state, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&state, 0u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 0u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 1u, 1u, 1.0f, false));
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_FALSE(state.layers[0].has_queued_clip);
    ASSERT_FALSE(state.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&state, 0u), 1u);
    ASSERT_EQ(anim_layer_queue_count(&state, 1u), 1u);
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2u);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5f);
    anim_blend_state_destroy(&state);
}
```

- [ ] **Step 7: 缺字段/符号 RED**

```bash
cmake --build build-animation-two-entry-queue -j2 \
  --target test_animation test_anim_locomotion
```

预期缺少 queued 字段和两个 queue API 的编译失败。保存日志，不先加生产桩。

- [ ] **Step 8: 最小生产实现**

1. `animation.h` 添加四个字段和两个 API 声明。
2. `animation.c` 添加静态 helper 和两个公开函数；play/stop 复用 clear_queued：

```c
static void clear_queued(AnimationLayer *L) {
    L->queued_clip_index = 0u;
    L->queued_speed = 0.0f;
    L->queued_looping = false;
    L->has_queued_clip = false;
}

static bool layer_has_current(const AnimationLayer *L) {
    return L->active || L->weight > 0.0f;
}

u32 anim_layer_queue_count(const AnimBlendState *state, u32 layer) {
    if (!state || layer >= ANIM_MAX_LAYERS) return 0u;
    const AnimationLayer *L = &state->layers[layer];
    return (layer_has_current(L) ? 1u : 0u) +
           (L->has_queued_clip ? 1u : 0u);
}

bool anim_layer_queue_clip(AnimBlendState *state, u32 layer,
                           u32 clip_index, f32 speed, bool loop) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    AnimationLayer *L = &state->layers[layer];
    if (L->has_queued_clip) return false;
    if (!layer_has_current(L)) {
        anim_layer_play(state, layer, clip_index, speed, loop);
        return true;
    }
    L->queued_clip_index = clip_index;
    L->queued_speed = speed;
    L->queued_looping = loop;
    L->has_queued_clip = true;
    return true;
}
```

3. fade-in 在现有验证后保存四个待播字段和 blend，调用 play 后全部恢复，再写 fade duration：

```c
u32 qclip = L->queued_clip_index;
f32 qspeed = L->queued_speed;
bool qloop = L->queued_looping;
bool qvalid = L->has_queued_clip;
f32 blend = L->layer_blend;
anim_layer_play(state, layer, clip_index, speed, loop);
L = &state->layers[layer];
L->queued_clip_index = qclip;
L->queued_speed = qspeed;
L->queued_looping = qloop;
L->has_queued_clip = qvalid;
L->layer_blend = blend;
L->layer_blend_time = duration;
```
4. locomotion 对 primary/secondary 逐项清除四个待播字段。
5. evaluate 在层循环前初始化 `u32 promote_mask=0`；对 inactive/blend=0 且有待播项记录对应 bit。
6. 非循环到尾或 fade-out 到零时在旧混合后记录 bit；无待播 fade-out 到零最后采样后 weight=0。
7. 现有全局 fade-done 完成后，再遍历 promote_mask，用局部保存的待播 clip/speed/loop，先 clear_queued 再调用 play。
8. 新 play 自然设置 time=0/blend=1、保留层 weight/additive weight、重置 disable flag并取消旧同层 crossfade。

推进不得在层循环内直接调用 play，也不得改变旧 fade-done 顺序。

- [ ] **Step 9: GREEN、兼容回归与提交**

```bash
cmake --build build-animation-two-entry-queue -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-entry-queue \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-entry-queue/test_animation
./build-animation-two-entry-queue/test_anim_locomotion
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c \
  engine/tests/test_anim_locomotion.c
git commit -m "feat: add two entry animation queues"
```

预期 focused **4/4**、animation **72/72**、locomotion **9/9**，旧 golden 不变。独立 Task 1 审查关闭 Critical/Important。

### Task 2: 变异、当前文档与第 86 行台账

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
- Consumes: Task 1 生产 SHA、缺字段/符号 RED、focused 4/4、animation 72/72、locomotion 9/9。
- Produces: 第 **86** 个 delivered“Cry兼容两项顺序动画队列”；14 open、32 kept 和 9 个合同文档不变。

- [ ] **Step 1: 关键变异判红并恢复**

每次只改一处并运行 animation/locomotion focused：

1. 第三次入队覆盖待播项：满队列原子性 RED。
2. looping 也推进：保持测试 RED。
3. 到尾前提前推进：旧结尾4/事件/新项time顺序 RED。
4. 在全局 fade-done 前推进：最终clip被旧to_clip覆写，fade-done顺序测试 RED。
5. fade-out 到零不推进或不移除：fade-out测试 RED。
6. play/stop 未清队列：清理规则 RED。
7. fade-in 丢失待播项：保留规则 RED。
8. locomotion 未清队列：locomotion测试 RED。
9. count 错算当前项：0/1/2断言 RED。

```bash
cmake --build build-animation-two-entry-queue -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-two-entry-queue \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

全部恢复后运行：

```bash
cmake --build build-animation-two-entry-queue -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-entry-queue \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-entry-queue/test_animation
./build-animation-two-entry-queue/test_anim_locomotion
```

预期 **4/4、72/72、9/9**。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log --reverse --format='%H' \
  -G'anim_layer_queue_clip' -- engine/src/animation/animation.h \
  | head -n 1 | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容两项顺序动画队列'),\n" "$TASK1_SHA8"
```

将实际 tuple 加到 `test_status_ledger.py` 的 layer-blend 行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，85 个文档 delivered 对 86 个合同要求。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容两项顺序动画队列 | `%s` | `engine/src/animation/animation.h` | `anim_layer_queue_clip` | `test_animation` |\n' "$TASK1_SHA8"
```

将实际行插入 `cryengine_parity_status.md` 的 layer-blend 行后。其余当前文档记录字段/API、count 0/1/2、满队列原子性、到尾/fade-out推进顺序、fade-done后推进、旧入口规则、公开布局和旧 golden。`cryengine_parity.md` 新增 `CRY-ANIM-TWO-ENTRY-QUEUE-001`，引用规格中的容量、队首激活、无延迟后继、到零移除和命令创建证据，只写 source-derived + unit/CTest。

保留日期历史；继续列出八项容量、同时活动动画、flags、独立 transition、deferred queue 和完整 parity，不预写全量或远端结果。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **86 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **86 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record two entry animation queues"
```

独立 Task 2 审查确认变异、历史保留、当前事实和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify only if review finds a defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、变异证据和 86-row 台账。
- Produces: 完整本地证据、whole-branch 审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a2queue-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2queue-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a2queue-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-a2queue-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2queue-tsan -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-a2queue-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**；真实诊断如实记录，不关闭 LSan。

- [ ] **Step 2: 全量、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-two-entry-queue -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-two-entry-queue \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a2queue-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2queue-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a2queue-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-two-entry-queue \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch 审查**

检查真实播放而非存储-only、满队列原子性、到尾/事件/fade-done/推进顺序、fade-out推进/移除、旧入口清理/保留、locomotion、公开布局、86-row 台账和完整 FIFO 开放边界。Critical/Important 逐项 TDD 修复并范围化复审。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record two entry queue validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a2queue-archive-src build-a2queue-archive build-a2queue-clean-src
mkdir build-a2queue-archive-src
git archive HEAD | tar -x -C build-a2queue-archive-src
test ! -e build-a2queue-archive-src/.git
cmake -S build-a2queue-archive-src/engine -B build-a2queue-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2queue-archive -j2 --target core_app
ctest --test-dir build-a2queue-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-two-entry-queue \
  "$PWD" build-a2queue-clean-src
cmake -S build-a2queue-clean-src/engine -B build-a2queue-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2queue-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a2queue-clean-src/r \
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
git merge --ff-only animation-two-entry-queue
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
git worktree remove .worktrees/animation-two-entry-queue
git worktree prune
git branch -d animation-two-entry-queue
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。八项容量、同时活动动画、复杂 flags、独立 transition、deferred queue、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
