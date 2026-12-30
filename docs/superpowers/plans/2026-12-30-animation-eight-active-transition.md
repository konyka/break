# Animation 八项活动 Override Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将最多七项活动 override transition 扩为 Cry 参考上限的八项，第八项使用 `queued_tail[5]` 保存独立状态，按 Cry 顺序缩放/shaping/归一化混合，第九项原子拒绝，并保持每次求值最多移除一个队首。

**Architecture:** 复用现有 `AnimQueuedClip` 元数据，不改变公开 API 或结构布局。只在有效第八项存在时进入八项权重和采样分支，保留二至七项公式及运算顺序；提升时旧第二项成为当前项、第三项进入内联、第四至第八项分别左移到 tail 0/tail 1/tail 2/tail 3/tail 4。

**Tech Stack:** C11、现有 AnimationLayer/AnimQueuedClip/AnimBlendState、CTest/CMake、现有 C test harness、分配失败钩子、深快照、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-30-animation-eight-active-transition-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 隔离树为 `.worktrees/animation-eight-active-transition` 和同名分支，基线 `f9bbb706a9d30dba0f4c366e6b6fd39539f778c9`；保留 sibling，不 reset/rebase 已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，最多八项 override 活动；active_count 包含有效 tail 0/tail 1/tail 2/tail 3/tail 4/tail 5，第九项原子拒绝。
- 第八项存 `queued_tail[5]`，复用 `time/transition_priority/transition_weight/transition_time/transition_active`；普通顺序尾项这些字段为0。
- 普通第八项在 count 5且 capacity 8时直接复用 pointer/capacity；下一次 realloc 故障注入下仍必须成功。强制 capacity 5的 OOM 不得改变已有七项、完整 state 或五项深尾字节，恢复后按既有策略扩到10。
- 八项 raw 为 `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p3(1-p4)(1-p5)(1-p6)(1-p7), p4(1-p5)(1-p6)(1-p7), p5(1-p6)(1-p7), p6(1-p7), p7`，分别 shaping/归一化；手算8435512012728/272283820907和28.4不得随生产结果修改。
- 八项分支的 raw/shaping/sum/归一化除法使用 double 中间精度，最终写回 f32；二至七项保持既有 f32 helper和顺序。`transition_shape`原函数不改，可新增本分支专用 `transition_shape_f64`。不得给 `transition_done` 增加 priority==1条件；raw0精确为0时仍出队，`.25^7` shaped>0时不得出队。
- 八项独立 time/speed/loop/event/TRS；第八项缺失仍从下层 seed 并按 weight 累计，第二至第七项任一缺失不得阻断第八项采样或事件。
- 每次 evaluate 每层最多移除一个队首，完成帧也先推进第八项 time/event并采样再提升；zero-weight 和预淡出 no-pose 继续推进且不复活。
- 不改公开结构布局；二至七项手算、10项 locomotion、5项 AIM、旧 golden 和普通 FIFO 保持，唯一旧行为变更是第八项由拒绝变为可用。普通FIFO八项时 tail 5存在但 active_count必须为1。
- 新用例只加入现有 test_animation/test_anim_locomotion，CTest 注册704不变；新增七个 animation 用例，实际总数以运行输出为准。
- 测试 fixture `g_clips` 合法扩为8项后访问 clip 7；不得保留数组越界，也不得为通过测试扩大生产 clip lookup 范围。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须先补 RED 再修复并范围化复审。
- 执行方式采用当前会话 `superpowers:subagent-driven-development`，fresh implementer 与独立 reviewer 分责；审查报告不冒充自测证据。

---

### Task 1: 第八项激活、八项求值与逐帧单项出队

**Files:**
- Modify: `engine/src/animation/animation.c:246-410,714-1439`
- Modify: `engine/tests/test_animation.c:33,2942-5114`
- Modify: `engine/tests/test_anim_locomotion.c:248-280`
- Modify only if review finds a cleanup defect: `engine/src/animation/anim_locomotion.c`

