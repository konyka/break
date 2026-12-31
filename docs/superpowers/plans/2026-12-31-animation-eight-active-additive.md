# Animation 八项活动 Additive Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在同一 additive 层交付最多八项同时活动的 transition，第八项复用 `queued_tail[5]`、additive-neutral seed 和独立 time/event/TRS，第九项继续原子拒绝，既有 override 二至八项、两至七项 additive 和普通 FIFO 不变。

**Architecture:** 只放开 tail_count≤5 的 additive 第八项激活，复用现有八项 priority/shaping、时间事件、尾项元数据和每次求值最多一次的 8→7→6→5→4→3→2→1 提升。所有 additive 项从位置0、identity旋转、scale1的 neutral pose 采样，先形成归一化 delta，再经过既有 layer weight、additive_weight、layer_blend 和 multilayer gate。

**Tech Stack:** C11、现有 AnimationLayer/AnimBlendState、CTest/CMake、现有 C test harness、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-31-animation-eight-active-additive-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 隔离树为 `.worktrees/animation-eight-active-additive` 和同名分支，功能基线 `e2a96218912bf8ffbeb015712c8ff32f6237985d`；保留 sibling，不 reset/rebase 已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，additive 只接受第八项且写入 `queued_tail[5]`；第九项原子拒绝且不分配新 tail。override 二至八项激活、求值和字段清理完全不变。
- 所有 additive 项从 additive-neutral pose seed：位置0、identity旋转、scale1；不得从 `state->local_*` seed。override 仍使用 state-local seed。
- 八项 raw 为 `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7), p3(1-p4)(1-p5)(1-p6)(1-p7), p4(1-p5)(1-p6)(1-p7), p5(1-p6)(1-p7), p6(1-p7), p7`，分别 shaping/归一化并写回f32，继续使用既有八项 double shaping 路径，不改成低阶f32分支或重排旧表达式。
- p1=p2=p3=p4=p5=p6=p7=.5 时 weights 为107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628。
- 八项独立 time/speed/loop/event/TRS；任一 clip 缺失仍从 neutral seed 并按 weight 累计。缺失项不虚构 clip event，但 time 仍推进。
- `priority/weight/trans_time` 保存恢复只限 ADDITIVE；共用 `promote_queued` 的 OVERRIDE 路径保持 `clear_queued` 清零行为。每次 evaluate 每层最多提升一次，完成帧先推进 time/event并采样再提升。
- 主手算第三项 duration=`.0625`、speed=`.125`、非loop；第四项 duration=`.03125`、speed=`.0625`、非loop；第五项 duration=`.015625`、speed=`.03125`、非loop；第六项 duration=`.0078125`、speed=`.015625`、非loop；第七项 duration=`.00390625`、speed=`.0078125`、非loop；第八项 duration=`.001953125`、speed=`.00390625`、非loop。最终成为当前项后保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。
- additive_weight/layer_blend 在 delta 混合后相乘，再经 multilayer gate；zero-weight/no-pose 继续推进且不复活。
- 不改公开 API、结构布局、资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 新用例只加入现有 test_animation，CTest 注册704不变；新增七个 animation 用例，实际总数以运行输出为准。事件捕获容量为8，主场景六个事件均有独立名称和顺序。
- 手算严格使用规格值：主输出157029654930259/8713082269024、2381161824089/272283820907，缺失第八项70015801347759/8713082269024、3433677545581/1089135283628，层权重209308148544403/17426164538048、2925729465903/544567641814；公开旋转0.0430188721/0.9990742598，最终37/2、9及0.0326840182/0.9994657348。不得混用门控前delta或角度线性slerp。
- realloc计数局部变量使用钩子真实返回类型 `usize`，禁止隐式缩窄到u32。
- 变异必须取得行为敏感的目标RED；天然不敏感字段记录PASS不变量，不得用无效setup、危险探针或任意失败代替。
- 变异验证器必须显式声明十三类和每轮唯一名称，按实际集合计算类数和轮数；缺失、重复或未知round均失败，排除探针使用独立名称清单。每轮还要求精确CTest状态8、manifest对应的animation计数、locomotion/AIM PASS、精确两文件hash集合、非空且类型正确的RED/PASS目标列表、原始退出状态与status.json一致以及PASS-control恢复/hash一致性，并有负向自测。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须先补 RED 再修复并范围化复审。
- 执行方式采用当前会话 `superpowers:subagent-driven-development`，fresh implementer 与独立 reviewer 分责；审查报告不冒充自测证据。

