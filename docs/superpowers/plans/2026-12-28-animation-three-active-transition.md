# Animation 三项活动 Override Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将两项活动override transition扩为最多三项，第三项使用动态尾项保存独立元数据，按Cry顺序缩放/shaping/归一化混合，并每次求值最多移除一个队首。

**Architecture:** 扩展AnimQueuedClip的time/priority/weight/trans_time/active，第三项存tail 0。求值统一更新二/三项权重并推进独立时间事件，按累计weight混合TRS；提升时第二项成为当前项、第三项移入内联，普通两项和顺序FIFO保持。

**Tech Stack:** C11、现有AnimationLayer/AnimQueuedClip/AnimBlendState、CTest/CMake、现有C test harness、分配失败钩子、Clang sanitizers、Python状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-three-active-transition-design.md`；Cry参考固定v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-three-active-transition` 和同名分支，保留sibling；不reset/rebase已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，最多三项override活动；active_count包含有效tail 0，第四项原子拒绝。
- 第三项元数据精确为 `time/transition_priority/transition_weight/transition_time/transition_active`，存 `queued_tail[0]`；顺序尾项这些字段为0。
- 第三项OOM不得改变已有两项、完整state或旧尾内容；成功后才提交指针/capacity/新项。
- 三项raw为 `(1-p1)(1-p2), p1(1-p2), p2`，分别shaping并归一化；手算72/7和8.4。
- 三项独立time/speed/loop/event/TRS；每次evaluate最多移除一个队首，提升保留第三项全部元数据。
- zero-weight继续推进；预淡出no-pose推进第二/第三项且不复活，普通顺序FIFO不变。
- 公开struct布局变化要求整体重编译；两项89项animation、10项locomotion基线及旧golden保持。
- 新用例只加入现有test_animation/test_anim_locomotion，CTest注册703不变；最终预期animation 96/96、locomotion 10/10。
- 不改资产、GPU、网络或Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX暂停，`#326`未复现、未归因。
- 每个生产任务独立审查，最后whole-branch审查；Critical/Important必须TDD修复并范围化复审。

---

### Task 1: 第三项元数据、三项求值与逐帧单项出队

**Files:**
- Modify: `engine/src/animation/animation.h:28-64`
- Modify: `engine/src/animation/animation.c:230-340,540-850`
- Modify: `engine/src/animation/anim_locomotion.c` only if review finds third cleanup gap
- Test: `engine/tests/test_animation.c`
- Test: `engine/tests/test_anim_locomotion.c`

**Interfaces:**
- Consumes: 两项活动API、动态FIFO扩容/OOM、共享时间/事件helper、预淡出保留和现有locomotion清理。
- Produces: 第三项元数据、active_count=3、三项weight/TRS/event及三项到两项提升。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-three-active \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-three-active -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-three-active/test_animation
./build-animation-three-active/test_anim_locomotion
```

预期 **4/4、89/89、10/10**，注册703。

- [ ] **Step 2: 第三项字段、OOM与第四项拒绝RED**

新增 `animation_three_active_oom_and_fourth_reject`：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
anim_queue_test_reset();
AnimBlendState before;
memcpy(&before, &st, sizeof(st));
anim_queue_test_fail_next_realloc();
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
ASSERT_TRUE(st.layers[1].queued_tail[0].transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0f, 0.0f);
memcpy(&before, &st, sizeof(st));
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
anim_blend_state_destroy(&st);
```

先构建，预期缺 `transition_active/time` 或第三项仍false而RED。实现字段/第三项激活后运行该用例GREEN，但不提交只有存储的生产commit。

- [ ] **Step 3: 尾项元数据、第三项激活与active_count**

`AnimQueuedClip` 在looping后追加：

```c
f32 time;
f32 transition_priority;
f32 transition_weight;
f32 transition_time;
bool transition_active;
```

active_count第三项必须带tail count guard：

```c
u32 third = (L->queued_tail_count > 0u &&
             L->queued_tail[0].transition_active) ? 1u : 0u;
return (layer_has_current(L) ? 1u : 0u) +
       (L->queued_transition_active ? 1u : 0u) + third;
```

`anim_layer_queue_transition` 在内联第二项已活动时走第三项分支：tail count必须0、override、无同层crossfade、有限trans time；构造完整 `AnimQueuedClip`，grow成功后才写tail 0/count。已有第三项时第四项false。无第三项的旧首项/第二项路径保持原顺序。

第三项成功不分配额外公开对象，只使用既有尾扩容；OOM临时realloc失败不得写state。顺序 `AnimQueuedClip item={clip,speed,loop}` 的其余字段自动为0。

- [ ] **Step 4: 72/7、独立time与两次出队RED**

