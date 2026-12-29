# Animation 七项活动 Override Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将最多六项活动 override transition 扩为最多七项，第七项使用 `queued_tail[4]` 保存独立状态，按 Cry 顺序缩放/shaping/归一化混合，并保持每次求值最多移除一个队首。

**Architecture:** 复用现有 `AnimQueuedClip` 元数据，不改变公开 API 或结构布局。只在有效第七项存在时进入七项权重和采样分支，保留二至六项公式及运算顺序；提升时旧第二项成为当前项、第三项进入内联、第四至第七项分别左移到 tail 0/tail 1/tail 2/tail 3。

**Tech Stack:** C11、现有 AnimationLayer/AnimQueuedClip/AnimBlendState、CTest/CMake、现有 C test harness、分配失败钩子、深快照、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-30-animation-seven-active-transition-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 隔离树为 `.worktrees/animation-seven-active-transition` 和同名分支，基线 `ba3022c0746b700c303eb96a4ca17079d3fdb817`；保留 sibling，不 reset/rebase 已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，最多七项 override 活动；active_count 包含有效 tail 0/tail 1/tail 2/tail 3/tail 4，第八项原子拒绝。
- 第七项存 `queued_tail[4]`，复用 `time/transition_priority/transition_weight/transition_time/transition_active`；普通顺序尾项这些字段为0。
- 第七项在 `count==capacity==4` 时按既有策略单次扩容到8，`realloc` 允许原地扩展，不能断言指针一定改变；已有更大 capacity 则复用。成功后 capacity 大于旧值且旧 tail 字节保持。
- 强制扩容 OOM 不得改变已有六项、完整 state 或旧尾内容，快照必须深复制 tail 字节。
- 七项 raw 为 `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6), p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6), p2(1-p3)(1-p4)(1-p5)(1-p6), p3(1-p4)(1-p5)(1-p6), p4(1-p5)(1-p6), p5(1-p6), p6`，分别 shaping/归一化；手算18218740720/675361351和24.4不得随生产结果修改。
- 七项独立 time/speed/loop/event/TRS；第七项缺失仍从下层 seed 并按 weight 累计，第二至第六项任一缺失不得阻断第七项采样或事件。
- 每次 evaluate 每层最多移除一个队首，完成帧也先推进第七项 time/event并采样再提升；zero-weight 和预淡出 no-pose 继续推进且不复活。
- 不改公开结构布局；二至六项手算、10项 locomotion、5项 AIM、旧 golden 和普通 FIFO 保持，唯一旧行为变更是第七项由拒绝变为可用。普通FIFO七项时 tail 4存在但 active_count必须为1。
- 新用例只加入现有 test_animation/test_anim_locomotion，CTest 注册704不变；新增七个 animation 用例，实际总数以运行输出为准。
- 测试 fixture `g_clips` 合法扩为7项后访问 clip 6；不得保留数组越界，也不得为通过测试扩大生产 clip lookup 范围。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须先补 RED 再修复并范围化复审。
- 执行方式采用当前会话 `superpowers:subagent-driven-development`，fresh implementer 与独立 reviewer 分责；审查报告不冒充自测证据。

---

### Task 1: 第七项激活、七项求值与逐帧单项出队

**Files:**
- Modify: `engine/src/animation/animation.c:246-400,702-1320`
- Modify: `engine/tests/test_animation.c:33,2942-4602`
- Modify: `engine/tests/test_anim_locomotion.c:248-280`
- Modify only if review finds a cleanup defect: `engine/src/animation/anim_locomotion.c`

