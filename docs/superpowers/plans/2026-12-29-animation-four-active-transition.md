# Animation 四项活动 Override Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将最多三项活动 override transition 扩为最多四项，第四项使用 `queued_tail[1]` 保存独立状态，按 Cry 顺序缩放/shaping/归一化混合，并保持每次求值最多移除一个队首。

**Architecture:** 复用现有 `AnimQueuedClip` 元数据，不改变公开 API 或结构布局。只在有效第四项存在时进入四项权重和采样分支，保留两项/三项公式及运算顺序；提升时旧第二项成为当前项、第三项进入内联、第四项左移到 tail 0。

**Tech Stack:** C11、现有 AnimationLayer/AnimQueuedClip/AnimBlendState、CTest/CMake、现有 C test harness、分配失败钩子、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-29-animation-four-active-transition-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-four-active-transition` 和同名分支，保留 sibling；不 reset/rebase 已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，最多四项 override 活动；active_count 包含有效 tail 0/tail 1，第五项原子拒绝。
- 第四项存 `queued_tail[1]`，复用 `time/transition_priority/transition_weight/transition_time/transition_active`；普通顺序尾项这些字段为0。
- 普通第四项激活复用既有容量，不得无谓 realloc；强制扩容 OOM 不得改变已有三项、完整 state 或旧尾内容。
- 四项 raw 为 `(1-p1)(1-p2)(1-p3), p1(1-p2)(1-p3), p2(1-p3), p3`，分别 shaping 并归一化；手算14.75和12.4。
- 四项独立 time/speed/loop/event/TRS；第四项缺失仍从下层 seed 并按 weight 累计，第二/第三项缺失不得阻断第四项。
- 每次 evaluate 每层最多移除一个队首，提升保留第四项全部元数据；zero-weight 和预淡出 no-pose 继续推进且不复活。
- 不改公开结构布局；两项/三项96项 animation、10项 locomotion 基线及旧 golden 保持，唯一旧行为变更是第四项由拒绝变为可用。
- 新用例只加入现有 test_animation/test_anim_locomotion，CTest 注册703不变；新增七个 animation 用例，实际总数以运行输出为准。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。
- 执行方式采用当前会话 `superpowers:executing-plans` 内联执行；独立审查可由 fresh reviewer 完成，不把审查报告当作自测证据。

---

### Task 1: 第四项激活、四项求值与逐帧单项出队

**Files:**
- Modify: `engine/src/animation/animation.c:246-393,644-880`
- Modify: `engine/tests/test_animation.c:2849-3146`
- Modify: `engine/tests/test_anim_locomotion.c:248-278`
- Modify only if review finds a cleanup defect: `engine/src/animation/anim_locomotion.c:60-90`

**Interfaces:**
- Consumes: `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)`、动态 FIFO 扩容/OOM、共享时间/事件 helper、三项 seeded-pose 和提升逻辑。
- Produces: active_count=4、四项 weight/TRS/event、4→3→2→1逐帧提升；公开函数签名和结构布局不变。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-four-active \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-four-active -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-four-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-four-active/test_animation
./build-animation-four-active/test_anim_locomotion
```

预期 focused **4/4**、animation **96/96**、locomotion **10/10**，CTest 注册703。若不匹配，先记录实际基线并停止实现，调查本切片前已有差异。

- [ ] **Step 2: 第四项激活、容量复用、OOM与第五项拒绝 RED**

将 `animation_three_active_oom_and_fourth_reject` 及其 `RUN_TEST` 改名为 `animation_three_active_oom_and_fifo_reject`；删除已过时的第四项拒绝断言，保留第三项 OOM、tail 0 元数据和以下普通 FIFO 原子冲突：

```c
memcpy(&before, &st, sizeof(st));
ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
```

新增 `animation_four_active_oom_and_fifth_reject`，先覆盖普通容量复用：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
AnimQueuedClip *old_tail = st.layers[1].queued_tail;
u32 old_capacity = st.layers[1].queued_tail_capacity;
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.25f, true, 2.0f));
ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 4u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
ASSERT_TRUE(st.layers[1].queued_tail[1].transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 2.0f, 0.0f);
AnimBlendState before;
memcpy(&before, &st, sizeof(st));
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
anim_blend_state_destroy(&st);
```

同一用例重新 init 并建立三项，将逻辑 capacity 设为1以强制第四项扩容：

```c
anim_blend_state_init(&st, 4u);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
anim_queue_test_reset();
memcpy(&before, &st, sizeof(st));
anim_queue_test_fail_next_realloc();
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
anim_blend_state_destroy(&st);
```

构建并直接运行 `./build-animation-four-active/test_animation`。预期新用例第一次第四项激活返回 false，实际 **96 PASS + 1 FAIL / 97**；不得通过修改第五项或容量断言迎合旧实现。

- [ ] **Step 3: 最小第四项激活与 active_count**

在 `anim_layer_queue_transition` 的内联活动分支中只允许 count 0第三项或“count 1且 tail 0 active”的第四项，count 2及其他 tail 状态原子拒绝。两项共用 OVERRIDE、crossfade 和有限 transition_time 检查，构造同一 `AnimQueuedClip` 并在 `grow_queued_tail` 成功后才写 `queued_tail[count++]`。

active_count 使用完整 count guard：

```c
u32 third = (L->queued_tail_count > 0u &&
             L->queued_tail[0].transition_active) ? 1u : 0u;