---

### Task 1: 第八项 additive 激活、neutral-seed delta 与 8→7→6→5→4→3→2→1 提升

**Files:**
- Modify: `engine/src/animation/animation.c:266-320,749-963,1000-1485`
- Modify: `engine/tests/test_animation.c`
- Modify only if review finds a cleanup defect: `engine/src/animation/anim_locomotion.c`

**Interfaces:**
- Consumes: `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)`、八项 priority/shaping、共享时间/事件 helper、`grow_queued_tail`、`promote_queued` 和 additive 输出组合。
- Produces: additive active_count=8、tail 5完整元数据、独立 time/event/TRS、缺失 clip neutral seed、8→7→6→5→4→3→2→1逐帧提升；公开签名和结构布局不变。

- [ ] **Step 1: 核对隔离树与既有基线证据，不重复基线测试**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
git merge-base --is-ancestor e2a96218912bf8ffbeb015712c8ff32f6237985d HEAD
for f in baseline-configure.log baseline-build.log baseline-focused.log \
         baseline-animation.log baseline-locomotion.log baseline-aim.log \
         baseline-register.log; do
  test -s "build-animation-eight-active-additive/$f"
done
```

既有实际基线为 focused **5/5（0.04秒）**、animation **180/180**、locomotion **10/10**、AIM **5/5**、CTest注册704。使用原始日志，不重新配置或重跑；文件缺失或内容不符时先报告差异。

- [ ] **Step 2: 第八项激活、capacity复用、OOM、第九项及 FIFO 拒绝 RED**

新增 `animation_eight_active_additive_activation_oom_and_ninth_reject`。将旧 `animation_seven_active_additive_activation_oom_and_eighth_reject` 改名为 `animation_seven_active_additive_oom_and_mode_guard`，删除已被本切片取代的第八项 additive 拒绝断言，保留第七项激活、capacity/OOM、FIFO冲突和override第八项成功断言，并同步修改 `RUN_TEST` 名称；新测试独立承担第八项激活和第九项拒绝，内部用例总数不因改名改变。

新测试先建立当前clip0、第二项clip1、第三项clip2、第四项clip3、第五项clip4、第六项clip5、第七项clip6的 additive 层，断言 tail_count=5、capacity=8：

```c
anim_queue_test_reset();
AnimQueuedClip *old_tail = st.layers[1].queued_tail;
u32 old_capacity = st.layers[1].queued_tail_capacity;
ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.00390625f, false, 1.0f));
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
ASSERT_TRUE(st.layers[1].queued_tail[5].transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_time, 1.0f, 0.0f);
```

用六份 `AnimQueuedClip` 深快照和完整state快照验证第九项additive及 `anim_layer_queue_clip` 均原子拒绝，且 `anim_queue_test_realloc_calls()==0`。另建独立 additive 状态，在第七项后强制 `queued_tail_capacity=queued_tail_count`，保存完整state、pointer/capacity/count和五份tail深字节，`anim_queue_test_fail_next_realloc()` 后第八项必须失败且所有快照不变；reset后重试成功并恢复为active_count=8、tail_count=6和capacity10（既有5→10增长策略）。所有realloc计数局部变量声明为 `usize`。

另建 override 状态，依次接受第二至第八项，确认active_count=8、tail_count=6；随后对第九项保存完整state和tail深快照并断言继续原子拒绝。先运行直接 `test_animation`，旧实现应在第八项additive处 RED；override和既有七项测试不得被改成迎合实现。早期断言短路时用不中断探针验证未到达子场景。

- [ ] **Step 3: 最小 additive 第八项激活与模式守卫**

在 `anim_layer_queue_transition` 中只调整 additive 上限和例外：

```c
if (L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count > 5u) return false;
```

```c
if (L->mode != ANIM_BLEND_OVERRIDE &&
    !(L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count <= 5u))
    return false;
