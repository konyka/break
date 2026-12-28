# Animation 动态顺序 FIFO 存储 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将每层两项顺序动画队列扩展为可动态追加的 FIFO，同时保持单当前项求值、旧结尾/事件/fade-done 顺序、生命周期语义和 OOM 原子性。

**Architecture:** 保留当前项和内联首待播项，第三项起写入 `AnimQueuedClip` 动态尾队列。public play 继续清逻辑队列，内部 `play_current` 供 promotion 保留剩余 FIFO；尾容量几何增长并由 `AnimBlendState` 拥有，destroy 统一释放。

**Tech Stack:** C11、标准 `realloc/free`、现有 `AnimationLayer`/`AnimBlendState`、CMake/CTest、现有 C test harness、仅测试目标的分配失败钩子、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-dynamic-fifo-storage-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-dynamic-fifo` 和同名分支，保留所有 sibling；不 reset/rebase 已推送历史，不强推。
- `MAX_EXEC_QUEUE=8` 是 Cry 活动求值窗口，不是 FIFO 总容量；本切片不关闭八项活动窗口、同时活动动画、transition flags/权重、deferred queue 或超 16 项告警。
- 当前项仍由 `active || weight>0` 判定；顺序为当前项、内联首待播项、`queued_tail[0..count)`。每次 evaluate 每层最多推进一项。
- 第三项起允许动态追加；NULL、非法层、OOM 和计数/字节溢出原子失败。clip index 继续延迟 lookup。
- play/stop/locomotion 清逻辑队列但保留容量；fade/crossfade 保留完整队列；destroy 释放全部尾指针。禁止浅拷贝拥有状态后分别 destroy。
- 分配失败钩子仅由 `test_animation` 的 `ANIMATION_TESTING=1` 编译，生产 `engine` 不定义该宏。
- 公开 struct 布局变化要求整体重编译；旧第三项拒绝断言有意改为成功，其余旧断言和两个 golden 不放宽。
- 新用例只加入现有 `test_animation` 和 `test_anim_locomotion`，新增 CTest 注册数为 0；普通基线 703、fuzz 基线 37。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。

---

### Task 1: 动态尾队列、OOM 原子性与完整 FIFO 推进

**Files:**
- Create: `engine/src/animation/animation_test_hooks.h`
- Modify: `engine/src/animation/animation.h:20-47`
- Modify: `engine/src/animation/animation.c:104-192,250-287,395-631`
- Modify: `engine/src/animation/anim_locomotion.c:64-87`
- Modify: `engine/CMakeLists.txt:10535-10540`
- Test: `engine/tests/test_animation.c:1974-2267`
- Test: `engine/tests/test_anim_locomotion.c:220-240`

**Interfaces:**
- Consumes: 当前 play/stop/fade/crossfade、layer_blend、promote_mask 和 locomotion。
- Produces: `AnimQueuedClip`、`queued_tail/queued_tail_count/queued_tail_capacity`，动态 `anim_layer_queue_clip`、完整 FIFO promotion 和测试钩子 `anim_queue_test_reset/fail_next_realloc/realloc_calls`。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-dynamic-fifo \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-dynamic-fifo -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-dynamic-fifo \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-dynamic-fifo/test_animation
./build-animation-dynamic-fifo/test_anim_locomotion
```

预期 focused **4/4**、animation **78/78**、locomotion **9/9**。

- [ ] **Step 2: 加入存储、17 项入队与 OOM RED 测试**

创建 `animation_test_hooks.h`：

```c
#pragma once
#include <core/types.h>

#ifdef ANIMATION_TESTING
void anim_queue_test_reset(void);
void anim_queue_test_fail_next_realloc(void);
usize anim_queue_test_realloc_calls(void);
#endif
```

在 `test_animation` 目标添加：

```cmake
target_compile_definitions(test_animation PRIVATE ANIMATION_TESTING=1)
```