u32 fourth = (L->queued_tail_count > 1u &&
              L->queued_tail[1].transition_active) ? 1u : 0u;
return (layer_has_current(L) ? 1u : 0u) +
       (L->queued_transition_active ? 1u : 0u) + third + fourth;
```

重跑直接测试，激活/OOM用例转 GREEN；此时不提交只有存储的实现。

- [ ] **Step 4: 14.75、独立 time 与三次出队 RED**

新增 `animation_four_active_weights_times_and_three_step_removal`：四个常量 clip 为4/8/12/16，speed 为1/.5/.25/.125，trans time 全1，duration 全4。第一次 `dt=.5` 断言：

```c
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f/32.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f/32.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f/32.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 25.0f/32.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 14.75f, 1e-5f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
```

第二次 `dt=.5` 输出16且只移除旧第一项：当前为 clip1/time .5/speed .5，内联为 clip2/time .25/priority 1，tail 0为 clip3/time .125/speed .125/loop 状态/priority 1/weight 1/trans_time 1，active_count=3、tail_count=1。第三次 `dt=0` 当前为 clip2、内联 clip3、active_count=2、tail_count=0；第四次 `dt=0` 当前为 clip3/time .125、active_count=1。最后 `dt=.5` 当前 time=.1875。

直接运行，预期 weights、第四项 time、输出或提升状态 RED。手算14.75和后续time不得随生产结果修改。

- [ ] **Step 5: 四项 priority/weight、time/event、TRS与提升实现**

`update_active_weights` 先保留现有两项/三项分支，仅在最前面增加 `if (four_active) { ... return; }`：分别 advance p1/p2/p3，按全局约束公式计算 r0..r3，再计算 s0..s3及 `sum=s0+s1+s2+s3`，写回四个 weight 后立即 return。无有效第四项必须落到原三项代码且不得提前 advance，避免重复推进 priority或重排旧表达式。

正常求值新增 `four_active = three_active && tail_count>1 && tail[1].transition_active`，保存 fourth clip/duration/previous time，与现有第三项一样推进并触发事件。no-pose 活动路径同样推进第四项 time/event，旧当前 time 继续冻结。

第四项采样使用独立数组并始终从 `state->local_*` seed：

```c
AnimQueuedClip *fourth = &L->queued_tail[1];
Vec3 fourth_pos[ANIM_BLEND_MAX_BONES];
Quat fourth_rot[ANIM_BLEND_MAX_BONES];
Vec3 fourth_scl[ANIM_BLEND_MAX_BONES];
memcpy(fourth_pos, state->local_positions, bc * sizeof(Vec3));
memcpy(fourth_rot, state->local_rotations, bc * sizeof(Quat));
memcpy(fourth_scl, state->local_scales, bc * sizeof(Vec3));
if (fourth_clip) {
    clip_sample(fourth_clip, fourth->time, fourth_pos, fourth_rot,
                fourth_scl, state->bone_count);
}
for (u32 b = 0; b < state->bone_count; ++b) {
    sample_pos[b] = vec3_add(
        sample_pos[b], vec3_scale(fourth_pos[b], fourth->transition_weight));
    sample_rot[b] = blend_rotation_weighted(
        sample_rot[b], fourth_rot[b],
        L->transition_weight + L->queued_transition_weight +
            L->queued_tail[0].transition_weight,
        fourth->transition_weight);
    sample_scl[b] = vec3_add(
        sample_scl[b], vec3_scale(fourth_scl[b], fourth->transition_weight));
}
```

该块只在 four_active 时执行，第四项 clip 为 NULL 也执行累计。第二/第三项 seed 和采样顺序不变。

`promote_queued` 的现有三项分支扩展为：局部复制 tail 0第三项和有效 tail 1第四项，保存旧第二项 time/active/blend，clear/play/restore 后把第三项写入内联；若第四项有效则把完整第四项写回 tail 0并设 count=1，否则保持 count=0。不得 free tail 或再次 promote。

- [ ] **Step 6: 前两项先完成、第四项TRS/event、zero-weight和预淡出**

新增 `animation_four_active_first_two_complete_before_fourth`：第二/第三项 trans1、第四项 trans4，`dt=1` 后 p1=1/p2=1/p3=.25，weights 0/0/.9/.1、输出 **12.4**。本帧当前成为 clip1，内联为 clip2/priority 1/weight .9，tail 0为 clip3/priority .25/weight .1/trans4，active_count=3。下一次 `dt=.25` 只再移除旧第二项，active_count=2；再一次 `dt=0` 留下 clip3，active_count=1。

新增 `animation_four_active_time_varying_trs_and_events`：

- 当前/第二/第三项为常量4/8/12、identity、scale1；第四项平移12→16、scale1→3、rotation identity→180°Z，事件 `fourth_mid@0.25`，trans time 全1，dt=.5。
- 第四项 time=.5 样本为14/scale2/90°Z；断言位置 **211/16**、scale **57/32**、rotation z/w **0.58234495/0.81294179**，事件一次且 active_count=4。
- 另建四项 loop 场景，第四项事件 `fourth_loop_end@1.0`；依次 `dt=1,-.25,-1`，断言第四项 time `0,.75,.75`、事件三次、active_count始终4。

新增 `animation_four_active_zero_weight_and_prefadeout`：

- 正常四项将 layer weight 设0，`dt=.5` 后断言四个 time/priority 继续、weight仍0、active_count=4；下一次 `.5` 只提升一次，再用两个 `dt=0` 验证4→3→2→1。
- 非基础层先以0.25秒 fade-out 再建立四项，第二/第三/第四项 trans time 全1。连续四次 `dt=.25` 后 blend 到零且三个 priority 到1；旧 time 从第二次求值起冻结，第二/第三/第四项 time 和 priority 继续，`fourth_fade_mid@0.4` 在第二次求值触发一次。第四次求值只提升为三项，再用两个 `dt=0` 验证逐次留下两项和一项；inactive/blend0始终保留，普通 FIFO no-pose 旧用例不变。

先运行这些用例取得 RED，再补齐正常/no-pose推进、采样和提升；不改手算值。

- [ ] **Step 7: 缺失 clip 与 locomotion 清理**

新增 `animation_four_active_missing_second_or_third_still_samples_fourth`：

```c
/* 第二项99缺失：clips 0/2/3 = 4/12/16，dt=.5。 */
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 29.0f/2.0f, 1e-5f);
ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.5f, 1e-6f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
/* 重新init；第三项99缺失：clips 0/1/3 = 4/8/16，dt=.5。 */
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 103.0f/8.0f, 1e-5f);
ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.5f, 1e-6f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
```

两个子场景都为第四项加入 `fourth_missing_mid@0.25`，建立队列前重置事件计数并设置 `two_active_event_cb`；求值后各断言计数1和名称匹配，证明缺失第二/第三项不会阻断第四项事件。

新增 `animation_four_active_missing_fourth_uses_seeded_pose`：layer 0 播放位置2、90°Z、scale2；layer 2 当前4、第二8、第三12均 identity/scale1，第四项99缺失。`dt=.5` 后断言：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 61.0f/16.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 57.0f/32.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.58234495f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.81294179f, 2e-4f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 4u);
```