```

保留原 tail 完整性、crossfade、item初始化、`grow_queued_tail` 和提交顺序。第八项在tail_count=5时接受，第九项在tail_count=6时于分配前拒绝；override路径不变。

```bash
cmake --build build-animation-eight-active-additive -j2 --target test_animation
./build-animation-eight-active-additive/test_animation
```

预期新激活/OOM/第九项用例转GREEN，旧七项回归除迁移的第八项拒绝外保持。

- [ ] **Step 4: 157029654930259/8713082269024、2381161824089/272283820907、独立 time/TRS/event 与 8→7→6→5→4→3→2→1 RED**

新增 `init_eight_active_additive_trs_clips`：先调用 `init_seven_active_additive_trs_clips`，再显式创建clip8，避免重复追加既有通道。clip8 duration=.001953125、常量位置50、scale15、15°Z；rotation两帧均为 `{0,0,0.1305261922f,0.9914448614f}`，scale两帧均为 `{15,15,15,0}`。事件捕获容量保持8，主场景六个事件均有独立名称和顺序。

新增 `animation_eight_active_additive_weights_time_trs_events_and_promote`：基层clip0、当前clip1、第二项clip2 speed=.5 loop=true、第三项clip3 speed=.125 loop=false、第四项clip4 speed=.0625 loop=false、第五项clip5 speed=.03125 loop=false、第六项clip6 speed=.015625 loop=false、第七项clip7 speed=.0078125 loop=false、第八项clip8 speed=.00390625 loop=false；第二至第八项trans time均1。clip3加 `.05` 的 `additive_third_mid`，clip4加 `.02` 的 `additive_fourth_mid`，clip5加 `.01` 的 `additive_fifth_mid`，clip6加 `.005` 的 `additive_sixth_mid`，clip7加 `.002` 的 `additive_seventh_mid`，clip8加 `.001` 的 `additive_eighth_mid`，additive_weight=.25、layer_blend=1。

第一次 `dt=.5` 后断言：

```c
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.001953125f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 107890705.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 107890705.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 438356945.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 1809019825.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 7700341025.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 34805541433.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 174027707165.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight, 870138535825.0f / 1089135283628.0f, 3e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 157029654930259.0f / 8713082269024.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2381161824089.0f / 272283820907.0f, 4e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0430188721f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9990742598f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
ASSERT_EQ(g_two_active_event_count, 6u);
ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
ASSERT_STR_EQ(g_two_active_events[5], "additive_eighth_mid");
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
```

独立nlerp推导：八项delta raw z/w为0.1710047677/0.9817714957，归一化delta为0.1715962585/0.9851673584；公开输出再经 `quat_nlerp(QUAT_IDENTITY, delta, .25)` 得到上述断言。先运行并记录第八项拒绝或错误seed导致的实际RED，不得修改手算值。

第二次 `dt=.5` 后只8→7：当前clip2 time=.5，内联queued为clip3 time=.0625，tail 0为clip4 time=.03125，tail 1为clip5 time=.015625，tail 2为clip6 time=.0078125，tail 3为clip7 time=.00390625，tail 4为clip8 time=.001953125，tail_count=5，active_count=7。第一次 `dt=0` 只7→6：当前clip3，内联queued为clip4，tail 0为clip5，tail 1为clip6，tail 2为clip7，tail 3为clip8，tail_count=4，active_count=6。第二次 `dt=0` 只6→5：当前clip4，内联queued为clip5，tail 0为clip6，tail 1为clip7，tail 2为clip8，tail_count=3，active_count=5。第三次 `dt=0` 只5→4：当前clip5，内联queued为clip6，tail 0为clip7，tail 1为clip8，tail_count=2，active_count=4。第四次 `dt=0` 只4→3：当前clip6，内联queued为clip7，tail 0为clip8，tail_count=1，active_count=3。第五次 `dt=0` 只3→2：当前clip7，内联queued为clip8，tail_count=0，active_count=2。第六次 `dt=0` 只2→1：当前clip8，保留time=.001953125、speed=.00390625、loop=false及ADDITIVE priority/weight/trans_time=1，active_count=1。再 `dt=0` 不复活旧项，断言：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 37.0f / 2.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0326840182f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9994657348f, 2e-4f);
ASSERT_EQ(g_two_active_event_count, 6u);
```