**Interfaces:**
- Consumes: `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)`、动态 FIFO 扩容/OOM、共享时间/事件 helper、七项 seeded-pose 和提升逻辑。
- Produces: active_count=8、八项 weight/TRS/event、8→7→6→5→4→3→2→1逐帧提升；公开函数签名和结构布局不变。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-eight-active \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-eight-active -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-eight-active/test_animation
./build-animation-eight-active/test_anim_locomotion
./build-animation-eight-active/test_anim_aim
ctest --test-dir build-animation-eight-active -N
```

已有实际基线为 focused **5/5（0.04秒）**、animation **131/131**、locomotion **10/10**、AIM **5/5**、CTest注册704。若复验不匹配，先记录实际差异并停止实现，不将旧差异误算为本切片 RED。

- [ ] **Step 2: 第八项激活、容量复用、OOM与第九项拒绝 RED**

将 `animation_seven_active_oom_and_eighth_reject` 及其 `RUN_TEST` 改名为 `animation_seven_active_oom_and_fifo_reject`；删除已过时的第八项拒绝断言，保留第七项容量增长、强制 OOM、tail 元数据和普通 FIFO 原子冲突。把 `static AnimClip g_clips[7];` 改为 `static AnimClip g_clips[8];`。

新增 `animation_eight_active_oom_and_ninth_reject`，先建立七项并注入下一次 realloc 失败，证明 capacity 8直接复用：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 7u; ++i) {
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
}
AnimQueuedClip *old_tail = st.layers[1].queued_tail;
u32 old_capacity = st.layers[1].queued_tail_capacity;
ASSERT_EQ(old_capacity, 8u);
anim_queue_test_reset();
anim_queue_test_fail_next_realloc();
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, true, 2.0f));
ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 8u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
ASSERT_TRUE(st.layers[1].queued_tail[5].transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_time, 2.0f, 0.0f);
AnimBlendState before;
memcpy(&before, &st, sizeof(st));
AnimQueuedClip before_tail[6];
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

同一用例重新 init 并建立七项，将逻辑 capacity 设为当前 count 5以强制第八项扩容失败：

```c
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 7u; ++i) {
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
}
st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
anim_queue_test_reset();
memcpy(&before, &st, sizeof(st));
AnimQueuedClip before_oom_tail[5];
memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
anim_queue_test_fail_next_realloc();
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                   sizeof(before_oom_tail)) == 0);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, false, 1.0f));
ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
ASSERT_EQ(st.layers[1].queued_tail_capacity, 10u);
anim_blend_state_destroy(&st);
```

同一用例增加普通 FIFO 子场景：

```c
anim_blend_state_init(&st, 4u);
for (u32 i = 0; i < 8u; ++i) {
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i, 1.0f, false));
}
ASSERT_EQ(anim_layer_queue_count(&st, 1u), 8u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
ASSERT_FALSE(st.layers[1].queued_tail[5].transition_active);
anim_blend_state_destroy(&st);
```

构建并直接运行 `./build-animation-eight-active/test_animation`。预期新用例第一次第八项激活返回 false，实际 **131 PASS + 1 FAIL / 132**；不得修改第九项、深快照或普通FIFO断言迎合旧实现。

- [ ] **Step 3: 最小第八项激活与 active_count**

在 `anim_layer_queue_transition` 的内联活动分支使用完整 guard：count 0第三项、count 1且 tail 0 active第四项、count 2且 tail 0/tail 1 active第五项、count 3且 tail 0/tail 1/tail 2 active第六项、count 4且 tail 0/tail 1/tail 2/tail 3 active第七项、count 5且 tail 0/tail 1/tail 2/tail 3/tail 4均 active第八项；count 6及其他 tail 状态原子拒绝。共用 OVERRIDE、crossfade 和有限 transition_time 检查，构造同一 `AnimQueuedClip` 并在 `grow_queued_tail` 成功后才写 `queued_tail[count++]`。

```c
if (L->queued_tail_count > 5u ||
    (L->queued_tail_count >= 1u &&
     !L->queued_tail[0].transition_active) ||
    (L->queued_tail_count >= 2u &&
     !L->queued_tail[1].transition_active) ||
    (L->queued_tail_count >= 3u &&
     !L->queued_tail[2].transition_active) ||
    (L->queued_tail_count >= 4u &&
     !L->queued_tail[3].transition_active) ||
    (L->queued_tail_count == 5u &&
     !L->queued_tail[4].transition_active)) return false;
```

active_count 增加：

```c
u32 eighth = (L->queued_tail_count > 5u &&
              L->queued_tail[5].transition_active) ? 1u : 0u;
return (layer_has_current(L) ? 1u : 0u) +
       (L->queued_transition_active ? 1u : 0u) +
       third + fourth + fifth + sixth + seventh + eighth;
```

重跑直接测试，激活/OOM用例转 GREEN；此时不提交只有存储的实现。

- [ ] **Step 4: 8435512012728/272283820907、独立 time 与七次出队 RED**

新增 `animation_eight_active_weights_times_and_seven_step_removal`：八个常量 clip 为4/8/12/16/20/24/28/32，speed 为1/.5/.25/.125/.0625/.03125/.015625/.0078125，trans time 全1，duration 全4。第一次 `dt=.5` 断言：

```c
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.00390625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 107890705.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 107890705.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 438356945.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 1809019825.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 7700341025.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 34805541433.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 174027707165.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight, 870138535825.0f/1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8435512012728.0f/272283820907.0f, 4e-5f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
```

第二次 `dt=.5` 输出32且只移除旧第一项：当前为 clip1/time .5/speed .5，内联为 clip2/time .25/priority 1，tail 0为 clip3/time .125/speed .125，tail 1为 clip4/time .0625/speed .0625，tail 2为 clip5/time .03125/speed .03125，tail 3为 clip6/time .015625/speed .015625，tail 4为 clip7/time .0078125/speed .0078125/loop 状态/priority 1/weight 1/trans_time 1，active_count=7、tail_count=5。第三次 `dt=0` 当前为 clip2、内联 clip3、tail 0为clip4、tail 1为clip5、tail 2为clip6、tail 3为clip7、active_count=6、tail_count=4；第四次 `dt=0` 当前为clip3、内联clip4、tail 0为clip5、tail 1为clip6、tail 2为clip7、active_count=5、tail_count=3；第五次 `dt=0` 当前为clip4、内联clip5、tail 0为clip6、tail 1为clip7、active_count=4、tail_count=2；第六次 `dt=0` 当前为clip5、内联clip6、tail 0为clip7、active_count=3、tail_count=1；第七次 `dt=0` 当前为clip6、内联clip7、active_count=2、tail_count=0；第八次 `dt=0` 当前为clip7/time .0078125、active_count=1。最后 `dt=.5` 当前 time=.01171875。旧首项完成帧仍先推进第八项 time/event并采样，不得用 `transition_weight==0` 冻结第八项。

直接运行，预期 weights、第八项 time、输出或提升状态 RED。手算8435512012728/272283820907和后续time不得随生产结果修改。

- [ ] **Step 5: 八项 priority/weight、time/event、TRS与提升实现**

`update_active_weights` 保留现有二至七项分支，仅在最前面增加有效第八项分支：分别 advance p1/p2/p3/p4/p5/p6/p7，按全局约束公式计算 r0..r7，再计算 s0..s7及 `sum=s0+s1+s2+s3+s4+s5+s6+s7`，写回八个 weight 后立即 return。无有效第八项必须落到原七项代码且不得提前 advance，避免重复推进 priority或重排旧表达式。

八项专用 helper 使用 double 中间精度，旧 `transition_shape` 及二至七项调用点不改：

```c
static double transition_shape_f64(double w) {
    double clamped = w;
    if (clamped < 0.0) clamped = 0.0;
    else if (clamped > 1.0) clamped = 1.0;
    double x = clamped - 0.5;
    return x / (0.5 + 2.0 * x * x) + 0.5;
}
```

八项分支的 r/s/sum全部声明为 double，p1..p7仍由既有 f32 priority推进后参与double运算，最终赋值给既有f32 weight字段：

```c
if (L->queued_tail_count > 5u &&
    L->queued_tail[0].transition_active &&
    L->queued_tail[1].transition_active &&
    L->queued_tail[2].transition_active &&
    L->queued_tail[3].transition_active &&
    L->queued_tail[4].transition_active &&
    L->queued_tail[5].transition_active) {
    AnimQueuedClip *third = &L->queued_tail[0];
    AnimQueuedClip *fourth = &L->queued_tail[1];
    AnimQueuedClip *fifth = &L->queued_tail[2];
    AnimQueuedClip *sixth = &L->queued_tail[3];
    AnimQueuedClip *seventh = &L->queued_tail[4];
    AnimQueuedClip *eighth = &L->queued_tail[5];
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
    f32 p7 = advance_transition_priority(&eighth->transition_priority,
                                         eighth->transition_time, dt);
    double r0 = (1.0-p1)*(1.0-p2)*(1.0-p3)*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
    double r1 = p1*(1.0-p2)*(1.0-p3)*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
    double r2 = p2*(1.0-p3)*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
    double r3 = p3*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
    double r4 = p4*(1.0-p5)*(1.0-p6)*(1.0-p7);
    double r5 = p5*(1.0-p6)*(1.0-p7);
    double r6 = p6*(1.0-p7);
    double r7 = p7;
    double s0 = transition_shape_f64(r0), s1 = transition_shape_f64(r1);
    double s2 = transition_shape_f64(r2), s3 = transition_shape_f64(r3);
    double s4 = transition_shape_f64(r4), s5 = transition_shape_f64(r5);
    double s6 = transition_shape_f64(r6), s7 = transition_shape_f64(r7);
    double sum = s0+s1+s2+s3+s4+s5+s6+s7;
    L->transition_weight = s0/sum;
    L->queued_transition_weight = s1/sum;
    third->transition_weight = s2/sum;
    fourth->transition_weight = s3/sum;
    fifth->transition_weight = s4/sum;
    sixth->transition_weight = s5/sum;
    seventh->transition_weight = s6/sum;
    eighth->transition_weight = s7/sum;
    return;
}
```

正常求值新增 `eight_active = seven_active && tail_count>5 && tail[5].transition_active`，保存 eighth clip/duration/previous time，与第七项一样无条件推进并触发事件，包括旧首项weight归零的完成帧。no-pose 活动路径同样推进第八项 time/event，旧当前 time 继续冻结。

第八项采样使用独立数组并始终从 `state->local_*` seed：

```c
AnimQueuedClip *eighth = &L->queued_tail[5];
Vec3 eighth_pos[ANIM_BLEND_MAX_BONES];
Quat eighth_rot[ANIM_BLEND_MAX_BONES];
Vec3 eighth_scl[ANIM_BLEND_MAX_BONES];
memcpy(eighth_pos, state->local_positions, bc * sizeof(Vec3));
memcpy(eighth_rot, state->local_rotations, bc * sizeof(Quat));
memcpy(eighth_scl, state->local_scales, bc * sizeof(Vec3));
if (eighth_clip) {
    clip_sample(eighth_clip, eighth->time, eighth_pos, eighth_rot,
                eighth_scl, state->bone_count);
}
for (u32 b = 0; b < state->bone_count; ++b) {
    sample_pos[b] = vec3_add(
        sample_pos[b], vec3_scale(eighth_pos[b], eighth->transition_weight));
    sample_rot[b] = blend_rotation_weighted(
        sample_rot[b], eighth_rot[b],
        L->transition_weight + L->queued_transition_weight +
            L->queued_tail[0].transition_weight +
            L->queued_tail[1].transition_weight +
            L->queued_tail[2].transition_weight +
            L->queued_tail[3].transition_weight +
            L->queued_tail[4].transition_weight,
        eighth->transition_weight);
    sample_scl[b] = vec3_add(
        sample_scl[b], vec3_scale(eighth_scl[b], eighth->transition_weight));
}
```

该块只在 eight_active 时执行，第八项 clip 为 NULL 也执行累计。第二至第七项 seed 和采样顺序不变。

`promote_queued` 的现有七项分支扩展为：局部复制 tail 0第三项、tail 1第四项、tail 2第五项、tail 3第六项、tail 4第七项和有效 tail 5第八项，保存旧第二项 time/active/blend，clear/play/restore 后把第三项写入内联；原第四至第七项写回 tail 0/tail 1/tail 2/tail 3，若第八项有效则再把完整第八项写回 tail 4并设 count=5，否则维持七项原 count。不得 free tail 或再次 promote。

```c
AnimQueuedClip eighth = {0};
bool eight_active = L->queued_tail_count > 5u &&
                    L->queued_tail[5].transition_active;
if (eight_active) eighth = L->queued_tail[5];
/* 保留现有第三至第七项局部复制及clear/play/restore。 */
if (seven_active) {
    L->queued_tail[3] = seventh;
    L->queued_tail_count = 4u;
}
if (eight_active) {
    L->queued_tail[4] = eighth;
    L->queued_tail_count = 5u;
}
```

`transition_done` 仍只由当前 `transition_weight==0` 或旧 active 非 loop 到尾组成，不得附加 `queued_transition_priority==1`。raw0精确为0时本帧必须出队；`.25^7` 由double shaping得到非零weight时不得出队，不能用priority guard掩盖f32消减。

- [ ] **Step 6: 前七项先完成、第八项TRS/event、zero-weight和预淡出**

新增 `animation_eight_active_first_seven_complete_before_eighth`：第二至第七项 trans1、第八项 trans4，`dt=1` 后 p1=p2=p3=p4=p5=p6=1/p7=.25，weights 0/0/0/0/0/0/.9/.1、输出 **28.4**。本帧当前成为 clip1，内联为 clip2/priority 1，tail 0为clip3/priority 1，tail 1为clip4/priority 1，tail 2为clip5/priority 1，tail 3为clip6/priority 1，tail 4为clip7/priority .25/weight .1/trans4，active_count=7。下一次 `dt=.25` 只再移除旧第二项，active_count=6；再用五个 `dt=0` 依次留下五项、四项、三项、两项和仅第八项。

新增 `animation_eight_active_time_varying_trs_and_events`：

- 当前至第七项为常量4/8/12/16/20/24/28、identity、scale1；第八项平移28→32、scale1→3、rotation identity→180°Z，事件 `eighth_mid@0.25`，trans time 全1，dt=.5。
- 第八项 time=.5 样本为30/scale2/90°Z；断言位置 **2285840784233/77795377402**、scale **1959273819453/1089135283628**、rotation z/w **0.59354285/0.80480239**，事件一次且 active_count=8。第八项另加 `eighth_complete_mid@0.75`；继续第二次 `dt=.5`，priority全部到1后仍须先把第八项推进到time 1并完成当帧采样，输出32、scale3、180°Z且第二次事件名称为 `eighth_complete_mid`，随后只提升为active_count=7、tail_count=5，tail 4第八项time为1。
- 另建八项 loop 场景，第八项事件 `eighth_loop_end@1.0`；依次 `dt=1,-.25,-1`，断言第八项 time `0,.75,.75`、事件三次、active_count始终8。

新增 `animation_eight_active_zero_weight_and_prefadeout`：

- 正常八项将 layer weight 设0，第八项speed为 `.0078125`，`dt=.5` 后断言八个 time/priority 继续、weight仍0、active_count=8，第八项time为 `.00390625`；下一次 `.5` 仍须推进第八项time/event，tail 4第八项time为 `.0078125`，且只提升一次，再用六个 `dt=0` 验证8→7→6→5→4→3→2→1。zero-weight完成帧也必须断言推进，不能只检查clip/active_count。
- 非基础层先以0.25秒 fade-out 再建立八项，后续七项 trans time 全1。连续四次 `dt=.25` 后 blend 到零且七个 priority 到1；旧 time 从第二次求值起冻结，后续项 time/priority继续，`eighth_fade_mid@0.4` 在第二次求值触发一次。第四次求值只提升为七项，再用六个 `dt=0` 验证逐次留下六项、五项、四项、三项、两项和一项；inactive/blend0始终保留，普通 FIFO no-pose 旧用例不变。
- 在 `.25^7` 数值场景中，第三次求值 shaped 必须大于0，active_count保持8且旧time冻结，不得以priority guard掩盖f32消减。另建 p1=.25、p2=1、其余priority=.25的真实raw0=0场景：正常可见路径本帧只提升为active_count=7、clip1、tail_count=5；no-pose路径同样只提升为active_count=7且inactive/blend0保留。若实现额外要求p1==1，两个场景必须RED。

先运行这些用例取得实际 RED，再补齐正常/no-pose推进、采样和提升；不改手算值。若某场景在首次运行已 GREEN，记录历史限制并由Task 2定向变异证明覆盖，不伪造RED。

- [ ] **Step 7: 缺失 clip 与 locomotion 清理**

新增 `animation_eight_active_missing_earlier_still_samples_eighth`，八个位置基准为4/8/12/16/20/24/28/32，分别把第二至第七项 clip 设为99缺失，dt=.5：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8435296231318.0f/272283820907.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8434196941893.0f/272283820907.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8428275933428.0f/272283820907.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8397010307603.0f/272283820907.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8226678764130.0f/272283820907.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7217318062573.0f/272283820907.0f, 4e-5f);
```

以上依次对应第二至第七项缺失且各自seed 0。六个子场景都为第八项加入 `eighth_missing_mid@0.25`，建立队列前重置事件计数并设置 `two_active_event_cb`；求值后分别断言第八项 time=.5、active_count=8、事件计数1和名称匹配。

新增 `animation_eight_active_missing_eighth_uses_seeded_pose`：layer 0 播放位置2、90°Z、scale2；layer 2 当前4、第二8、第三12、第四16、第五20、第六24、第七28均 identity/scale1，第八项99缺失。`dt=.5` 后断言：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 545563712583.0f/77795377402.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 1959273819453.0f/1089135283628.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59354285f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80480239f, 2e-4f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 8u);
```

locomotion 既有 `loco_apply_clears_active_transitions` 在两个层都建立第八项并先断言 active_count=8；apply 后每行断言 count/active=1、tail count=0、内联活动字段清零、当前 transition_weight=1，旧2.625姿态不变。现有 `queued_tail_count=0` 清理若已满足，不改生产 locomotion。

- [ ] **Step 8: 完整 focused、独立Task 1审查与提交**

把七个新用例加入 `TEST_MAIN_BEGIN`，按缺失第八项、缺失先前项、weights/removal、first-seven-complete、TRS/events、zero/prefade、OOM/ninth 的顺序运行。

```bash
cmake --build build-animation-eight-active -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-eight-active/test_animation
./build-animation-eight-active/test_anim_locomotion
./build-animation-eight-active/test_anim_aim
git diff --check
```

若新增七项且无其他变化，预期 focused **5/5**、animation **138/138**、locomotion **10/10**、AIM **5/5**，CTest注册704；最终只记录实际输出。独立 Task 1 审查重点为真实八项 weight/TRS/event、所有缺失 clip seed、capacity 8复用、强制capacity 5 OOM深快照、七次出队、第八项元数据、完成帧、预淡出、普通FIFO和旧二至七项兼容。Critical/Important 先补 RED 再修复并范围化复审。

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c \
  engine/tests/test_anim_locomotion.c
git commit -m "feat: add eight active animation transition"
git rev-parse HEAD
```

