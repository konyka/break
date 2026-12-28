# Animation 两项活动 Override Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在保留动态顺序 FIFO 的同时，新增每层最多两个同时活动的 override clip，按 Cry priority/shaping、独立时间和事件完成真实混合及队首提升。

**Architecture:** 复用当前项和内联首待播项，增加第二项活动/计时/priority/weight字段。新API只在无顺序待播、无tail、override且无同层crossfade时激活；evaluate在同一层采样两项并加权，再进入既有层权重路径，旧事件/采样后提升。

**Tech Stack:** C11、现有 AnimationLayer/AnimBlendState/AnimClip、CTest/CMake、现有C test harness、Clang sanitizers、Python状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-two-active-transition-design.md`；Cry参考固定v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-two-active-transition` 和同名分支，保留sibling；不reset/rebase已推送历史，不强推。
- 新API精确为 `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)` 与 `u32 anim_layer_queue_active_count(const AnimBlendState *,u32)`。
- 最多两个活动项，仅ANIM_BLEND_OVERRIDE；顺序待播不计active_count。三到八项、additive、复杂flags、fade/crossfade完整组合和deferred queue仍开放。
- transition_time有限；负值默认1秒，0使用0.0001，priority增加 `fabs(dt)/time` 并clamp[0,1]。
- 两项独立time/speed/loop/event； shaping和归一化按规格，手算4.4/6/8。
- 当前帧完成两项事件/采样后，p>=1或旧项到尾才提升；新项保留queued_time，不重置0。
- 活动期间第三项、同层fade/crossfade和additive切换拒绝；play/stop/locomotion按规格清理。
- 公开struct布局变化要求整体重编译；动态FIFO所有权、83项animation、9项locomotion基线及两个旧golden保持。
- 新用例只加入现有test_animation/test_anim_locomotion，CTest注册703不变；最终预期animation 89/89、locomotion 10/10。
- 不改资产、GPU、网络或Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX暂停，`#326`未复现、未归因。
- 每个生产任务独立审查，最后whole-branch审查；Critical/Important必须TDD修复并范围化复审。

---

### Task 1: 两项活动API、独立求值、事件与提升

**Files:**
- Modify: `engine/src/animation/animation.h:32-120`
- Modify: `engine/src/animation/animation.c:125-380,430-740`
- Modify: `engine/src/animation/anim_locomotion.c:64-87`
- Test: `engine/tests/test_animation.c`
- Test: `engine/tests/test_anim_locomotion.c`

**Interfaces:**
- Consumes: 当前play/stop/fade/crossfade、动态FIFO、clip_sample、事件和layer权重。
- Produces: 两个新API、六项活动字段、双采样/shaping、独立事件及保留time的提升。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-two-active \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-two-active -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-active/test_animation
./build-animation-two-active/test_anim_locomotion
```

预期 **4/4、83/83、9/9**，注册703。

- [ ] **Step 2: API/active_count/原子拒绝RED**

新增 `animation_two_active_transition_api_and_atomic_reject`，覆盖：

```c
ASSERT_EQ(anim_layer_queue_active_count(NULL, 1u), 0u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 16u), 0u);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, -1.0f));
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
ASSERT_TRUE(st.layers[1].queued_transition_active);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
```

保存完整state后，第三项两个API、`anim_layer_queue_clip`、fade-in/fade-out、同层crossfade和additive切换均须保持逐字节不变。另以独立state验证：普通顺序队列count2/active1；已有inline/tail、additive mode、同层crossfade、stop后weight>0但无pose、NaN和±Inf transition_time均原子拒绝。play后活动字段归零且当前weight=1，stop后count/active=0且当前weight=0。

先构建，预期缺API/字段编译RED，不实现求值来绕过。

- [ ] **Step 3: 字段、激活与冲突入口最小实现**

`animation.h` 在 `queued_tail_capacity` 后追加：

```c
f32 transition_weight;
f32 queued_time;
f32 queued_transition_priority;
f32 queued_transition_weight;
f32 queued_transition_time;
bool queued_transition_active;
```

并声明两个新API。init和play_current设当前transition_weight=1，stop设0。clear_queued清 `has_queued_clip`、tail count及五个第二项活动字段，不改当前transition_weight。

`anim_layer_queue_active_count`：

```c
u32 anim_layer_queue_active_count(const AnimBlendState *state, u32 layer) {
    if (!state || layer >= ANIM_MAX_LAYERS) return 0u;
    const AnimationLayer *L = &state->layers[layer];
    return (layer_has_current(L) ? 1u : 0u) +
           (L->queued_transition_active ? 1u : 0u);
}
```

`anim_layer_queue_transition` 先验证state/layer/isfinite及无任何inline/tail/活动项。已有当前项时，还要求符合evaluate had_pose：层0必须active，非基础层必须active或layer_blend>0；weight>0但无pose原子拒绝。无当前项时复用play并返回true。第二项还要求override和同层无crossfade，随后：

```c
L->queued_clip_index = clip_index;
L->queued_speed = speed;
L->queued_looping = loop;
L->has_queued_clip = true;
L->queued_time = 0.0f;
L->queued_transition_priority = 0.0f;
L->queued_transition_weight = 0.0f;
L->queued_transition_time = transition_time;
L->queued_transition_active = true;
L->transition_weight = 1.0f;
return true;
```

所有验证先于写入。`anim_layer_queue_clip` 在活动状态原子false；fade-in/out在活动状态false；crossfade函数最先检查同层活动并no-op，不能先提交其他层旧fade；set_mode在活动期间拒绝非OVERRIDE。locomotion清两个层全部第二项字段，并在写入active/weight后按 `active || weight>0` 将当前transition_weight设1，否则设0。

运行API用例，预期激活/清理GREEN；此时不得提交生产commit。

- [ ] **Step 4: shaping、独立time与提升RED**

新增完整用例 `animation_two_active_transition_weights_and_independent_time`：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
init_translation_clip(&g_clips[1], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, -1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, -1.0f));
anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.9f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.1f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.125f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-6f);

anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
ASSERT_EQ(st.layers[1].clip_index, 1u);
ASSERT_FLOAT_EQ(st.layers[1].time, 0.75f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
ASSERT_FALSE(st.layers[1].queued_transition_active);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
anim_blend_state_destroy(&st);
```