- [ ] **Step 5: 第八项 additive-neutral seed 与既有八项 delta**

只分离第八项seed，override三条 `memcpy` 原样保留：

```c
if (L->mode == ANIM_BLEND_ADDITIVE) {
    fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);
} else {
    memcpy(eighth_pos, state->local_positions, bc * sizeof(Vec3));
    memcpy(eighth_rot, state->local_rotations, bc * sizeof(Quat));
    memcpy(eighth_scl, state->local_scales, bc * sizeof(Vec3));
}
if (eighth_clip) {
    clip_sample(eighth_clip, eighth->time, eighth_pos, eighth_rot,
                eighth_scl, state->bone_count);
}
```

保留 additive 求值入口和既有八项weight、顺序nlerp、时间事件、promote及层输出组合。完成delta后才应用 layer weight、additive_weight、layer_blend 和 multilayer gate；不改override第八项seed或八项double shaping。

重跑直接测试，主手算、非identity bone1、激活和旧回归转GREEN；首次即GREEN的子断言如实记录，由Task 2变异补证。

- [ ] **Step 6: 缺失clip、zero/no-pose、loop、层权重和零/负时间**

新增 `animation_eight_active_additive_missing_clips_use_neutral_seed`，分别令第八项、第七项、第六项、第五项、第四项、第三项、第二项、当前项为99，其余与主手算一致：

```c
/* eighth=99 */ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 70015801347759.0f/8713082269024.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3433677545581.0f/1089135283628.0f, 2e-5f);
/* seventh=99*/ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 71118649910617.0f/4356541134512.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 605748646669.0f/77795377402.0f, 2e-5f);
/* sixth=99  */ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 154593267029949.0f/8713082269024.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9350619589191.0f/1089135283628.0f, 2e-5f);
/* fifth=99  */ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 39151534043471.0f/2178270567256.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 339065926152.0f/38897688701.0f, 2e-5f);
/* fourth=99 */ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 22422470591037.0f/1244726038432.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9519220236881.0f/1089135283628.0f, 2e-5f);
/* third=99  */ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 11215621143331.0f/622363019216.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 680269327319.0f/77795377402.0f, 2e-5f);
/* second=99 */ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 157028360241799.0f/8713082269024.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9524539405651.0f/1089135283628.0f, 2e-5f);
/* current=99*/ ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 157029223367439.0f/8713082269024.0f, 2e-5f);
                ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2381161824089.0f/272283820907.0f, 2e-5f);
```

八种场景均断言第八项time=.001953125、active_count=8；当前、第二、第三、第四、第五、第六或第七项缺失时第八项mid一次，第八项缺失时明确断言第八项event为0且不虚构回调。早期断言短路时独立运行各子场景。

新增 `animation_eight_active_additive_zero_weight_and_prefadeout`：