**Interfaces:**
- Consumes: `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)`、动态 FIFO 扩容/OOM、共享时间/事件 helper、六项 seeded-pose 和提升逻辑。
- Produces: active_count=7、七项 weight/TRS/event、7→6→5→4→3→2→1逐帧提升；公开函数签名和结构布局不变。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-seven-active \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-seven-active -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-seven-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-seven-active/test_animation
./build-animation-seven-active/test_anim_locomotion
./build-animation-seven-active/test_anim_aim
ctest --test-dir build-animation-seven-active -N
```

已有实际基线为 focused **5/5（0.04秒）**、animation **124/124**、locomotion **10/10**、AIM **5/5**、CTest注册704。若复验不匹配，先记录实际差异并停止实现，不将旧差异误算为本切片 RED。

- [ ] **Step 2: 第七项激活、必要增长、OOM与第八项拒绝 RED**

将 `animation_six_active_oom_and_seventh_reject` 及其 `RUN_TEST` 改名为 `animation_six_active_oom_and_fifo_reject`；删除已过时的第七项拒绝断言，保留第六项容量复用、强制 OOM、tail 元数据和普通 FIFO 原子冲突。把 `static AnimClip g_clips[6];` 改为 `static AnimClip g_clips[7];`。

新增 `animation_seven_active_oom_and_eighth_reject`，先建立六项并覆盖容量4到8的必要增长及旧尾字节保留：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 6u; ++i) {
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
}
u32 old_capacity = st.layers[1].queued_tail_capacity;
ASSERT_EQ(old_capacity, 4u);
AnimQueuedClip before_growth[4];
memcpy(before_growth, st.layers[1].queued_tail, sizeof(before_growth));
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, true, 2.0f));
ASSERT_EQ(st.layers[1].queued_tail_capacity, 8u);
ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
ASSERT_TRUE(memcmp(before_growth, st.layers[1].queued_tail,
                   sizeof(before_growth)) == 0);
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 7u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
ASSERT_TRUE(st.layers[1].queued_tail[4].transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_time, 2.0f, 0.0f);
AnimBlendState before;
memcpy(&before, &st, sizeof(st));
AnimQueuedClip before_tail[5];
memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                   sizeof(before_tail)) == 0);
ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                   sizeof(before_tail)) == 0);
anim_blend_state_destroy(&st);
```

同一用例重新 init 并建立六项，将逻辑 capacity 设为当前 count 4以强制第七项扩容失败：

```c
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 6u; ++i) {
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
}
st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
anim_queue_test_reset();
memcpy(&before, &st, sizeof(st));
AnimQueuedClip before_oom_tail[4];
memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
anim_queue_test_fail_next_realloc();
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                   sizeof(before_oom_tail)) == 0);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, false, 1.0f));
ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
ASSERT_EQ(st.layers[1].queued_tail_capacity, 8u);
anim_blend_state_destroy(&st);
```

同一用例增加普通 FIFO 子场景，证明 tail 4存在不等于第七个活动 transition：

```c
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 7u; ++i) {
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i, 1.0f, false));
}
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 7u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
ASSERT_FALSE(st.layers[1].queued_tail[4].transition_active);
anim_blend_state_destroy(&st);
```

构建并直接运行 `./build-animation-seven-active/test_animation`。预期新用例第一次第七项激活返回 false，实际 **124 PASS + 1 FAIL / 125**；不得修改第八项、深快照、容量增长或普通FIFO断言迎合旧实现。不得断言 realloc 后指针一定改变。

- [ ] **Step 3: 最小第七项激活与 active_count**

在 `anim_layer_queue_transition` 的内联活动分支使用完整 guard：count 0第三项、count 1且 tail 0 active第四项、count 2且 tail 0/tail 1 active第五项、count 3且 tail 0/tail 1/tail 2 active第六项、count 4且 tail 0/tail 1/tail 2/tail 3均 active第七项；count 5及其他 tail 状态原子拒绝。共用 OVERRIDE、crossfade 和有限 transition_time 检查，构造同一 `AnimQueuedClip` 并在 `grow_queued_tail` 成功后才写 `queued_tail[count++]`。

```c
if (L->queued_tail_count > 4u ||
    (L->queued_tail_count >= 1u &&
     !L->queued_tail[0].transition_active) ||
    (L->queued_tail_count >= 2u &&
     !L->queued_tail[1].transition_active) ||
    (L->queued_tail_count >= 3u &&
     !L->queued_tail[2].transition_active) ||
    (L->queued_tail_count == 4u &&
     !L->queued_tail[3].transition_active)) return false;
```

active_count 增加：

```c
u32 seventh = (L->queued_tail_count > 4u &&
               L->queued_tail[4].transition_active) ? 1u : 0u;
return (layer_has_current(L) ? 1u : 0u) +
       (L->queued_transition_active ? 1u : 0u) +
       third + fourth + fifth + sixth + seventh;
```