新增 `animation_three_active_weights_times_and_two_step_removal`：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 3u; ++i) {
    f32 x = 4.0f * (f32)(i + 1u);
    init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
}
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, false, 1.0f));
anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f/7.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f/7.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f/7.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 72.0f/7.0f, 1e-5f);
anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 12.0f, 1e-6f);
ASSERT_EQ(st.layers[1].clip_index, 1u);
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
ASSERT_EQ(st.layers[1].clip_index, 2u);
ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
anim_blend_state_destroy(&st);
```

在只有第三项存储的实现上运行，预期active_count/weights/输出或第二项提升RED。

- [ ] **Step 5: 三项priority/weight、独立时间事件与累计TRS**

提取 `advance_transition_priority(f32 *priority,f32 trans_time,f32 dt)`，统一负/零time、fabs和clamp。`update_active_weights` 必须先分别推进内联p1和有效第三项p2；无第三项时保留两项公式，有第三项时：

```c
f32 p1 = L->queued_transition_priority;
f32 p2 = L->queued_tail[0].transition_priority;
f32 r0 = (1.0f-p1)*(1.0f-p2);
f32 r1 = p1*(1.0f-p2);
f32 r2 = p2;
f32 s0 = transition_shape(r0), s1 = transition_shape(r1), s2 = transition_shape(r2);
f32 sum = s0+s1+s2;
L->transition_weight = s0/sum;
L->queued_transition_weight = s1/sum;
L->queued_tail[0].transition_weight = s2/sum;
```

求值在第二项之外识别 `three_active = two_active && tail_count>0 && tail[0].transition_active`，保存第三项clip/duration/prev time，分别推进第二/第三time并调用各自事件。`transition_done` 改为当前 `transition_weight<=0` 或旧active非loop到尾，不再只看p1。no-pose活动路径也调用同一 `update_active_weights`，旧time冻结而第二/第三time/event推进，只在当前 `transition_weight<=0` 时记录一个提升；普通顺序FIFO no-pose保持原分支。

旋转累计helper：

```c
static Quat blend_rotation_weighted(Quat base, Quat next,
                                    f32 base_weight, f32 next_weight) {
    if (next_weight <= 0.0f) return base;
    if (base_weight <= 0.0f) return next;
    return quat_nlerp(base, next, next_weight/(base_weight+next_weight));
}
```

位置/缩放先计算当前+第二项加权和；有第三项时再加第三项weight。旋转先以w0/w1累计，再以w0+w1和w2加入第三项。无第三项时结果与两项完全一致。

- [ ] **Step 6: p1先完成、第三项TRS/event、zero-weight和预淡出**

新增 `animation_three_active_first_completes_before_third`：第二项trans1、第三项trans4，dt=1后p1=1/p2=.25，weights 0/.9/.1、输出8.4；本帧只移除当前项，第二项成为当前，第三项以p=.25和已推进time进入内联，active_count=2。

新增 `animation_three_active_time_varying_trs_and_events`：

- 旧/第二常量4/8、identity旋转、scale1；第三平移8→12、scale1→3、rotation identity→180°Z、事件 `third_mid@0.25`，trans time均1，dt=.5。
- 第三项time=.5样本为平移10、scale2、90°Z；weights 1/7/1/7/5/7，手算最终位置 **62/7=8.857142**、scale **12/7=1.714285**。旋转按项目nlerp分量公式独立计算：未归一化z=`(5/7)*sin(45°)`、w=`2/7+(5/7)*cos(45°)`，归一化后z/w为 **0.53827497/0.84276928**，对应65.132571°，不得误用slerp的64.285714°。
- 第三项事件触发一次且三项均仍在；另建三项loop场景，覆盖第三项正向/反向wrap和完整周期，active_count保持3且current不被误移除。

新增 `animation_three_active_missing_second_still_samples_third`：当前clip0有效、第二项索引99缺失、第三项clip2有效，weights 1/7/1/7/5/7时缺失第二项以seed 0参与，手算64/7；旧实现连第三项也跳过而实际94 PASS+1 FAIL/95。修复为第二项数组始终seed，仅在其clip有效时采样，第三项累计不再依赖第二项lookup；无第三项的两项缺失路径仍输出旧4。提升用例同时锁定第三项speed/loop/trans_time/weight，并以非零dt验证提升后time/priority。

新增 `animation_three_active_missing_third_uses_seeded_pose`：基层位置2、90°Z、scale2，层2当前4/第二8显式identity/scale1，第三项99缺失；weights 1/7/1/7/5/7手算位置22/7、scale12/7和nlerp z/w0.53827497/0.84276928。旧实现跳过第三项贡献而实际95 PASS+1 FAIL/96。修复为third数组始终seed、仅clip有效时采样并无条件累计。

新增 `animation_three_active_zero_weight_and_prefadeout`：

- 正常三项将layer weight设0，推进后断言三项time/priority继续、weight仍0，完成时每次只提升一项。
- 非基础层先fade-out再建立三项，blend到零后旧time冻结，第二/第三priority/time/event继续且不复活；当前weight==0时每次只提升一项，提升后仍inactive/blend0，普通FIFO no-pose不变。

把既有 `loco_apply_clears_two_active_transition` 改名为 `loco_apply_clears_active_transitions`，在两个层都加入第三项并先断言active_count=3；apply后count/active=1、tail count=0、全部内联活动字段清零，当前transition_weight=1，旧2.625姿态不变。

先观察目标RED，再完成最小实现；不得修改手算值适应错误生产代码。

- [ ] **Step 7: 三项到两项提升与完整focused**

`promote_queued` 在普通两项活动分支前检测有效第三项：

1. 局部复制tail 0第三项POD元数据；
2. 保存第二项clip/speed/loop/time和旧active/blend/blend_time；
3. clear_queued并play_current第二项，恢复其time及旧inactive/blend；
4. 将第三项clip/speed/loop/time/priority/weight/trans_time/active写入内联并设has_queued=true；
5. tail count为0、当前transition_weight=1，return。

不得再次调用promote，不得free tail容量。普通两项及动态FIFO分支不变。

```bash
cmake --build build-animation-three-active -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-three-active/test_animation
./build-animation-three-active/test_anim_locomotion
git diff --check
```

预期 **4/4、96/96、10/10**，CTest注册703。独立Task 1审查重点为真实三项weight/TRS/event、OOM、两次出队、第三项元数据和预淡出。通过后：

```bash
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c \
  engine/tests/test_anim_locomotion.c