在 `test_animation.c` 添加 `#include <animation/animation_test_hooks.h>`。把旧用例名改为 `animation_queue_start_append_and_loop_hold`，在首次入队前调用 `anim_queue_test_reset()`，第一次和第二次入队后均断言 `anim_queue_test_realloc_calls()==0`。将第三项调用的预期从 false/memcmp 不变改为：

```c
ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 2u);
ASSERT_EQ(anim_queue_test_realloc_calls(), 1u);
```

保留前两次入队后 `realloc_calls==0` 的断言，并同步 `TEST_MAIN` 中的用例名。新增：

```c
TEST(animation_dynamic_fifo_accepts_seventeen_entries)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_queue_test_reset();
    for (u32 i = 0; i < 17u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i % 3u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 17u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_tail_count, 15u);
    ASSERT_TRUE(st.layers[1].queued_tail_capacity >= 15u);
    anim_blend_state_destroy(&st);
}

TEST(animation_dynamic_fifo_oom_and_overflow_are_atomic)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    anim_queue_test_reset();
    for (u32 i = 0; i < 6u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i % 3u, 1.0f, false));
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    AnimBlendState before;
    AnimQueuedClip tail_before[4];
    memcpy(&before, &st, sizeof(st));
    memcpy(tail_before, st.layers[1].queued_tail, sizeof(tail_before));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(tail_before, st.layers[1].queued_tail,
                       sizeof(tail_before)) == 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));

    u32 saved_count = st.layers[1].queued_tail_count;
    u32 saved_capacity = st.layers[1].queued_tail_capacity;
    st.layers[1].queued_tail_count = UINT32_MAX - 2u;
    st.layers[1].queued_tail_capacity = UINT32_MAX - 2u;
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_EQ(st.layers[1].queued_tail_count, UINT32_MAX - 2u);
    st.layers[1].queued_tail_count = saved_count;
    st.layers[1].queued_tail_capacity = saved_capacity;
    anim_blend_state_destroy(&st);
}
```

将两个用例加入 `TEST_MAIN`。OOM 用例中的 `before` 仅用于比较，不得 destroy。

- [ ] **Step 3: 构建并确认字段/钩子 RED**

```bash
cmake -S engine -B build-animation-dynamic-fifo
cmake --build build-animation-dynamic-fifo -j2 --target test_animation
```

预期编译失败，首先缺 `queued_tail_count`/`AnimQueuedClip`；不得通过删除测试或降低断言绕过。

- [ ] **Step 4: 实现最小动态存储、清空、扩容与 destroy**

`animation.h` 新增：

```c
typedef struct {
    u32 clip_index;
    f32 speed;
    bool looping;
} AnimQueuedClip;
```

并在 `has_queued_clip` 后追加：

```c
AnimQueuedClip *queued_tail;
u32 queued_tail_count;
u32 queued_tail_capacity;
```

更新头部约束为“前两项无分配，扩展尾队列由 state 拥有并在 destroy 释放”。`animation.c` 引入 `<stdlib.h>` 和 `<stdint.h>`，实现测试包裹：

```c
#ifdef ANIMATION_TESTING
#include <animation/animation_test_hooks.h>
static usize test_realloc_calls;
static bool test_fail_next_realloc;
void anim_queue_test_reset(void) {
    test_realloc_calls = 0u;
    test_fail_next_realloc = false;
}
void anim_queue_test_fail_next_realloc(void) { test_fail_next_realloc = true; }
usize anim_queue_test_realloc_calls(void) { return test_realloc_calls; }
#endif

static void *queue_realloc(void *ptr, usize bytes) {
#ifdef ANIMATION_TESTING
    ++test_realloc_calls;
    if (test_fail_next_realloc) {
        test_fail_next_realloc = false;
        return NULL;
    }
#endif
    return realloc(ptr, (size_t)bytes);
}
```

清空只丢弃逻辑项，不释放容量：