重跑直接测试，激活/OOM用例转 GREEN；此时不提交只有存储的实现。

- [ ] **Step 4: 18218740720/675361351、独立 time 与六次出队 RED**

新增 `animation_seven_active_weights_times_and_six_step_removal`：七个常量 clip 为4/8/12/16/20/24/28，speed 为1/.5/.25/.125/.0625/.03125/.015625，trans time 全1，duration 全4。第一次 `dt=.5` 断言：

```c
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 271765.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 271765.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 1121525.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 4773925.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 21578141.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 107890705.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 539453525.0f/675361351.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 18218740720.0f/675361351.0f, 3e-5f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
```

第二次 `dt=.5` 输出28且只移除旧第一项：当前为 clip1/time .5/speed .5，内联为 clip2/time .25/priority 1，tail 0为 clip3/time .125/speed .125，tail 1为 clip4/time .0625/speed .0625，tail 2为 clip5/time .03125/speed .03125，tail 3为 clip6/time .015625/speed .015625/loop 状态/priority 1/weight 1/trans_time 1，active_count=6、tail_count=4。第三次 `dt=0` 当前为 clip2、内联 clip3、tail 0为clip4、tail 1为clip5、tail 2为clip6、active_count=5、tail_count=3；第四次 `dt=0` 当前为clip3、内联clip4、tail 0为clip5、tail 1为clip6、active_count=4、tail_count=2；第五次 `dt=0` 当前为clip4、内联clip5、tail 0为clip6、active_count=3、tail_count=1；第六次 `dt=0` 当前为clip5、内联clip6、active_count=2、tail_count=0；第七次 `dt=0` 当前为clip6/time .015625、active_count=1。最后 `dt=.5` 当前 time=.0234375。旧首项完成帧仍先推进第七项 time/event并采样，不得用 `transition_weight==0` 冻结第七项。

直接运行，预期 weights、第七项 time、输出或提升状态 RED。手算18218740720/675361351和后续time不得随生产结果修改。

- [ ] **Step 5: 七项 priority/weight、time/event、TRS与提升实现**

`update_active_weights` 保留现有二至六项分支，仅在最前面增加有效第七项分支：分别 advance p1/p2/p3/p4/p5/p6，按全局约束公式计算 r0..r6，再计算 s0..s6及 `sum=s0+s1+s2+s3+s4+s5+s6`，写回七个 weight 后立即 return。无有效第七项必须落到原六项代码且不得提前 advance，避免重复推进 priority或重排旧表达式。

```c
if (L->queued_tail_count > 4u &&
    L->queued_tail[0].transition_active &&
    L->queued_tail[1].transition_active &&
    L->queued_tail[2].transition_active &&
    L->queued_tail[3].transition_active &&
    L->queued_tail[4].transition_active) {
    AnimQueuedClip *third = &L->queued_tail[0];
    AnimQueuedClip *fourth = &L->queued_tail[1];
    AnimQueuedClip *fifth = &L->queued_tail[2];
    AnimQueuedClip *sixth = &L->queued_tail[3];
    AnimQueuedClip *seventh = &L->queued_tail[4];
    f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                         L->queued_transition_time, dt);
    f32 p2 = advance_transition_priority(&third->transition_priority,
                                         third->transition_time, dt);
    f32 p3 = advance_transition_priority(&fourth->transition_priority,
                                         fourth->transition_time, dt);
    f32 p4 = advance_transition_priority(&fifth->transition_priority,
                                         fifth->transition_time, dt);
    f32 p5 = advance_transition_priority(&sixth->transition_priority,
                                         sixth->transition_time, dt);
    f32 p6 = advance_transition_priority(&seventh->transition_priority,
                                         seventh->transition_time, dt);
    f32 r0 = (1.0f-p1)*(1.0f-p2)*(1.0f-p3)*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
    f32 r1 = p1*(1.0f-p2)*(1.0f-p3)*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
    f32 r2 = p2*(1.0f-p3)*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
    f32 r3 = p3*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
    f32 r4 = p4*(1.0f-p5)*(1.0f-p6);
    f32 r5 = p5*(1.0f-p6);
    f32 r6 = p6;
    f32 s0 = transition_shape(r0), s1 = transition_shape(r1);
    f32 s2 = transition_shape(r2), s3 = transition_shape(r3);
    f32 s4 = transition_shape(r4), s5 = transition_shape(r5);
    f32 s6 = transition_shape(r6);
    f32 sum = s0+s1+s2+s3+s4+s5+s6;
    L->transition_weight = s0/sum;
    L->queued_transition_weight = s1/sum;
    third->transition_weight = s2/sum;
    fourth->transition_weight = s3/sum;
    fifth->transition_weight = s4/sum;
    sixth->transition_weight = s5/sum;
    seventh->transition_weight = s6/sum;
    return;
}
```