locomotion 既有 `loco_apply_clears_active_transitions` 在两个层都建立第四项并先断言 active_count=4；apply 后每行断言 count/active=1、tail count=0、内联活动字段清零、当前 transition_weight=1，旧2.625姿态不变。现有 `queued_tail_count=0` 清理若已满足，不改生产 locomotion。

- [ ] **Step 8: 完整 focused、独立Task 1审查与提交**

把七个新用例加入 `TEST_MAIN_BEGIN`，按缺失第四项、缺失第二/第三项、weights/removal、first-two-complete、TRS/events、zero/prefade、OOM/fifth 的顺序运行。

```bash
cmake --build build-animation-four-active -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-four-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-four-active/test_animation
./build-animation-four-active/test_anim_locomotion
git diff --check
```

预期 focused **4/4**、animation **103/103**、locomotion **10/10**，CTest 注册703。独立 Task 1 审查重点为真实四项 weight/TRS/event、缺失 clip seed、OOM、三次出队、第四项元数据、预淡出和旧二/三项兼容。Critical/Important 先补 RED 再修复并范围化复审。

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c \
  engine/tests/test_anim_locomotion.c
git commit -m "feat: add four active animation transition"
git rev-parse HEAD
```

若审查确实修改 `anim_locomotion.c` 或其他生产文件，将其一并审查和提交，不预先假设需要修改。

### Task 2: 十一类变异、当前文档与第91行台账

**Files:**
- Modify: `engine/tests/test_status_ledger.py:140-150`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1生产SHA、RED/GREEN、focused4/4、animation103/103、locomotion10/10。
- Produces: 第 **91** 个 delivered“Cry兼容四项活动override transition”；14 open、32 kept和9个合同文档不变，五到八项仍开放。

- [ ] **Step 1: 十一类变异分别 RED 并精确恢复**

每次只改一处，构建并运行 animation/locomotion；记录实际 PASS/FAIL，随后精确恢复原表达式并确认临时 diff 为0：

1. 先前项不乘 `1-p3`：14.75和12.4断言 RED。
2. 四项不归一化：weight/output断言 RED。
3. 第四项 time 不推进：独立 time/TRS断言 RED。
4. 漏第四项事件：fourth_mid/wrap事件计数 RED。
5. 一帧连续移除两项：全部 priority 到1后的 active_count=3断言 RED。
6. 提升丢第四项 priority/time：tail 0 priority/time断言 RED。
7. 第五项覆盖 tail：完整 state 原子断言 RED。
8. 第四项 OOM 预提交 pointer/capacity/count：完整 state memcmp RED。
9. no-pose 第四项停止或复活：预淡出 time/priority/active/blend断言 RED。
10. active_count 漏 tail 1：第四项 active_count=4断言 RED。
11. 第四项 clip 缺失时跳过 seed/weight：61/16、57/32和 nlerp断言 RED。

```bash
cmake --build build-animation-four-active -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-animation-four-active \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion)$'
```

无条件改变 realloc 行为若会破坏旧 FIFO 不变量，不计有效行为证据；OOM 变异只放在第四项扩容提交路径。全部恢复后复跑 focused **4/4**、animation **103/103**、locomotion **10/10**，并核对生产和 Task 1测试 diff 为0。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  --grep='^feat: add four active animation transition$' | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容四项活动override transition'),\n" "$TASK1_SHA8"
```

