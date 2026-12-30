# Animation 三项活动 Additive Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在同一 additive 层交付最多三项同时活动的 transition，第三项复用 `queued_tail[0]`、additive-neutral seed 和独立 time/event/TRS，第四项继续原子拒绝，既有 override 二至八项、两项 additive 和普通 FIFO 不变。

**Architecture:** 只放开空 tail 的 additive 第三项激活，复用现有三项 priority/shaping、时间事件、尾项元数据和每次求值最多一次的 3→2→1 提升。当前、第二项和第三项均从位置0、identity旋转、scale1的 additive-neutral pose 采样，先形成归一化 delta，再经过既有 layer weight、additive_weight、layer_blend 和 multilayer gate。

**Tech Stack:** C11、现有 AnimationLayer/AnimBlendState、CTest/CMake、现有 C test harness、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-30-animation-three-active-additive-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 隔离树为 `.worktrees/animation-three-active-additive` 和同名分支，功能基线 `814094ffcaf304af739c94cd28babb426c3411b4`；保留 sibling，不 reset/rebase 已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，additive 只接受第三项且写入 `queued_tail[0]`；第四项原子拒绝且不分配新 tail。override 二至八项激活、求值和字段清理完全不变。
- 主项、第二项和第三项都从 additive-neutral pose seed：位置0、identity旋转、scale1；不得从 `state->local_*` seed，不得让 running output 被重复叠加。override 仍使用 state-local seed。
- 三项 raw 为 `(1-p1)(1-p2), p1(1-p2), p2`，分别 shaping/归一化，继续使用既有三项 f32 路径，不引入 double 或重排旧表达式。
- 三项独立 time/speed/loop/event/TRS；任一 clip 缺失仍从 neutral seed 并按 weight 累计。第三项缺失时不虚构 clip event，但 time 仍推进。
- `priority/weight/trans_time` 保存恢复只限 ADDITIVE；共用 `promote_queued` 的 OVERRIDE 路径保持 `clear_queued` 清零行为。每次 evaluate 每层最多提升一次，完成帧先推进 time/event并采样再提升。
- 主手算第三项 clip duration=`.0625`、speed=`.125`、非 loop，因此后续求值保持 time `.0625`；最终成为当前项后保留 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。
- additive_weight/layer_blend 在 delta 混合后相乘，再经 multilayer gate；zero-weight/no-pose 继续推进且不复活。
- 不改公开 API、结构布局、资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 新用例只加入现有 test_animation，CTest 注册704不变；新增七个 animation 用例，实际总数以运行输出为准。
- 手算使用规格更正值：第二项缺失 scale **24/7**，总有效 weight=.125 时 scale **39/14**；不得回退为已排除的47/14或25/14。旋转使用实际 nlerp 分量，不改用角度线性 slerp。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须先补 RED 再修复并范围化复审。
- 执行方式采用当前会话 `superpowers:subagent-driven-development`，fresh implementer 与独立 reviewer 分责；审查报告不冒充自测证据。

---

### Task 1: 第三项 additive 激活、neutral-seed delta 与 3→2→1 提升

**Files:**
- Modify: `engine/src/animation/animation.c:266-320,749-963,1000-1485`
- Modify: `engine/tests/test_animation.c`
- Modify only if review finds a cleanup defect: `engine/src/animation/anim_locomotion.c`

**Interfaces:**
- Consumes: `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)`、三项 priority/shaping、共享时间/事件 helper、`grow_queued_tail`、`promote_queued` 和 additive 输出组合。
- Produces: additive active_count=3、tail 0完整元数据、独立 time/event/TRS、缺失 clip neutral seed、3→2→1逐帧提升；公开签名和结构布局不变。

- [ ] **Step 1: 核对既有隔离树与基线证据，不重复基线测试**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
git merge-base --is-ancestor 814094ffcaf304af739c94cd28babb426c3411b4 HEAD
for f in baseline-configure.log baseline-build.log baseline-focused.log \
         baseline-animation.log baseline-locomotion.log baseline-aim.log \
         baseline-register.log; do
  test -s "build-animation-three-active-additive/$f"