正常求值新增 `seven_active = six_active && tail_count>4 && tail[4].transition_active`，保存 seventh clip/duration/previous time，与第六项一样无条件推进并触发事件，包括旧首项weight归零的完成帧。no-pose 活动路径同样推进第七项 time/event，旧当前 time 继续冻结。

第七项采样使用独立数组并始终从 `state->local_*` seed：

```c
AnimQueuedClip *seventh = &L->queued_tail[4];
Vec3 seventh_pos[ANIM_BLEND_MAX_BONES];
Quat seventh_rot[ANIM_BLEND_MAX_BONES];
Vec3 seventh_scl[ANIM_BLEND_MAX_BONES];
memcpy(seventh_pos, state->local_positions, bc * sizeof(Vec3));
memcpy(seventh_rot, state->local_rotations, bc * sizeof(Quat));
memcpy(seventh_scl, state->local_scales, bc * sizeof(Vec3));
if (seventh_clip) {
    clip_sample(seventh_clip, seventh->time, seventh_pos, seventh_rot,
                seventh_scl, state->bone_count);
}
for (u32 b = 0; b < state->bone_count; ++b) {
    sample_pos[b] = vec3_add(
        sample_pos[b], vec3_scale(seventh_pos[b], seventh->transition_weight));
    sample_rot[b] = blend_rotation_weighted(
        sample_rot[b], seventh_rot[b],
        L->transition_weight + L->queued_transition_weight +
            L->queued_tail[0].transition_weight +
            L->queued_tail[1].transition_weight +
            L->queued_tail[2].transition_weight +
            L->queued_tail[3].transition_weight,
        seventh->transition_weight);
    sample_scl[b] = vec3_add(
        sample_scl[b], vec3_scale(seventh_scl[b], seventh->transition_weight));
}
```

该块只在 seven_active 时执行，第七项 clip 为 NULL 也执行累计。第二至第六项 seed 和采样顺序不变。

`promote_queued` 的现有六项分支扩展为：局部复制 tail 0第三项、tail 1第四项、tail 2第五项、tail 3第六项和有效 tail 4第七项，保存旧第二项 time/active/blend，clear/play/restore 后把第三项写入内联；原第四至第六项写回 tail 0/tail 1/tail 2，若第七项有效则再把完整第七项写回 tail 3并设 count=4，否则维持六项原 count。不得 free tail 或再次 promote。

```c
AnimQueuedClip seventh = {0};
bool seven_active = L->queued_tail_count > 4u &&
                    L->queued_tail[4].transition_active;
if (seven_active) seventh = L->queued_tail[4];
/* 保留现有第三至第六项局部复制及clear/play/restore。 */
if (six_active) {
    L->queued_tail[2] = sixth;
    L->queued_tail_count = 3u;
}
if (seven_active) {
    L->queued_tail[3] = seventh;
    L->queued_tail_count = 4u;
}
```

- [ ] **Step 6: 前六项先完成、第七项TRS/event、zero-weight和预淡出**

新增 `animation_seven_active_first_six_complete_before_seventh`：第二至第六项 trans1、第七项 trans4，`dt=1` 后 p1=p2=p3=p4=p5=1/p6=.25，weights 0/0/0/0/0/.9/.1、输出 **24.4**。本帧当前成为 clip1，内联为 clip2/priority 1，tail 0为clip3/priority 1，tail 1为clip4/priority 1，tail 2为clip5/priority 1，tail 3为clip6/priority .25/weight .1/trans4，active_count=6。下一次 `dt=.25` 只再移除旧第二项，active_count=5；再用四个 `dt=0` 依次留下四项、三项、两项和仅第七项。