若审查确实修改 `anim_locomotion.c` 或其他生产文件，将其一并审查和提交，不预先假设需要修改。

### Task 2: 十七类变异、当前文档与第95行台账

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
- Produces: 第 **95** 个 delivered“Cry兼容八项活动override transition”；14 open、32 kept和9个合同文档不变，完整parity仍开放。

- [ ] **Step 1: 十七类变异分别 RED 并精确恢复**

每次只改一处，构建并运行 animation/locomotion；记录实际 PASS/FAIL及目标断言，随后精确恢复原表达式并确认临时 diff 为0：

1. 先前项不乘 `1-p7`：8435512012728/272283820907和28.4断言 RED。
2. 八项不归一化：weight/output断言 RED。
3. 第八项 time 不推进：独立 time/TRS断言 RED。
4. 漏第八项事件：eighth_mid/wrap及缺失先前项事件计数 RED。
5. 一帧连续移除两项：全部 priority 到1后的 active_count=7断言 RED。
6. 提升丢第八项 priority/time：tail 4 priority/time及后续time断言 RED。
7. 第九项覆盖 tail：完整 state及六项深尾快照 RED。
8. 第八项 OOM 预提交 pointer/capacity/count：完整 state及五项深尾快照 RED。
9. no-pose 第八项停止或复活：预淡出 time/priority/active/blend断言 RED。
10. active_count 漏 tail 5：第八项 active_count=8断言 RED。
11. 第八项 clip 缺失时跳过 seed/weight：545563712583/77795377402、1959273819453/1089135283628和 nlerp断言 RED。
12. 以第二至第七项 clip 全部有效作为第八项求值前置：六个缺失场景分别检查目标output、time和event，确保相关断言实际执行并RED。
13. 旧首项完成帧以 `transition_weight==0` 冻结第八项 time/event：visible输出32/scale3/180°Z和 `eighth_complete_mid`、zero-weight tail 4 time `.0078125`分别取得RED，不能用首次time断言短路替代。
14. active_count 仅凭 `queued_tail_count>5` 而不检查 `transition_active` 就计入第八项：普通FIFO八项场景的 active_count=1断言 RED，同时确认第八项激活场景仍需要正确guard。
15. capacity 8足够时仍无条件 realloc：下一次realloc故障注入下普通第八项必须仍成功且 pointer/capacity不变；若生产改为无条件grow，该断言必须RED。
16. 八项 shaping 改用 f32 中间精度：`.25^7` 场景正常和no-pose的 shaped>0、active_count=8及旧time冻结断言RED，恢复double后才允许出队条件生效。
17. 八项 weight-zero 出队额外要求 `queued_transition_priority==1`：p1=.25、p2=1使 raw0 精确为0时，正常可见和no-pose的 active_count=7/clip1/tail_count=5断言RED；不得用此guard掩盖 `.25^7` 数值问题。