done
```

既有实际基线为 focused **5/5（0.04秒）**、animation **145/145**、locomotion **10/10**、AIM **5/5**、CTest注册704。使用上述原始日志作为基线，不重新配置或重跑；若文件缺失或内容与记录不符，先报告差异，不将旧差异误算为本切片 RED。

- [ ] **Step 2: 第三项激活、首次扩容 OOM、第四项及 FIFO 拒绝 RED**

将旧 `animation_two_active_additive_activation_and_third_reject` 改名为 `animation_two_active_additive_activation_and_mode_guard`，保留第二项激活、模式保持和 override 第三项成功断言，把原 additive 第三项拒绝断言迁移到下方新用例；同步修改 `RUN_TEST` 名称，测试总数不因改名改变。

新增 `animation_three_active_additive_activation_oom_and_fourth_reject`：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
init_translation_clip(&g_clips[1], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
init_translation_clip(&g_clips[2], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
anim_layer_play(&st, 1u, 0u, 1.0f, true);
anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
anim_layer_set_weight(&st, 1u, 1.0f);
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

anim_queue_test_reset();
AnimQueuedClip *old_tail = st.layers[1].queued_tail;
u32 old_capacity = st.layers[1].queued_tail_capacity;
AnimBlendState before;
memcpy(&before, &st, sizeof(st));
anim_queue_test_fail_next_realloc();
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
anim_queue_test_reset();
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
ASSERT_TRUE(st.layers[1].queued_tail[0].transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);

AnimQueuedClip tail_before = st.layers[1].queued_tail[0];
old_tail = st.layers[1].queued_tail;
old_capacity = st.layers[1].queued_tail_capacity;
memcpy(&before, &st, sizeof(st));
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(memcmp(&tail_before, &st.layers[1].queued_tail[0],
                   sizeof(tail_before)) == 0);
ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
ASSERT_TRUE(memcmp(&tail_before, &st.layers[1].queued_tail[0],
                   sizeof(tail_before)) == 0);
```

同一测试另建独立 override 状态，依次接受第二、第三、第四项，确认 active_count=4、tail_count=2，最后分别 destroy additive 与 override 状态。先运行直接 `test_animation`：旧实现应在第三项 OOM 后重试或 active_count=3 处 RED；不得修改第四项拒绝、深尾快照或 override 期望迎合实现。若早期断言短路使 override 子场景未执行，用不中断探针单独验证，记录实际输出。

- [ ] **Step 3: 最小 additive 第三项激活与模式守卫**

`anim_layer_queue_transition` 在已有第二项时保留台账要求的单行锚点：

```c
if (L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count > 0u) return false;
```

保留原 override tail 完整性和上限检查。既有 OVERRIDE-only 守卫只额外接受空 tail 的 additive：

```c
if (L->mode != ANIM_BLEND_OVERRIDE &&
    !(L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count == 0u))
    return false;
```

这样 additive 第三项在 tail_count=0 时进入原 item 初始化、`grow_queued_tail` 和提交路径；第四项在分配前由第一条 guard 拒绝。override 第三至八项仍走原路径。`anim_layer_set_mode` 活动期间保持原 mode 的现有逻辑不改。

```bash
cmake --build build-animation-three-active-additive -j2 --target test_animation
./build-animation-three-active-additive/test_animation
```

预期激活/OOM/第四项用例转 GREEN，旧两项和 override 回归保持；此时不提交只有存储的实现。

- [ ] **Step 4: 477/56、25/7、独立 time/TRS/event 与 3→2→1 RED**

新增 `init_three_active_additive_trs_clips`，复用 `init_two_active_additive_trs_clips` 后：

- 给基层 clip0 增加 bone1 的常量位置6、scale2、identity；当前 clip1和第二项clip2只写bone0，第三项clip3也只写bone0，用bone1锁定第三项未寻址骨骼不得从 running output seed。
- clip3 duration=`.0625`，常量位置12.5、scale5、180°Z；rotation 两帧均为 `{0,0,1,0}`，scale 两帧均为 `{5,5,5,0}`。
- 第二项 speed=.5、loop=true、trans time=1；第三项 speed=.125、loop=false、trans time=1。clip3加 `additive_third_mid@0.05`，事件回调复用 `two_active_event_cb`。

新增 `animation_three_active_additive_weights_time_trs_events_and_promote`，基层clip0、additive当前clip1、第二项clip2、第三项clip3，`additive_weight=.25`、`layer_blend=1`。第一次 `dt=.5` 后断言：

```c
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f / 7.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f / 7.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f / 7.0f, 2e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 477.0f / 56.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 25.0f / 7.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.2768558238f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9609114698f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 1.0f, 2e-5f);
ASSERT_EQ(g_two_active_event_count, 1u);
ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
```