新增 `animation_seven_active_time_varying_trs_and_events`：

- 当前至第六项为常量4/8/12/16/20/24、identity、scale1；第七项平移24→28、scale1→3、rotation identity→180°Z，事件 `seventh_mid@0.25`，trans time 全1，dt=.5。
- 第七项 time=.5 样本为26/scale2/90°Z；断言位置 **17139833670/675361351**、scale **1214814876/675361351**、rotation z/w **0.59344030/0.80487801**，事件一次且 active_count=7。第七项另加 `seventh_complete_mid@0.75`；继续第二次 `dt=.5`，priority全部到1后仍须先把第七项推进到time 1并完成当帧采样，输出28、scale3、180°Z且第二次事件名称为 `seventh_complete_mid`，随后只提升为active_count=6、tail_count=4，tail 3第七项time为1。
- 另建七项 loop 场景，第七项事件 `seventh_loop_end@1.0`；依次 `dt=1,-.25,-1`，断言第七项 time `0,.75,.75`、事件三次、active_count始终7。

新增 `animation_seven_active_zero_weight_and_prefadeout`：

- 正常七项将 layer weight 设0，第七项speed为 `.015625`，`dt=.5` 后断言七个 time/priority 继续、weight仍0、active_count=7，第七项time为 `.0078125`；下一次 `.5` 仍须推进第七项time/event，tail 3第七项time为 `.015625`，且只提升一次，再用五个 `dt=0` 验证7→6→5→4→3→2→1。zero-weight完成帧也必须断言推进，不能只检查clip/active_count。
- 非基础层先以0.25秒 fade-out 再建立七项，后续六项 trans time 全1。连续四次 `dt=.25` 后 blend 到零且六个 priority 到1；旧 time 从第二次求值起冻结，后续项 time/priority继续，`seventh_fade_mid@0.4` 在第二次求值触发一次。第四次求值只提升为六项，再用五个 `dt=0` 验证逐次留下五项、四项、三项、两项和一项；inactive/blend0始终保留，普通 FIFO no-pose 旧用例不变。

先运行这些用例取得实际 RED，再补齐正常/no-pose推进、采样和提升；不改手算值。若某场景在首次运行已 GREEN，记录历史限制并由Task 2定向变异证明覆盖，不伪造RED。

- [ ] **Step 7: 缺失 clip 与 locomotion 清理**

新增 `animation_seven_active_missing_earlier_still_samples_seventh`，七个位置基准为4/8/12/16/20/24/28，分别把第二、第三、第四、第五、第六项 clip 设为99缺失，dt=.5：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 18216566600.0f/675361351.0f, 3e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 18205282420.0f/675361351.0f, 3e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 18142357920.0f/675361351.0f, 3e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 17787177900.0f/675361351.0f, 3e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 15629363800.0f/675361351.0f, 3e-5f);
```

以上依次对应第二、第三、第四、第五、第六项缺失且各自seed 0。五个子场景都为第七项加入 `seventh_missing_mid@0.25`，建立队列前重置事件计数并设置 `two_active_event_cb`；求值后分别断言第七项 time=.5、active_count=7、事件计数1和名称匹配。

新增 `animation_seven_active_missing_seventh_uses_seeded_pose`：layer 0 播放位置2、90°Z、scale2；layer 2 当前4、第二8、第三12、第四16、第五20、第六24均 identity/scale1，第七项99缺失。`dt=.5` 后断言：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4192949070.0f/675361351.0f, 3e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 1214814876.0f/675361351.0f, 3e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59344030f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80487801f, 2e-4f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 7u);
```

locomotion 既有 `loco_apply_clears_active_transitions` 在两个层都建立第七项并先断言 active_count=7；apply 后每行断言 count/active=1、tail count=0、内联活动字段清零、当前 transition_weight=1，旧2.625姿态不变。现有 `queued_tail_count=0` 清理若已满足，不改生产 locomotion。