把 tuple 加入三项活动行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，90个文档 delivered 对91个合同要求。若 finding 多于一个，先修正本切片文档/台账操作，不忽略既有问题。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容四项活动override transition | `%s` | `engine/src/animation/animation.c` | `u32 fourth = (L->queued_tail_count > 1u &&` | `test_animation` |\n' "$TASK1_SHA8"
```

插入三项活动行后。当前文档记录第四项 tail 1、容量复用/强制OOM、四项 raw/shaping/归一化、14.75和12.4、独立 TRS/event、逐帧单项出队、第四项左移及元数据、缺失 clip seed、zero-weight/no-pose 和旧兼容。`cryengine_parity.md` 新增 `CRY-ANIM-FOUR-ACTIVE-TRANSITION-001`，只写 source-derived + unit/CTest，不写动态参考差分。

开放边界保留五到八项、additive、复杂 flags、fade/crossfade 完整组合、deferred queue 和完整 parity，不写成八项完成。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **91 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **91 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record four active animation transition"
```

独立 Task 2 审查确认十一类变异、当前事实、日期历史和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-29-animation-four-active-transition-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、十一类变异证据和91-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a4active-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a4active-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a4active-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-a4active-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a4active-tsan -j2 --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-a4active-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式LSan **4/4**、TSan **2/2**，无诊断且不关闭 LSan；记录实际 Clang 版本和耗时。

- [ ] **Step 2: 全量、703项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-four-active -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-four-active \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a4active-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a4active-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a4active-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-four-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录，修复前或中断的 run 不计最终验收。

- [ ] **Step 3: whole-branch 审查**

检查真实四项 weight/TRS/event、第二/第三/第四项缺失 seed、OOM、旧到尾、逐帧单项出队、提升元数据、zero-weight/no-pose、预淡出、第五项拒绝、locomotion、公开布局、91-row台账和开放边界。Critical/Important 逐项 TDD 修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record four active transition validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a4active-archive-src build-a4active-archive build-a4active-clean-src
mkdir build-a4active-archive-src
git archive HEAD | tar -x -C build-a4active-archive-src
test ! -e build-a4active-archive-src/.git
cmake -S build-a4active-archive-src/engine -B build-a4active-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a4active-archive -j2 --target core_app
ctest --test-dir build-a4active-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-four-active-transition \
  "$PWD" build-a4active-clean-src
cmake -S build-a4active-clean-src/engine -B build-a4active-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a4active-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a4active-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册0不计 PASS；clean 必须 **2/2 PASS**，build identity 必须指向最终功能 HEAD。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

远端前进则普通集成并保留他人提交，禁止强推。可 fast-forward 时：

```bash
git merge --ff-only animation-four-active-transition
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

按实际 run/job/step 记录主 CI、Windows、Proton、QUIC、Snowflake 和平台 GPU；cancelled/skipped/not triggered 不计 PASS，WARP/Proton 不冒充真实 GPU。

- [ ] **Step 6: 收据复验与推送**

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、独立审查并普通推送。纯收据提交后七项合同必须 **7/7 PASS**，普通推送并核对 `ls-remote`；不循环等待收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-four-active-transition
git worktree prune
git branch -d animation-four-active-transition
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。五到八项活动窗口、additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