```c
static void clear_queued(AnimationLayer *L) {
    L->queued_clip_index = 0u;
    L->queued_speed = 0.0f;
    L->queued_looping = false;
    L->has_queued_clip = false;
    L->queued_tail_count = 0u;
}
static bool layer_has_queued(const AnimationLayer *L) {
    return L->has_queued_clip || L->queued_tail_count > 0u;
}
```

扩容与追加必须先成功后提交：

```c
static bool grow_queued_tail(AnimationLayer *L) {
    if (L->queued_tail_count < L->queued_tail_capacity) return true;
    if (L->queued_tail_count >= UINT32_MAX - 2u) return false;
    u32 cap = L->queued_tail_capacity;
    if (cap == 0u) cap = 4u;
    else if (cap > (UINT32_MAX - 2u) / 2u) cap = UINT32_MAX - 2u;
    else cap *= 2u;
    if (cap <= L->queued_tail_count) return false;
#if SIZE_MAX <= UINT32_MAX
    if ((usize)cap > SIZE_MAX / sizeof(*L->queued_tail)) return false;
#endif
    usize bytes = (usize)cap * sizeof(*L->queued_tail);
    AnimQueuedClip *next = queue_realloc(L->queued_tail, bytes);
    if (!next) return false;
    L->queued_tail = next;
    L->queued_tail_capacity = cap;
    return true;
}
```

`anim_layer_queue_clip` 在已有内联待播项时调用 `grow_queued_tail`，随后写入：

```c
AnimQueuedClip item = {clip_index, speed, loop};
if (!grow_queued_tail(L)) return false;
L->queued_tail[L->queued_tail_count++] = item;
return true;
```

count 改为当前项 0/1 + 内联项 0/1 + `queued_tail_count`。destroy 在最终 memset 前遍历 16 层：

```c
for (u32 i = 0; i < ANIM_MAX_LAYERS; ++i)
    free(state->layers[i].queued_tail);
memset(state, 0, sizeof(*state));
```

运行 `test_animation`，预期新增存储/OOM 用例通过；FIFO 顺序和完整生命周期在下一步单独 RED。

- [ ] **Step 5: 添加跨多次求值顺序与多待播生命周期 RED**

新增两个完整用例：

```c
TEST(animation_dynamic_fifo_promotes_in_order)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    for (u32 i = 0; i < 17u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i % 3u, 1.0f, false));
    for (u32 expected = 1; expected < 17u; ++expected) {
        anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
        ASSERT_EQ(st.layers[1].clip_index, expected % 3u);
        ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
        ASSERT_EQ(anim_layer_queue_count(&st, 1u), 17u - expected);
    }
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_dynamic_fifo_lifecycle_preserves_tail)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 0.75f, true));
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 4u);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.75f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[0].looping);

    AnimQueuedClip *tail = st.layers[1].queued_tail;
    u32 capacity = st.layers[1].queued_tail_capacity;
    anim_layer_play(&st, 1u, 2u, 1.0f, false);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, capacity);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    anim_layer_stop(&st, 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == tail);
    anim_blend_state_destroy(&st);
    ASSERT_TRUE(st.layers[1].queued_tail == NULL);
}
```

locomotion 现有用例改为入队三项后再 apply，并对 primary/secondary 同时断言 `has_queued_clip==false` 与 `queued_tail_count==0`。加入两个 animation 用例后先构建运行，预期旧 promotion 丢 tail 或只推进内联项而 RED。

- [ ] **Step 6: 实现 `play_current`、单项 promotion 和完整保留规则**

把旧 play 主体移入静态 helper，去掉清队列：