- layer weight=0时第一次 `.5` 后八项time=.5/.25/.0625/.03125/.015625/.0078125/.00390625/.001953125、p1=p2=p3=p4=p5=p6=p7=.5、第三至第八项mid各一次、active_count=8，输出仅基层6/2；第二次 `.5` 只8→7，随后独立 `dt=0` 逐次7→6、6→5、5→4、4→3、3→2、2→1且不复活，最终37/2与scale9。
- 非基础additive层使用duration4的八项，先fade-out `.25`再建立第二至第八项。旧time最终冻结.25，第二至第八项time/priority继续，inactive/layer_blend0保持；每次求值最多提升一项并保留淡出状态，最终不复活。

新增 `animation_eight_active_additive_loop_wrap_and_full_cycle_events`：第八项duration1、speed1、loop=true、trans time=4，事件 `additive_eighth_loop_end@1.0`；依次 `dt=1,-.25,-1`，第八项time为`0,.75,.75`，事件三次，active_count始终8。

新增 `animation_eight_active_additive_weight_layer_blend_and_multilayer`：主场景令additive_weight=.5、fade-in使layer_blend=.25，总有效weight=.125：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 209308148544403.0f/17426164538048.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2925729465903.0f/544567641814.0f, 2e-5f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
```

层0禁用multilayer后 `dt=0`，additive输出消失，基层bone0/bone1的位置、scale和rotation保持，active_count仍8。

新增 `animation_eight_active_additive_zero_duration_and_reverse_dt`：

- 第二至第八项trans time均-1，speed分别-.5/-.125/-.0625/-.03125/-.015625/-.0078125/-.00390625，当前speed-1，`dt=-.5` 得到p1=p2=p3=p4=p5=p6=p7=.5、time=.25/.0625/.03125/.015625/.0078125/.00390625/.001953125、位置157029654930259/8713082269024、scale2381161824089/272283820907，active_count=8。
- 七个trans time均0，`dt=-.5` 后使用0.0001下限且只8→7；当前项time/transition_weight、内联queued和各tail的time/transition_priority/transition_weight/transition_time及层权重均 `isfinite`，不新增当前priority/trans_time字段。六次独立 `dt=0` 降至1，最终37/2与scale9，无NaN/Inf。

先运行取得实际RED；首次即GREEN的场景记录历史限制，由Task 2定向变异补证。

- [ ] **Step 7: focused、独立 Task 1 审查与提交**

七个新用例按missing、weights/promote、zero/prefade、loop、layer weight/multilayer、zero/reverse、activation/OOM/ninth顺序加入 `TEST_MAIN_BEGIN`，保留改名后的七项激活回归。

```bash
cmake --build build-animation-eight-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-eight-active-additive/test_animation
./build-animation-eight-active-additive/test_anim_locomotion
./build-animation-eight-active-additive/test_anim_aim
ctest --test-dir build-animation-eight-active-additive -N
git diff --check
```

若新增七项且无其他变化，预期focused **5/5**、animation **187/187**、locomotion **10/10**、AIM **5/5**、CTest注册704；只记录实际输出。独立审查重点为激活上限、capacity/OOM深快照、第八项neutral seed、八项weight/time/TRS/event、缺失clip、逐帧单项提升、层权重、zero/no-pose、事件容量、usize计数及override/FIFO兼容。Critical/Important先补RED再修复并范围化复审。

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c
git commit -m "feat: add eight active additive transition"
git rev-parse HEAD
```

若审查确实修改 `anim_locomotion.c` 或其他生产文件，将其一并审查和提交，不预先假设需要修改。

### Task 2: 十三类变异、当前文档与第102行台账

**Files:**
- Modify: `engine/tests/test_status_ledger.py:146-161`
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
- Produces: 第 **102** 个 delivered“Cry兼容八项活动additive transition”；14 open、32 kept和9个合同文档不变，完整CryAnimation/CryENGINE parity仍开放。

- [ ] **Step 1: 十三类变异分别RED并精确恢复**

每次只改一个概念性缺陷，构建并运行animation/locomotion/AIM，保存mutant diff、目标断言、原始输出和恢复证据：