```bash
cmake --build build-animation-eight-active -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

无条件改变 realloc 行为若会破坏旧 FIFO 不变量，不计有效行为证据；OOM 变异只放在第八项扩容提交路径。若早期断言短路导致目标断言未执行，增加定向探针，不以同一测试任意失败替代目标行为证据。逐轮日志保留到独立审查完成，无效探针结果不计证据。全部恢复后复跑 focused **5/5**及实际直接计数，并核对生产和 Task 1测试 diff 为0。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  --grep='^feat: add eight active animation transition$' | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容八项活动override transition'),\n" "$TASK1_SHA8"
```

把 tuple 加入七项活动行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，94个文档 delivered 对95个合同要求。若 finding 多于一个，先修正本切片文档/台账操作，不忽略既有问题。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容八项活动override transition | `%s` | `engine/src/animation/animation.c` | `u32 eighth = (L->queued_tail_count > 5u &&` | `test_animation` |\n' "$TASK1_SHA8"
```

用 `git log --reverse -S'u32 eighth = (L->queued_tail_count > 5u &&' -- engine/src/animation/animation.c` 验证 anchor 首次由Task 1生产提交引入，不能使用历史七项 anchor或修改验证器。

插入七项活动行后。当前文档记录第八项 tail 5、capacity 8直接复用及故障注入证明、强制capacity 5 OOM深快照、八项 raw/shaping/归一化、仅八项使用double中间精度且二至七项不变、`.25^7` shaped>0与raw0精确为0仍出队、8435512012728/272283820907和28.4、独立 TRS/event、逐帧单项出队、第四至第八项左移及元数据、所有缺失 clip seed、完成帧、zero-weight/no-pose、普通FIFO active_count和旧兼容。`cryengine_parity.md` 新增 `CRY-ANIM-EIGHT-ACTIVE-TRANSITION-001`，只写 source-derived + unit/CTest，不写动态参考差分。

开放边界保留 additive、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after和完整 parity，不把八项活动上限写成完整CryAnimation/CryENGINE parity。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **95 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **95 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record eight active animation transition"
```