```c
static void play_current(AnimBlendState *state, u32 layer, u32 clip_index,
                         f32 speed, bool loop) {
    AnimationLayer *L = &state->layers[layer];
    L->disable_multilayer = false;
    L->clip_index = clip_index;
    L->time = 0.0f;
    L->speed = speed;
    L->looping = loop;
    L->active = true;
    L->layer_blend = 1.0f;
    L->layer_blend_time = 0.0f;
    if (L->weight <= 0.0f) L->weight = 1.0f;
    if (layer >= state->layer_count) state->layer_count = layer + 1;
    if (state->crossfade.active && state->crossfade.layer_index == layer)
        state->crossfade.active = false;
}
void anim_layer_play(AnimBlendState *state, u32 layer, u32 clip_index,
                     f32 speed, bool loop) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    clear_queued(&state->layers[layer]);
    play_current(state, layer, clip_index, speed, loop);
}
```

新增 promotion：

```c
static void promote_queued(AnimBlendState *state, u32 layer) {
    AnimationLayer *L = &state->layers[layer];
    u32 clip = L->queued_clip_index;
    f32 speed = L->queued_speed;
    bool loop = L->queued_looping;
    if (L->queued_tail_count > 0u) {
        L->queued_clip_index = L->queued_tail[0].clip_index;
        L->queued_speed = L->queued_tail[0].speed;
        L->queued_looping = L->queued_tail[0].looping;
        L->has_queued_clip = true;
        if (L->queued_tail_count > 1u) {
            memmove(&L->queued_tail[0], &L->queued_tail[1],
                    (usize)(L->queued_tail_count - 1u) * sizeof(*L->queued_tail));
        }
        --L->queued_tail_count;
    } else {
        clear_queued(L);
    }
    play_current(state, layer, clip, speed, loop);
}
```

evaluate 中所有“有待播项”条件改用 `layer_has_queued(L)`，promote_mask 末尾只调用 `promote_queued`，不在循环内反复推进。fade-in 保存并恢复四个内联字段及 `queued_tail_count`；tail pointer/capacity/bytes 由 play 保持不变。locomotion 两个层各增加 `queued_tail_count=0`，不 free 保留容量。

- [ ] **Step 7: GREEN、ABI/所有权检查与提交**

```bash
cmake --build build-animation-dynamic-fifo -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-dynamic-fifo \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-dynamic-fifo/test_animation
./build-animation-dynamic-fifo/test_anim_locomotion
git diff --check
```

预期 **4/4、82/82、9/9**，CTest 注册仍 703。独立 Task 1 审查重点为真实 17 项顺序、OOM 前后指针/内容、无 evaluate 分配、fade-done 顺序、destroy 释放和生产库无测试钩子。通过后：

```bash
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/animation_test_hooks.h engine/src/animation/anim_locomotion.c \
  engine/tests/test_animation.c engine/tests/test_anim_locomotion.c engine/CMakeLists.txt
git commit -m "feat: add dynamic animation FIFO storage"
```

### Task 2: 行为变异、当前文档与第 87 行台账

**Files:**
- Modify: `engine/tests/test_status_ledger.py:58-145`
- Modify: `docs/cross_engine/cryengine_parity_status.md:90-166`
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1 生产 SHA、缺字段/钩子 RED、focused 4/4、animation 82/82、locomotion 9/9。
- Produces: 第 **87** 个 delivered“Cry兼容动态顺序FIFO存储”；14 open、32 kept 和 9 个合同文档不变，八项活动执行窗口仍开放。

- [ ] **Step 1: 九类关键变异分别 RED 并精确恢复**

每次只改一处，构建并运行 animation/locomotion；保存实际失败用例和计数，不用测试改动适应变异：

1. 恢复第三项拒绝：17 项与 realloc 次数 RED。
2. tail 总是写索引 0 或追加前 count 自增：17 项元数据与 FIFO 顺序 RED。
3. count 漏算 tail：3/17 项计数 RED。
4. promotion 不左移或不减少 tail count：连续顺序和剩余计数 RED。
5. evaluate 改为循环清空所有待播项：每次最多推进一项 RED。
6. fade-in 只恢复内联项、不恢复 tail count：多项 fade/crossfade RED。
7. locomotion 只清内联项：tail count RED。
8. OOM 时直接覆盖旧指针或在 realloc 前提交容量：OOM memcmp/内容 RED。
9. destroy 删除 free：LSan 在 Task 3 前专项运行必须报告泄漏；恢复后无泄漏。