- [ ] **Step 8: 完整 focused、独立Task 1审查与提交**

把七个新用例加入 `TEST_MAIN_BEGIN`，按缺失第七项、缺失先前项、weights/removal、first-six-complete、TRS/events、zero/prefade、OOM/eighth 的顺序运行。

```bash
cmake --build build-animation-seven-active -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-seven-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-seven-active/test_animation
./build-animation-seven-active/test_anim_locomotion
./build-animation-seven-active/test_anim_aim
git diff --check
```

若新增七项且无其他变化，预期 focused **5/5**、animation **131/131**、locomotion **10/10**、AIM **5/5**，CTest注册704；最终只记录实际输出。独立 Task 1 审查重点为真实七项 weight/TRS/event、所有缺失 clip seed、容量4到8增长、OOM深快照、六次出队、第七项元数据、完成帧、预淡出、普通FIFO和旧二至六项兼容。Critical/Important 先补 RED 再修复并范围化复审。

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c \
  engine/tests/test_anim_locomotion.c
git commit -m "feat: add seven active animation transition"
git rev-parse HEAD
```

若审查确实修改 `anim_locomotion.c` 或其他生产文件，将其一并审查和提交，不预先假设需要修改。

### Task 2: 十四类变异、当前文档与第94行台账

**Files:**
- Modify: `engine/tests/test_status_ledger.py:140-155`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1生产SHA、RED/GREEN、focused5/5、实际animation/locomotion/AIM计数。
- Produces: 第 **94** 个 delivered“Cry兼容七项活动override transition”；14 open、32 kept和9个合同文档不变，第八项仍开放。

- [ ] **Step 1: 十四类变异分别 RED 并精确恢复**

每次只改一处，构建并运行 animation/locomotion；记录实际 PASS/FAIL及目标断言，随后精确恢复原表达式并确认临时 diff 为0：

1. 先前项不乘 `1-p6`：18218740720/675361351和24.4断言 RED。
2. 七项不归一化：weight/output断言 RED。
3. 第七项 time 不推进：独立 time/TRS断言 RED。
4. 漏第七项事件：seventh_mid/wrap及缺失先前项事件计数 RED。
5. 一帧连续移除两项：全部 priority 到1后的 active_count=6断言 RED。
6. 提升丢第七项 priority/time：tail 3 priority/time及后续time断言 RED。
7. 第八项覆盖 tail：完整 state及五项深尾快照 RED。
8. 第七项 OOM 预提交 pointer/capacity/count：完整 state及四项深尾快照 RED。
9. no-pose 第七项停止或复活：预淡出 time/priority/active/blend断言 RED。
10. active_count 漏 tail 4：第七项 active_count=7断言 RED。
11. 第七项 clip 缺失时跳过 seed/weight：4192949070/675361351、1214814876/675361351和 nlerp断言 RED。
12. 以第二至第六项 clip 全部有效作为第七项求值前置：五个缺失场景分别检查目标output、time和event，确保相关断言实际执行并RED。
13. 旧首项完成帧以 `transition_weight==0` 冻结第七项 time/event：visible输出28/scale3/180°Z和 `seventh_complete_mid`、zero-weight tail 3 time `.015625`分别取得RED，不能用首次time断言短路替代。
14. active_count 仅凭 `queued_tail_count>4` 而不检查 `transition_active` 就计入第七项：普通FIFO七项场景的 active_count=1断言 RED，同时确认第七项激活场景仍需要正确guard。

```bash
cmake --build build-animation-seven-active -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-seven-active \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