1. 保留第八项additive激活拒绝：激活和active_count=8 RED。
2. 第八项从 `state->local_*` seed：非identity bone1的90°Z、position6、scale2 RED；同一变异必须在第八项clip缺失时独立取得neutral position/scale RED，保留missing-position敏感性要求，主场景全通道TRS和identity旋转等不敏感字段记录PASS不变量。
3. 八项不归一化或漏乘 `1-p7`：107890705/1089135283628等八项权重和157029654930259/8713082269024、2381161824089/272283820907 RED。
4. 第八项time不推进：.001953125、缺失场景和提升metadata RED。
5. 漏第八项事件：mid、loop-wrap及当前/第二/第三/第四/第五/第六/第七项缺失事件 RED。
6. 一帧连续提升两项或p1<1提前提升：中间各阶段active_count和当前clip RED；最终收敛到第八项单独活动时active_count=1、当前clip=8显式记录为PASS不变量，不要求无区分度的终态RED。
7. 提升/左移丢第八项time/speed/loop/priority/weight/trans_time：各阶段metadata RED；override清零用不中断探针保持PASS。
8. 第八项clip缺失时跳过neutral seed/weight：以transition-drop变异使3433677545581/1089135283628及第八项time RED；缺失neutral position 70015801347759/8713082269024的additive-neutral位置贡献为零，必须明确记录为PASS不变量，不得要求该变异产生position RED。missing-position敏感性由第2类的独立state-local-seed变异取得RED；弱变异的不敏感PASS单列。
9. no-pose第八项停止或复活：time/priority/active_count/inactive/blend RED。
10. 接受第九项additive：完整state、count/active_count和六份深尾字节 RED；强制capacity=count时以realloc调用和capacity补证，未移动pointer记录PASS不变量。
11. 第八项扩容OOM预提交：完整state和独立count/retry子变异 RED，未触及的pointer/capacity/count等记录PASS不变量，不要求同一变异全字段失败。
12. additive_weight/layer_blend顺序或multilayer gate错用：209308148544403/17426164538048、2925729465903/544567641814和基层保持 RED。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`：有限性、weight/time和逐帧提升 RED。

```bash
cmake --build build-animation-eight-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active-additive \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

若早期断言短路，增加定向不中断探针，不以任意失败替代目标证据。逐轮脚本、diff和日志保存在 `build-animation-eight-active-additive/task2-mutations/` 至独立审查完成；无效探针不计证据。全部恢复后复跑focused5/5及直接计数，并确认生产与Task 1正式测试diff为0。

验证器使用显式round manifest，包含class ID、唯一round名称和排除名称清单。逐项比较预期与实际round集合，派生class count=13和round count=实际manifest长度；缺失、重复、未知或不应排除的round均记finding。每轮还要求精确CTest状态8、manifest对应的animation计数、locomotion/AIM PASS、精确两文件hash集合、非空且类型正确的RED/PASS目标列表、原始退出状态与status.json一致以及PASS-control恢复/hash一致性，并为这些条件编写负向自测。不得只打印硬编码 `validated_classes=13` 或接受任意数量的有效轮次。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  --grep='^feat: add eight active additive transition$' | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容八项活动additive transition'),\n" "$TASK1_SHA8"
```

把tuple加入七项活动additive行后，运行 `python3 engine/tests/test_status_ledger.py`。预期exit 1且唯一finding为缺第102行，101个文档delivered对102个合同要求。既有两至七项additive稳定anchor保持不变。若出现其他finding，先修正本切片操作，不修改验证器。

- [ ] **Step 3: 当前文档与合同GREEN**

```bash
printf '| Cry兼容八项活动additive transition | `%s` | `engine/src/animation/animation.c` | `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` | `test_animation` |\n' "$TASK1_SHA8"
git log --reverse --format='%H %s' \
  -S'fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);' \
  -- engine/src/animation/animation.c