独立 Task 2 审查确认十七类变异及目标断言、逐轮日志、当前事实、日期历史和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-30-animation-eight-active-transition-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、十七类变异证据和95-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a8active-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8active-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a8active-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-a8active-asan/test_animation
./build-a8active-asan/test_anim_locomotion
./build-a8active-asan/test_anim_aim

cmake -S engine -B build-a8active-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8active-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-a8active-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期 ASan/UBSan/显式LSan **5/5**、TSan **3/3**，无诊断且不关闭 LSan；记录实际 Clang 版本、直接计数和耗时。

- [ ] **Step 2: 全量、704项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-eight-active -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a8active-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8active-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a8active-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **704**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录，修复前或中断的 run 不计最终验收。

- [ ] **Step 3: whole-branch 审查**

检查真实八项 weight/TRS/event、第二至第八项缺失 seed、capacity 8复用、强制capacity 5 OOM深快照、旧到尾、逐帧单项出队、提升元数据、zero-weight/no-pose、预淡出、第九项拒绝、完成帧、普通FIFO、locomotion、公开布局、95-row台账和开放边界。额外检查八项double shaping的二至七项隔离、`.25^7` shaped>0不出队、raw0精确为0时正常/no-pose仍出队，以及不得存在priority==1附加条件。Critical/Important 逐项 TDD 修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record eight active transition validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a8active-archive-src build-a8active-archive build-a8active-clean-src
mkdir build-a8active-archive-src
git archive HEAD | tar -x -C build-a8active-archive-src
test ! -e build-a8active-archive-src/.git
cmake -S build-a8active-archive-src/engine -B build-a8active-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8active-archive -j2 --target core_app
ctest --test-dir build-a8active-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-eight-active-transition \
  "$PWD" build-a8active-clean-src
test "$(git -C build-a8active-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-a8active-clean-src/engine -B build-a8active-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8active-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a8active-clean-src/r \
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
git merge --ff-only animation-eight-active-transition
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

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、独立审查并普通推送。以 `docs: record eight active transition remote receipts` 提交后，七项合同必须 **7/7 PASS**；主工作树fast-forward并独立复验七项合同，再普通推送并核对 `ls-remote`。不循环等待或追加收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-eight-active-transition
git worktree prune
git branch -d animation-eight-active-transition
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。八项活动窗口完成不等于完整 parity；additive 活动混合、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryAnimation/CryENGINE parity 保持开放，长期 goal 不 complete。