无条件改变 realloc 行为若会破坏旧 FIFO 不变量，不计有效行为证据；OOM 变异只放在第七项扩容提交路径。若早期断言短路导致目标断言未执行，增加定向探针，不以同一测试任意失败替代目标行为证据。逐轮日志保留到独立审查完成，无效探针结果不计证据。全部恢复后复跑 focused **5/5**及实际直接计数，并核对生产和 Task 1测试 diff 为0。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  --grep='^feat: add seven active animation transition$' | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容七项活动override transition'),\n" "$TASK1_SHA8"
```

把 tuple 加入六项活动行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，93个文档 delivered 对94个合同要求。若 finding 多于一个，先修正本切片文档/台账操作，不忽略既有问题。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容七项活动override transition | `%s` | `engine/src/animation/animation.c` | `u32 seventh = (L->queued_tail_count > 4u &&` | `test_animation` |\n' "$TASK1_SHA8"
```

用 `git log --reverse -S'u32 seventh = (L->queued_tail_count > 4u &&' -- engine/src/animation/animation.c` 验证 anchor 首次由Task 1生产提交引入，不能使用历史六项 anchor或修改验证器。

插入六项活动行后。当前文档记录第七项 tail 4、容量4到8必要增长及旧尾字节保留、强制OOM深快照、七项 raw/shaping/归一化、18218740720/675361351和24.4、独立 TRS/event、逐帧单项出队、第四至第七项左移及元数据、所有缺失 clip seed、完成帧、zero-weight/no-pose、普通FIFO active_count和旧兼容。`cryengine_parity.md` 新增 `CRY-ANIM-SEVEN-ACTIVE-TRANSITION-001`，只写 source-derived + unit/CTest，不写动态参考差分。

开放边界保留第八项、additive、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after和完整 parity，不写成八项完成。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **94 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **94 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record seven active animation transition"
```

独立 Task 2 审查确认十四类变异及目标断言、逐轮日志、当前事实、日期历史和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-30-animation-seven-active-transition-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、十四类变异证据和94-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a7active-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a7active-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a7active-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-a7active-asan/test_animation
./build-a7active-asan/test_anim_locomotion
./build-a7active-asan/test_anim_aim

cmake -S engine -B build-a7active-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a7active-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-a7active-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期 ASan/UBSan/显式LSan **5/5**、TSan **3/3**，无诊断且不关闭 LSan；记录实际 Clang 版本、直接计数和耗时。

- [ ] **Step 2: 全量、704项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-seven-active -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-seven-active \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a7active-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a7active-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a7active-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-seven-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **704**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录，修复前或中断的 run 不计最终验收。

- [ ] **Step 3: whole-branch 审查**

检查真实七项 weight/TRS/event、第二至第七项缺失 seed、容量4到8增长、OOM深快照、旧到尾、逐帧单项出队、提升元数据、zero-weight/no-pose、预淡出、第八项拒绝、完成帧、普通FIFO、locomotion、公开布局、94-row台账和开放边界。Critical/Important 逐项 TDD 修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record seven active transition validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a7active-archive-src build-a7active-archive build-a7active-clean-src
mkdir build-a7active-archive-src
git archive HEAD | tar -x -C build-a7active-archive-src
test ! -e build-a7active-archive-src/.git
cmake -S build-a7active-archive-src/engine -B build-a7active-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a7active-archive -j2 --target core_app
ctest --test-dir build-a7active-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-seven-active-transition \
  "$PWD" build-a7active-clean-src
test "$(git -C build-a7active-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-a7active-clean-src/engine -B build-a7active-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a7active-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a7active-clean-src/r \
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
git merge --ff-only animation-seven-active-transition
cmake --build build-aoi-net -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-aoi-net \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion|test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
./build-aoi-net/test_animation
./build-aoi-net/test_anim_locomotion
./build-aoi-net/test_anim_aim
```

预期 **12/12 PASS** 后：

```bash
git push origin master
test "$(git ls-remote origin refs/heads/master | cut -f1)" = "$(git rev-parse HEAD)"
```

按实际 run/job/step 记录主 CI、Windows、后续Proton、QUIC、Snowflake 和平台 GPU；cancelled/skipped/not triggered 不计 PASS，WARP/Proton 不冒充真实 GPU。网络失败时有界重试并保留工作树，不能改做强推或静默更换传输。

- [ ] **Step 6: 收据复验与推送**

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、独立审查并普通推送。以 `docs: record seven active transition remote receipts` 提交后，七项合同必须 **7/7 PASS**；主工作树fast-forward并独立复验七项合同，再普通推送并核对 `ls-remote`。不循环等待或追加收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-seven-active-transition
git worktree prune
git branch -d animation-seven-active-transition
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。第八项活动窗口、additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