git commit -m "feat: add three active animation transition"
```

### Task 2: 十类变异、当前文档与第90行台账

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
- Consumes: Task 1生产SHA、RED/GREEN、focused4/4、animation96/96、locomotion10/10。
- Produces: 第 **90** 个delivered“Cry兼容三项活动override transition”；14 open、32 kept和9个合同文档不变，四到八项仍开放。

- [ ] **Step 1: 十类变异分别RED并精确恢复**

每次只改一处并运行animation/locomotion：

1. 先前项不乘1-p2：72/7和8.4断言RED。
2. 三项不归一化：weight/output断言RED。
3. 第三项time不推进：独立time/TRS断言RED。
4. 漏第三项事件：third_mid/wrap事件计数RED。
5. 一帧连续移除两项：p1=p2=1后的active_count=2断言RED。
6. 提升丢第三项priority/time：内联p=1/time=.25或p=.25断言RED。
7. 第四项覆盖tail：完整state原子断言RED。
8. 第三项OOM预提交pointer/capacity/count：完整state memcmp RED。
9. no-pose第三项停止或复活：预淡出time/priority/active/blend断言RED。
10. active_count漏tail：第三项active_count=3断言RED。

```bash
cmake --build build-animation-three-active -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

全部恢复后核对生产和Task 1测试diff为0，复跑 **4/4、96/96、10/10**。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  -G'bool transition_active' -- engine/src/animation/animation.h | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容三项活动override transition'),\n" "$TASK1_SHA8"
```

把tuple加入两项活动行后，运行 `python3 engine/tests/test_status_ledger.py`。预期exit 1，唯一finding为缺该交付行，89个文档delivered对90个合同要求。

- [ ] **Step 3: 当前文档与合同GREEN**

```bash
printf '| Cry兼容三项活动override transition | `%s` | `engine/src/animation/animation.h` | `bool transition_active;` | `test_animation` |\n' "$TASK1_SHA8"
```

插入两项活动行后。当前文档记录第三项元数据/OOM、三项raw/shaping/归一化、72/7和8.4、独立TRS/event、逐帧单项出队、元数据提升、zero-weight/no-pose和旧兼容。`cryengine_parity.md` 新增 `CRY-ANIM-THREE-ACTIVE-TRANSITION-001`，只写source-derived + unit/CTest。

开放边界保留四到八项、additive、复杂flags、fade/crossfade完整组合、deferred queue和完整parity，不写成八项完成。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **90 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **90 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record three active animation transition"
```

独立Task 2审查确认变异、当前事实、日期历史和合同范围；Critical/Important修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-28-animation-three-active-transition-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应TDD循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、变异证据和90-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a3active-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3active-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a3active-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-a3active-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3active-tsan -j2 --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-a3active-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期ASan/UBSan/显式LSan **4/4**、TSan **2/2**，无诊断且不关闭LSan。

- [ ] **Step 2: 全量、703项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-three-active -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a3active-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3active-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a3active-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch审查**

检查真实三项weight/TRS/event、OOM、旧到尾、逐帧单项出队、提升元数据、zero-weight/no-pose、预淡出、第四项拒绝、locomotion、公开布局、90-row台账和开放边界。Critical/Important逐项TDD修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终HEAD archive/clean**

先用 `docs: record three active transition validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a3active-archive-src build-a3active-archive build-a3active-clean-src
mkdir build-a3active-archive-src
git archive HEAD | tar -x -C build-a3active-archive-src
test ! -e build-a3active-archive-src/.git
cmake -S build-a3active-archive-src/engine -B build-a3active-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3active-archive -j2 --target core_app
ctest --test-dir build-a3active-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-three-active-transition \
  "$PWD" build-a3active-clean-src
cmake -S build-a3active-clean-src/engine -B build-a3active-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3active-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a3active-clean-src/r \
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
git merge --ff-only animation-three-active-transition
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
git worktree remove .worktrees/animation-three-active-transition
git worktree prune
git branch -d animation-three-active-transition
git status --short --branch
```

只删除本切片SDD和工作树，保留sibling。四到八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、真实GPU、QNX、`#326`和完整CryENGINE parity保持开放，长期goal不complete。