在只有Step 3激活的实现上运行，预期旧顺序路径提前推进、无shaping或无第二项采样而RED。

- [ ] **Step 5: priority/shaping、双时间、双采样与保留time提升**

提取共享时间helper，旧 `advance_layer_time` 只转调，保持旧行为：

```c
static void advance_time_value(f32 *time, f32 speed, bool looping,
                               f32 dt, f32 duration) {
    *time += dt * speed;
    if (duration > 0.0f) {
        if (looping) {
            *time = fmodf(*time, duration);
            if (*time < 0.0f) *time += duration;
        } else if (*time > duration) {
            *time = duration;
        } else if (*time < 0.0f) {
            *time = 0.0f;
        }
    }
}
```

实现shaping：

```c
static f32 transition_shape(f32 w) {
    f32 x = clampf(w, 0.0f, 1.0f) - 0.5f;
    return x / (0.5f + 2.0f * x * x) + 0.5f;
}

static f32 update_two_active_weights(AnimationLayer *L, f32 dt) {
    f32 time = L->queued_transition_time;
    if (time < 0.0f) time = 1.0f;
    if (time == 0.0f) time = 0.0001f;
    f32 p = L->queued_transition_priority + fabsf(dt) / time;
    p = clampf(p, 0.0f, 1.0f);
    L->queued_transition_priority = p;
    f32 s0 = transition_shape(1.0f - p);
    f32 s1 = transition_shape(p);
    f32 sum = s0 + s1;
    L->transition_weight = s0 / sum;
    L->queued_transition_weight = s1 / sum;
    return p;
}
```

在层求值中，活动项先更新p/weight，再分别lookup duration、推进当前与queued time并触发各自事件。主clip采样后，以同样override种子采样第二项，再按两个weight混合：

```c
sample_pos[b] = vec3_add(vec3_scale(sample_pos[b], L->transition_weight),
                         vec3_scale(queued_pos[b], L->queued_transition_weight));
sample_rot[b] = quat_nlerp(sample_rot[b], queued_rot[b],
                           L->queued_transition_weight);
sample_scl[b] = vec3_add(vec3_scale(sample_scl[b], L->transition_weight),
                         vec3_scale(queued_scl[b], L->queued_transition_weight));
```

同层crossfade已被拒绝，因此该混合放在现有全局crossfade采样之前且不会改变其他层。zero-weight路径也必须先推进两项时间/事件/priority，再跳过不可见采样。

定义 `transition_done = p>=1 || (当前active、非loop、dur>0且到尾)`；活动状态不走普通顺序promotion条件。正常和zero-weight路径都只记录同一个promote_mask。`promote_queued` 检测活动状态：保存第二项clip/speed/loop/queued_time，clear_queued，play_current，再恢复time并设当前transition_weight=1；普通动态FIFO分支保持原样。