每轮命令：

```bash
cmake --build build-animation-dynamic-fifo -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-dynamic-fifo \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

destroy 变异使用 Step 3 的 ASan+显式 LSan focused，不把“预期泄漏 RED”记为最终 sanitizer PASS。每项恢复后核对生产和 Task 1 功能测试 diff 为 0。最终复跑 **4/4、82/82、9/9**。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  -G'queued_tail' -- engine/src/animation/animation.h | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容动态顺序FIFO存储'),\n" "$TASK1_SHA8"
```

把实际 tuple 加到 `test_status_ledger.py` 的两项队列行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，86 个文档 delivered 对 87 个合同要求。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容动态顺序FIFO存储 | `%s` | `engine/src/animation/animation.h` | `queued_tail` | `test_animation` |\n' "$TASK1_SHA8"
```

把实际行插入两项队列行后。其余当前文档记录混合布局、前两次无分配、第三项起扩容、count、FIFO 左移、OOM/溢出原子性、所有权/禁止浅拷贝、容量复用和 destroy。`cryengine_parity.md` 新增 `CRY-ANIM-DYNAMIC-FIFO-STORAGE-001`，引用动态 `push_back` 与 `MAX_EXEC_QUEUE` 的真实区别，只写 source-derived + unit/CTest。

`missing_capabilities.md` 和当前状态表把“八项活动队列容量”精确改为“八项活动执行窗口及 transition 权重”，不得关闭 open 行。保留日期历史，不预写全量或远端结果。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **87 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **87 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record dynamic animation FIFO storage"
```

独立 Task 2 审查确认九类变异、OOM 证据、历史保留、当前事实和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-28-animation-dynamic-fifo-storage-design.md`
- Modify only if review finds a defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、变异/OOM 证据和 87-row 台账。
- Produces: 完整本地证据、whole-branch 审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-afifo-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-afifo-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-afifo-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-afifo-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-afifo-tsan -j2 --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-afifo-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**；真实诊断如实记录，不关闭 LSan。

- [ ] **Step 2: 全量、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-dynamic-fifo -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-dynamic-fifo \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-afifo-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-afifo-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-afifo-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-dynamic-fifo \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch 审查**

检查动态追加而非固定 8 项、17 项真实 FIFO、每次只推进一项、旧事件/采样/fade-done 顺序、OOM/溢出原子性、容量复用、destroy/浅拷贝约束、生产无测试钩子、locomotion、87-row 台账和活动窗口开放边界。Critical/Important 逐项 TDD 修复并范围化复审。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record dynamic FIFO validation` 提交本地验证文档，再执行：

```bash
rm -rf build-afifo-archive-src build-afifo-archive build-afifo-clean-src
mkdir build-afifo-archive-src
git archive HEAD | tar -x -C build-afifo-archive-src
test ! -e build-afifo-archive-src/.git
cmake -S build-afifo-archive-src/engine -B build-afifo-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-afifo-archive -j2 --target core_app
ctest --test-dir build-afifo-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-dynamic-fifo \
  "$PWD" build-afifo-clean-src
cmake -S build-afifo-clean-src/engine -B build-afifo-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-afifo-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-afifo-clean-src/r \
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

远端前进则普通集成，禁止强推。主工作树规格/计划提交与功能分支可 fast-forward 时：

```bash
git merge --ff-only animation-dynamic-fifo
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

追加最终生产 SHA、本地/合并/审查/archive/clean 和实际远端状态，规格状态改为已实施、审查并推送。纯收据提交后七项合同必须 **7/7 PASS**，普通推送并核对 `ls-remote`；不循环等待收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-dynamic-fifo
git worktree prune
git branch -d animation-dynamic-fifo
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。八项活动执行窗口、同时活动动画、复杂 flags、独立 transition、deferred queue、真实 GPU、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