raw delta rotation z/w 独立为 **0.8236238378/0.2639655807**，归一化 delta 为 **0.9522878055/0.3052014670**；公开输出再以 `quat_nlerp(QUAT_IDENTITY, delta, .25)` 得到上述 **0.2768558238/0.9609114698**。先运行并记录第三项被拒绝或 state-local seed 造成的实际 RED，不得修改手算值或把门控前 delta 当作公开输出。

第二次 `dt=.5` 后只允许 3→2：当前成为clip2，time=.5、speed=.5、loop=true；内联 queued 成为clip3，time=.0625、speed=.125、loop=false，priority/weight/trans_time=1/1/1，tail_count=0，active_count=2。随后 `dt=0` 只允许 2→1：当前成为clip3并保留time=.0625、speed=.125、loop=false；再 `dt=0` 不复活旧项，active_count=1，输出断言：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 73.0f / 8.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 4.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.31622777f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.94868330f, 2e-4f);
ASSERT_EQ(g_two_active_event_count, 1u);
```

- [ ] **Step 5: 第三项 additive-neutral seed 与既有三项 delta**

只分离第三项 seed，override 的三条 `memcpy` 原样保留：

```c
if (L->mode == ANIM_BLEND_ADDITIVE) {
    fill_bind_pose(third_pos, third_rot, third_scl, bc);
} else {
    memcpy(third_pos, state->local_positions, bc * sizeof(Vec3));
    memcpy(third_rot, state->local_rotations, bc * sizeof(Quat));
    memcpy(third_scl, state->local_scales, bc * sizeof(Vec3));
}
if (third_clip) {
    clip_sample(third_clip, third->time, third_pos, third_rot,
                third_scl, state->bone_count);
}
```

保留入口 `(L->mode == ANIM_BLEND_ADDITIVE || queued_clip || three_active)`，使 additive 当前、第二项或第三项 clip 缺失也能进入。位置/缩放继续按归一化 weight 加权，旋转继续以前两项累计 weight 与第三项 weight 调用 `blend_rotation_weighted`；完成 delta 后才进入既有 `L->weight`、`additive_weight`、`layer_blend` 和 multilayer gate。不改三项 priority/shaping、事件、提升或 override 四至八项 seed。

重跑直接测试，主手算、未寻址bone1、激活和旧回归转 GREEN；记录首次即 GREEN 的子断言，不伪造其历史 RED。

- [ ] **Step 6: 缺失 clip、层权重、zero-weight/no-pose、loop和零/负时间**

新增 `animation_three_active_additive_missing_clips_use_neutral_seed`，分别构造第三项99、第二项99、当前项99，其余场景与主手算一致：

```c
/* third=99: neutral third contributes pos=0, scale=1. */
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 44.0f / 7.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 15.0f / 7.0f, 2e-5f);
/* second=99: neutral second contributes pos=0, scale=1. */
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 465.0f / 56.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 24.0f / 7.0f, 2e-5f);
/* current=99: neutral current contributes pos=0, scale=1. */
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 473.0f / 56.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 25.0f / 7.0f, 2e-5f);
```

三种场景均断言第三项 time=.0625、active_count=3；当前或第二项缺失时 `additive_third_mid@0.05` 一次，第三项缺失时不断言不存在的 clip event。缺失当前/第二项的子场景若被前一失败短路，以独立运行或不中断探针取得各自证据。

新增 `animation_three_active_additive_zero_weight_and_prefadeout`：

- layer weight=0时第一次 `.5` 后三项 time=.5/.25/.0625、p1=p2=.5、第三项mid一次、active_count=3，输出仅基层6/2；第二次 `.5` 只3→2，`dt=0` 再2→1且不复活，最终9.125/4。
- 非基础 additive 层使用duration4的三项，先fade-out `.25`再建立第二、第三项。前两次 `.25` 后旧time最终冻结.25，第二项time=.5、第三项time=.5，p1=p2=.5，第三项mid只一次，inactive/layer_blend0且active_count=3；后续每次求值最多提升一项，保留inactive/layer_blend0/layer_blend_time，最终不复活。

新增 `animation_three_active_additive_loop_wrap_and_full_cycle_events`：第三项duration1、speed1、loop=true、trans time=4，事件 `additive_third_loop_end@1.0`；依次 `dt=1,-.25,-1`，第三项time为`0,.75,.75`，事件三次，active_count始终3。

新增 `animation_three_active_additive_weight_layer_blend_and_multilayer`：主手算场景令 additive_weight=.5、fade-in使layer_blend=.25，总有效weight=.125：

```c
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 813.0f / 112.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 39.0f / 14.0f, 2e-5f);
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
```

再令层0 `disable_multilayer=true`，`dt=0` 后 additive 输出消失，基层bone0/bone1位置6、scale2、identity不变，active_count仍3。

新增 `animation_three_active_additive_zero_duration_and_reverse_dt`：

- 第二、第三项 transition time均-1，speed分别-.5/-.125，当前speed-1，`dt=-.5` 得到p1=p2=.5、time=.25/.0625、位置477/56、scale25/7，active_count=3。
- 两个transition time均0，`dt=-.5` 后使用0.0001下限且只3→2；所有 current/queued priority/weight/time、layer weight、additive_weight、layer_blend均 `isfinite`。两次独立 `dt=0` 降至1，最终9.125/4，不产生NaN/Inf。

先运行这些用例取得实际 RED；若某场景首次已 GREEN，记录历史限制并由 Task 2 定向变异补证，不伪造 RED。

- [ ] **Step 7: 完整 focused、独立 Task 1 审查与提交**

将七个新用例按 missing、weights/promote、zero/prefade、loop、layer weight/multilayer、zero/reverse、activation/OOM/fourth 的顺序加入 `TEST_MAIN_BEGIN`，保留改名后的两项激活用例。

```bash
cmake --build build-animation-three-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-three-active-additive/test_animation
./build-animation-three-active-additive/test_anim_locomotion
./build-animation-three-active-additive/test_anim_aim
ctest --test-dir build-animation-three-active-additive -N
git diff --check
```

若新增七项且无其他变化，预期 focused **5/5**、animation **152/152**、locomotion **10/10**、AIM **5/5**，CTest注册704；最终只记录实际输出。独立 Task 1 审查重点为两个激活guard、additive-neutral seed、三项权重、缺失clip、层权重顺序、完成帧、逐帧单项提升、zero/no-pose、OOM深快照和override全量兼容。Critical/Important 先补 RED 再修复并范围化复审。

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c
git commit -m "feat: add three active additive transition"
git rev-parse HEAD
```