- [ ] **Step 6: 双事件、旧项到尾、dt=0/零duration/负dt与locomotion RED/GREEN**

新增 `animation_two_active_transition_events_and_old_end`：旧clip duration1、常量4、事件 `old_end@1`，新clip duration4、常量8、事件 `new_mid@0.5`（避开半开区间右端点），transition_time4。用四项字符串数组捕获顺序。dt=1后断言：

```c
ASSERT_EQ(event_count, 2u);
ASSERT_STR_EQ(event_names[0], "old_end");
ASSERT_STR_EQ(event_names[1], "new_mid");
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-6f);
ASSERT_EQ(st.layers[1].clip_index, 1u);
ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
```

新增 `animation_two_active_transition_zero_duration_and_reverse_dt`：

- transition_time=0先以dt=0调用 `ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority))` 和 `ASSERT_TRUE(isfinite(st.local_positions[0].e[0]))`，再断言priority=0、输出4、两个time=0和active_count=2，随后以dt=0.1使priority到1、输出8并提升；
- 独立state在基础层设旧time=0.5，第二项非loop，transition_time1，dt=-0.25后p=0.25、输出4.4、旧time=0.25、queued_time=0、active_count=2；基础层用于隔离非基础层既有layer_blend包络。
- 同一state将layer weight设0后evaluate 0.25，断言p=0.5、旧time=0.5、queued_time=0.25、weight仍为0且active_count=2；再evaluate 0.5，断言提升后新time=0.75、weight恢复1、active_count=1，dt=0输出8；
- dt=0在第二项刚激活时输出4、两个time和priority均为0、active_count=2。

新增 `animation_two_active_transition_time_varying_trs_and_wrap_events`：新clip平移8→12、旋转identity→180°Z、缩放1→3，在p=0.5/time=0.5手算输出位置7、45°Z旋转和缩放1.5，防止第二项固定time=0或漏混合旋转/缩放。随后以第二项loop事件覆盖正向完整周期0→0、反向部分wrap和反向完整周期；正向完整周期最初实际87 PASS+1 FAIL/88，修复now==prev的完整周期事件识别后通过。另在API用例中让层2先有crossfade，再拒绝层1同层crossfade并逐字节比较，防止拒绝前错误提交层2旧fade。

新增locomotion用例 `loco_apply_clears_two_active_transition`：层0和层1各建立两个活动项，apply后二者count/active_count均为1，`queued_transition_active==false`、queued_time/priority/weight/trans_time为0，当前transition_weight=1；既有loco断言和动态FIFO清理测试不变。

将当前事件代码提取为共享helper，当前项和第二项都调用，保持正向/反向/loop区间完全一致：

```c
static void fire_clip_events(const AnimClip *clip, f32 prev, f32 now,
                             f32 speed, bool looping, f32 dt, f32 duration,
                             AnimBlendState *state) {
    if (!state->event_callback || !clip || clip->event_count == 0) return;
    f32 adv = dt * speed;
    if (adv >= 0.0f) {
        if (now > prev) {
            bool at_end = !looping && duration > 0.0f && now >= duration;
            fire_events_in_range(clip, prev, now, at_end, state);
        } else if (now < prev && looping && duration > 0.0f) {
            fire_events_in_range(clip, prev, duration, true, state);
            fire_events_in_range(clip, 0.0f, now, false, state);
        }
    } else {
        if (now < prev) {
            fire_events_in_range(clip, now, prev, false, state);
        } else if (now > prev && looping && duration > 0.0f) {
            fire_events_in_range(clip, 0.0f, prev, false, state);
            fire_events_in_range(clip, now, duration, true, state);
        }
    }
}
```

当前项调用 `fire_clip_events(clip, prev_time, L->time, L->speed, L->looping, dt, dur, state)`；第二项使用自己的clip、prev/now、speed和loop。若Step 5尚未支持上述路径，先观察目标断言RED，再完成最小实现；不得改测试期望值适应错误实现。

- [ ] **Step 7: 完整focused、审查与提交**

```bash
cmake --build build-animation-two-active -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-active/test_animation
./build-animation-two-active/test_anim_locomotion
git diff --check
```

预期 **4/4、89/89、10/10**，CTest注册703。独立Task 1审查重点为真实双采样、手算权重、独立事件、旧到尾、zero-weight、冲突原子性、保留time和旧FIFO兼容。通过后：

```bash
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c \
  engine/tests/test_anim_locomotion.c
git commit -m "feat: add two active animation transition"
```

### Task 2: 九类变异、当前文档与第89行台账