```

上述 `git log` 命令必须证明新anchor首次由Task 1生产提交引入。八份当前文档记录第八项、第九项原子拒绝、capacity复用和OOM、第八项neutral seed、独立time/event/TRS、107890705/1089135283628等权重、157029654930259/8713082269024、2381161824089/272283820907、37/2、9、八类缺失值、层权重209308148544403/17426164538048与2925729465903/544567641814、公开nlerp输出及8→7→6→5→4→3→2→1。记录zero/no-pose、loop/reverse-wrap、旧七项additive/override/FIFO兼容、十三类变异和round/class集合验证。`cryengine_parity.md` 新增 `CRY-ANIM-EIGHT-ACTIVE-ADDITIVE-001`，只写source-derived + unit/CTest，不写动态参考差分或完整parity。

开放边界保留复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after及其他长期缺口。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **102 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **102 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record eight active additive transition"
```

独立Task 2审查确认十三类变异、PASS不变量、恢复日志、round/class集合验证、当前事实、日期历史、anchor来源和合同范围；Critical/Important先补RED再修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-31-animation-eight-active-additive-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应TDD循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、十三类变异证据和102-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a8additive-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8additive-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a8additive-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-a8additive-asan/test_animation
./build-a8additive-asan/test_anim_locomotion
./build-a8additive-asan/test_anim_aim

cmake -S engine -B build-a8additive-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8additive-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-a8additive-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期ASan/UBSan/显式LSan **5/5**、TSan **3/3**，无诊断且不关闭LSan；记录实际Clang版本、直接计数和耗时。

- [ ] **Step 2: 全量、704项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-eight-active-additive -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active-additive \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a8additive-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8additive-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a8additive-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-eight-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **704**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际PASS/SKIP/耗时按输出记录，修复前或中断的run不计最终验收。

- [ ] **Step 3: whole-branch审查**

检查激活guard、真实additive-neutral seed、八项weight/TRS/event、八类缺失seed、模式切换、第九项拒绝、capacity/OOM、逐帧单项出队、提升元数据、zero/no-pose、层权重、multilayer、locomotion、公开布局、旧七项additive/override/FIFO、102-row台账和开放边界。Critical/Important逐项TDD修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终HEAD archive/clean**

先用 `docs: record eight active additive validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a8additive-archive-src build-a8additive-archive build-a8additive-clean-src
mkdir build-a8additive-archive-src
git archive HEAD | tar -x -C build-a8additive-archive-src
test ! -e build-a8additive-archive-src/.git
cmake -S build-a8additive-archive-src/engine -B build-a8additive-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8additive-archive -j2 --target core_app
ctest --test-dir build-a8additive-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-eight-active-additive \
  "$PWD" build-a8additive-clean-src
test "$(git -C build-a8additive-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-a8additive-clean-src/engine -B build-a8additive-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a8additive-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a8additive-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive注册0不计PASS；clean必须 **2/2 PASS**，build identity必须指向最终功能HEAD。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

远端前进则普通集成并保留他人提交，禁止强推。可fast-forward时：

```bash
git merge --ff-only animation-eight-active-additive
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

按实际run/job/step记录主CI、Windows、后续Proton、QUIC、Snowflake和平台GPU；cancelled/skipped/not triggered/pending不计PASS，WARP/Proton/lavapipe不冒充真实GPU。网络失败有界重试并保留工作树，不改做强推或静默更换传输。

- [ ] **Step 6: 收据复验与推送**

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、独立审查并普通推送。以 `docs: record eight active additive remote receipts` 提交后，七项合同必须 **7/7 PASS**；主工作树fast-forward并独立复验七项合同，再普通推送并核对 `ls-remote`。不循环等待或追加收据提交自身CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-eight-active-additive
git worktree prune
git branch -d animation-eight-active-additive
git status --short --branch
```

只删除本切片SDD和工作树，保留sibling。复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryENGINE parity保持开放，长期goal不complete。