若审查确实修改 `anim_locomotion.c` 或其他生产文件，将其一并审查和提交，不预先假设需要修改。

### Task 2: 十三类变异、当前文档与第97行台账

**Files:**
- Modify: `engine/tests/test_status_ledger.py:140-156`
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
- Produces: 第 **97** 个 delivered“Cry兼容三项活动additive transition”；14 open、32 kept和9个合同文档不变，四至八项 additive 仍开放。

- [ ] **Step 1: 十三类变异分别 RED 并精确恢复**

每次只改一处，构建并运行 animation/locomotion/AIM；记录实际 PASS/FAIL及目标断言，随后精确恢复原表达式并确认临时 diff 为0：

1. 保留第三项 additive 激活拒绝：新激活和三项active_count断言 RED。
2. 第三项从 `state->local_*` seed：未寻址bone1的position/scale及neutral输出 RED；另以非identity基层旋转探针取得旋转RED。原identity旋转对该seed变异天然不敏感，只记录PASS不变量。
3. 三项不归一化或漏乘 `1-p2`：1/7、1/7、5/7及477/56、25/7手算断言 RED。
4. 第三项 time 不推进：.0625、缺失场景及提升后time断言 RED。
5. 漏第三项事件：mid、loop-wrap及当前/第二项缺失场景事件 RED。
6. 一帧连续提升两项或p1<1提前提升：3→2→1 active_count和当前clip断言 RED。
7. 提升丢第三项time/speed/loop/priority/weight/trans_time：3→2和2→1 metadata断言 RED；override清零另用不中断探针排除共用恢复回归。
8. 第三项clip缺失时跳过neutral seed/weight：44/7、15/7和第三项time断言 RED。
9. no-pose第三项停止或复活：time/priority/active_count/inactive/blend断言 RED。
10. 接受第四项additive：完整state、count/active_count和深尾字节原子断言 RED；另以capacity=count探针验证错误路径发生realloc及capacity变化。pointer可能被realloc复用，不把地址移动当作有效kill条件，原pointer保持只记录PASS不变量。
11. 第三项扩容OOM破坏预提交状态：queued_speed预提交使完整state RED，独立count预提交子变异使tail_count和恢复后成功断言 RED；queued_speed子变异中未触及的pointer/capacity/count及retry保持PASS不变量，不由同一变异强制所有字段失败。
12. additive_weight/layer_blend顺序或multilayer gate错用：813/112、39/14和基层保持断言 RED。
13. 零duration产生NaN/Inf或反向dt未使用 `fabs(dt)`：有限性、weight/time和逐帧提升断言 RED。