**Files:**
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
- Consumes: Task 1生产SHA、编译/行为RED、focused4/4、animation89/89、locomotion10/10。
- Produces: 第 **89** 个delivered“Cry兼容两项活动override transition”；14 open、32 kept和9个合同文档不变，三到八项仍开放。

- [ ] **Step 1: 九类变异分别RED并精确恢复**

每次只改一处并运行animation/locomotion：

1. 用线性 `1-p/p` 替代shaping：p=0.25时4.4断言RED。
2. priority使用dt而非fabs：负dt断言RED。
3. 提升时把新time重置0：0.75断言RED。
4. 不推进/触发第二项事件：new_mid和事件顺序RED。
5. 旧项到尾不提升：旧到尾用例RED。
6. 在当前帧事件/采样前提升：旧结尾、事件或4.4输出RED。
7. 允许第三项覆盖第二项：完整state原子断言RED。
8. active_count把普通顺序待播也计入：顺序count2/active1断言RED。
9. 删除零duration的0.0001下限：零duration的dt=0 `isfinite` 断言因NaN而RED，不得以正dt的Inf clamp结果或普通浮点近似断言替代该验证。

```bash
cmake --build build-animation-two-active -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

全部恢复后核对生产和Task 1功能测试diff为0，复跑 **4/4、89/89、10/10**。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  -G'anim_layer_queue_transition' -- engine/src/animation/animation.h | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容两项活动override transition'),\n" "$TASK1_SHA8"
```

把tuple加入FIFO告警行后，运行 `python3 engine/tests/test_status_ledger.py`。预期exit 1，唯一finding为缺该交付行，88个文档delivered对89个合同要求。

- [ ] **Step 3: 当前文档与合同GREEN**

```bash
printf '| Cry兼容两项活动override transition | `%s` | `engine/src/animation/animation.h` | `anim_layer_queue_transition` | `test_animation` |\n' "$TASK1_SHA8"
```

插入FIFO告警行后。当前文档记录两项活动、独立time/事件、priority/fabs、负/零time、shaping手算、旧到尾、保留time、原子拒绝和清理。`cryengine_parity.md` 新增 `CRY-ANIM-TWO-ACTIVE-TRANSITION-001`，引用规格全部参考路径，只写source-derived + unit/CTest。

开放边界精确保留三到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue和完整parity；不得写成八项窗口已完成。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **89 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **89 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record two active animation transition"
```

独立Task 2审查确认变异、当前事实、日期历史和合同范围；Critical/Important修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-28-animation-two-active-transition-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应TDD循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、变异证据和89-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a2active-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2active-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a2active-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-a2active-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2active-tsan -j2 --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-a2active-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期ASan/UBSan/显式LSan **4/4**、TSan **2/2**，无诊断且不关闭LSan。

- [ ] **Step 2: 全量、703项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-two-active -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a2active-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2active-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a2active-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch审查**

检查真实双采样、 shaping、独立时间/事件、zero-weight/no-pose、预淡出no-pose继续推进且不复活、旧到尾/priority完成、提升顺序、保留time、冲突拒绝、locomotion、公开布局、89-row台账和开放边界。Critical/Important逐项TDD修复并范围化复审。

- [ ] **Step 4: 最终HEAD archive/clean**

先用 `docs: record two active transition validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a2active-archive-src build-a2active-archive build-a2active-clean-src
mkdir build-a2active-archive-src
git archive HEAD | tar -x -C build-a2active-archive-src
test ! -e build-a2active-archive-src/.git
cmake -S build-a2active-archive-src/engine -B build-a2active-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2active-archive -j2 --target core_app
ctest --test-dir build-a2active-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-two-active-transition \
  "$PWD" build-a2active-clean-src
cmake -S build-a2active-clean-src/engine -B build-a2active-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2active-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a2active-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive注册0不计PASS；clean必须 **2/2 PASS**。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

远端前进则普通集成，禁止强推。可fast-forward时：

```bash
git merge --ff-only animation-two-active-transition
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

按实际run/job/step记录主CI、Windows、Proton、QUIC、Snowflake和平台GPU；cancelled/skipped/not triggered不计PASS。

- [ ] **Step 6: 收据复验与推送**

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、审查并推送。纯收据提交后七项合同必须 **7/7 PASS**，普通推送并核对 `ls-remote`；不循环等待收据提交自身CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-two-active-transition
git worktree prune
git branch -d animation-two-active-transition
git status --short --branch
```

只删除本切片SDD和工作树，保留sibling。三到八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、真实GPU、QNX、`#326`和完整CryENGINE parity保持开放，长期goal不complete。