```bash
cmake --build build-animation-three-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active-additive \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

若早期断言短路导致目标断言未执行，增加定向不中断探针，不以任意失败替代目标行为证据。逐轮脚本、mutant diff、构建和测试日志保存在 `build-animation-three-active-additive/task2-mutations/` 至独立审查完成，无效探针结果不计证据。全部恢复后复跑 focused **5/5**及实际直接计数，并核对生产和 Task 1测试 diff 为0。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  --grep='^feat: add three active additive transition$' | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容三项活动additive transition'),\n" "$TASK1_SHA8"
```

把 tuple 加入两项活动additive行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，96个文档 delivered 对97个合同要求。若 finding 多于一个，先修正本切片文档/台账操作，不忽略既有问题，不修改验证器。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容三项活动additive transition | `%s` | `engine/src/animation/animation.c` | `if (L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count > 0u) return false;` | `test_animation` |\n' "$TASK1_SHA8"
```

用 `git log --reverse -S'if (L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count > 0u) return false;' -- engine/src/animation/animation.c` 验证 anchor 首次由 Task 1生产提交引入，不能使用历史 anchor 或修改验证器。

当前文档记录第三项additive、第四项原子拒绝、空tail激活与OVERRIDE-only守卫、additive-neutral seed、独立time/event/TRS、1/7权重、477/56、25/7、73/8、4、缺失场景44/7与15/7、465/56与24/7、473/56与25/7、层权重813/112与39/14及独立nlerp分量。记录逐帧3→2→1、首次扩容OOM和深尾快照、zero/no-pose、loop/reverse-wrap、层权重与multilayer顺序、旧两项additive/override/FIFO兼容。`cryengine_parity.md` 新增 `CRY-ANIM-THREE-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest，不写动态参考差分。

开放边界保留四至八项additive、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after和完整parity。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **97 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **97 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record three active additive transition"
```

独立 Task 2 审查确认十三类变异及目标断言、逐轮日志、当前事实、日期历史、更正值24/7和39/14以及合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-30-animation-three-active-additive-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、十三类变异证据和97-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a3additive-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3additive-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a3additive-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-a3additive-asan/test_animation
./build-a3additive-asan/test_anim_locomotion
./build-a3additive-asan/test_anim_aim

cmake -S engine -B build-a3additive-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3additive-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-a3additive-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期 ASan/UBSan/显式LSan **5/5**、TSan **3/3**，无诊断且不关闭 LSan；记录实际 Clang 版本、直接计数和耗时。

- [ ] **Step 2: 全量、704项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-three-active-additive -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active-additive \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a3additive-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3additive-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a3additive-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-three-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **704**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录，修复前或中断的 run 不计最终验收。

- [ ] **Step 3: whole-branch 审查**

检查两个激活guard、真实additive-neutral seed、三项weight/TRS/event、当前/第二/第三项缺失seed、模式切换、第四项拒绝、首次扩容OOM、逐帧单项出队、提升元数据、zero-weight/no-pose、层权重顺序、multilayer、locomotion、公开布局、旧两项additive/override/FIFO、97-row台账和开放边界。Critical/Important 逐项 TDD 修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record three active additive validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a3additive-archive-src build-a3additive-archive build-a3additive-clean-src
mkdir build-a3additive-archive-src
git archive HEAD | tar -x -C build-a3additive-archive-src
test ! -e build-a3additive-archive-src/.git
cmake -S build-a3additive-archive-src/engine -B build-a3additive-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3additive-archive -j2 --target core_app
ctest --test-dir build-a3additive-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-three-active-additive \
  "$PWD" build-a3additive-clean-src
test "$(git -C build-a3additive-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-a3additive-clean-src/engine -B build-a3additive-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a3additive-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a3additive-clean-src/r \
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
git merge --ff-only animation-three-active-additive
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

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、独立审查并普通推送。以 `docs: record three active additive remote receipts` 提交后，七项合同必须 **7/7 PASS**；主工作树fast-forward并独立复验七项合同，再普通推送并核对 `ls-remote`。不循环等待或追加收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-three-active-additive
git worktree prune
git branch -d animation-three-active-additive
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。四至八项additive、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryENGINE parity保持开放，长期 goal 不 complete。
