# Animation 两项活动 Additive Transition Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在同一 additive 层交付最多两项同时活动的 transition，第二项使用 additive-neutral seed 和独立 time/event/TRS，第三项继续原子拒绝，既有 override 二至八项和普通 FIFO 不变。

**Architecture:** 复用现有内联 queued 元数据和两项 priority/shaping。主项与第二项均从位置0、identity旋转、scale1的 additive-neutral pose 采样，先按归一化权重混合 delta，再经过既有 layer weight、additive_weight、layer_blend 和 multilayer gate。

**Tech Stack:** C11、现有 AnimationLayer/AnimBlendState、CTest/CMake、现有 C test harness、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-30-animation-two-active-additive-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 隔离树为 `.worktrees/animation-two-active-additive` 和同名分支，基线 `8b630caf27d48c0027c1260862fd61f3e9d87828`；保留 sibling，不 reset/rebase 已推送历史，不强推。
- 沿用 `anim_layer_queue_transition`，additive 只接受第二项；第三项原子拒绝且不分配 tail。override 二至八项激活和求值完全不变。
- 主项和第二项都从 additive-neutral pose seed：位置0、identity旋转、scale1；不得从 `state->local_*` seed，不得让 running output 被重复叠加。
- 两项 raw 为 `1-p1, p1`，分别 shaping/归一化，继续使用既有两项 f32 路径，不引入 double 或重排旧表达式。
- 两项独立 time/speed/loop/event/TRS；缺失 clip 仍从 neutral seed 并按 weight 累计，不能被 override 的 `queued_clip || three_active` 快速条件跳过。
- `priority/weight/trans_time` 保存恢复只限 ADDITIVE；共用 `promote_queued` 的 OVERRIDE 路径保持 `clear_queued` 清零行为。测试同时证明 additive 保留和 override 清零，定向变异必须保存实际 diff 并以不中断探针分别验证三项字段。
- 每次 evaluate 每层最多提升一次，完成帧先推进 time/event并采样再提升；保留第二项 time/speed/loop/priority/weight/trans_time 和旧 inactive/layer_blend/layer_blend_time。
- `anim_layer_set_mode` 在已有活动 transition 时只允许保持原 mode，禁止 additive/override 切换；无活动时保持旧接口。
- additive_weight/layer_blend 在 delta 混合后相乘，再经 multilayer gate；zero-weight/no-pose 继续推进且不复活。
- 不改公开 API、结构布局、资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取连接凭据，`#326` 未复现、未归因。
- 新用例只加入现有 test_animation，CTest 注册704不变；新增七个 animation 用例，实际总数以运行输出为准。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须先补 RED 再修复并范围化复审。
- 执行方式采用当前会话 `superpowers:subagent-driven-development`，fresh implementer 与独立 reviewer 分责；审查报告不冒充自测证据。

---

### Task 1: 第二项 additive 激活、neutral-seed delta 与单项提升

**Files:**
- Modify: `engine/src/animation/animation.c:266-318,507-512,1288-1310`
- Modify: `engine/tests/test_animation.c`
- Modify only if review finds a cleanup defect: `engine/src/animation/anim_locomotion.c`

**Interfaces:**
- Consumes: `bool anim_layer_queue_transition(AnimBlendState *,u32,u32,f32,bool,f32)`、两项 priority/shaping、共享时间/事件 helper、additive 输出组合。
- Produces: additive active_count=2、独立 time/event/TRS、缺失 clip neutral seed、2→1逐帧提升；公开签名和结构布局不变。

- [ ] **Step 1: 隔离树与基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-two-active-additive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-two-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-active-additive/test_animation
./build-animation-two-active-additive/test_anim_locomotion
./build-animation-two-active-additive/test_anim_aim
ctest --test-dir build-animation-two-active-additive -N
```

已有实际基线为 focused **5/5（0.04秒）**、animation **138/138**、locomotion **10/10**、AIM **5/5**、CTest注册704。若复验不匹配，先记录实际差异并停止实现，不将旧差异误算为本切片 RED。

- [ ] **Step 2: 第二项 additive 激活与第三项拒绝 RED**

新增 `animation_two_active_additive_activation_and_third_reject`：

```c
AnimBlendState st;
anim_blend_state_init(&st, 4u);
init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
init_translation_clip(&g_clips[1], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
anim_layer_play(&st, 1u, 0u, 1.0f, true);
anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
anim_layer_set_weight(&st, 1u, 1.0f);
AnimQueuedClip *old_tail = st.layers[1].queued_tail;
u32 old_capacity = st.layers[1].queued_tail_capacity;
ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
ASSERT_TRUE(st.layers[1].queued_transition_active);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0f, 0.0f);
anim_layer_set_mode(&st, 1u, ANIM_BLEND_OVERRIDE);
ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);
anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);
AnimBlendState before;
memcpy(&before, &st, sizeof(st));
ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
anim_blend_state_destroy(&st);
```

同一测试另建 override 层，确认第三项 override 仍成功且 active_count=3、tail_count=1；删除该状态后按当前实现先运行。预期 additive 第二项返回 false，实际 **138 PASS + 1 FAIL / 139**，override 旧断言保持通过。不得修改第三项拒绝或 override 期望迎合实现。

- [ ] **Step 3: 最小 additive 激活与模式守卫**

`anim_layer_queue_transition` 在已有第二项时首先执行：

```c
if (L->mode == ANIM_BLEND_ADDITIVE) return false;
```

随后保留原 override 三至八项 guard。首次建立第二项时，将原仅允许 OVERRIDE 的检查改为仅接受 OVERRIDE 或 ADDITIVE，非法 mode 仍原子拒绝；空层首次 play 语义不变。这样第三项 additive 在 tail 分配前失败，override 分支不变。

`anim_layer_set_mode` 只在已有活动 transition 且新旧 mode 不同时返回，不写状态；相同 mode 和无活动 transition 保持原行为：

```c
if (state->layers[layer].queued_transition_active &&
    state->layers[layer].mode != mode) return;
state->layers[layer].mode = mode;
```

重跑直接测试，激活/第三项用例转 GREEN；此时不提交只有存储的实现。

- [ ] **Step 4: 7/2.5、独立 time、TRS/event 与提升 RED**

新增 `animation_two_active_additive_weights_time_trs_events_and_promote`：

- 基层 clip0：位置6、scale2、identity。
- 当前 additive clip1：位置2、scale1、identity；新 clip2：位置6、scale3、90°Z。
- `additive_weight=.25`、`layer_blend=1`，第二项 speed=.5，dt=.5，trans time=1。
- 新 clip 加 `additive_mid@0.2`，事件回调使用现有 `two_active_event_cb`；避开共享 `[prev,now)` 区间的 `.25` 上界。

先运行并确认旧实现拒绝第二项，随后断言：

```c
ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.5f, 2e-5f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.09706628f, 2e-4f);
ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.99527794f, 2e-4f);
ASSERT_EQ(g_two_active_event_count, 1u);
ASSERT_STR_EQ(g_two_active_events[0], "additive_mid");
ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
```

第二次 `dt=.5` 后 p1=1且只提升一次：第二项先推进到 time `.5` 再成为当前 clip2，保留 time `.5`/speed `.5`，active_count=1，输出位置 **7.5**、scale **3**，rotation z/w **0.18736555/0.98229026**（容差 `2e-4f`）。后续 `dt=0` 输出保持不变。该值由 `raw z=.25*.70710678=.17677670` 与 `raw w=.75+.17677670=.92677670` 归一化独立推导，不使用角度线性 slerp 理想值。queued_time由既有promote保留，不需要额外clip时长或生产特判，也不得修改其他手算值以迎合 override seed。

- [ ] **Step 5: Additive-neutral seed 与 delta 求值**

保留主项 additive 的 `fill_bind_pose(sample_*)`。第二项 seed 按 mode 分离：

```c
if (L->mode == ANIM_BLEND_ADDITIVE) {
    fill_bind_pose(queued_pos, queued_rot, queued_scl, bc);
} else {
    memcpy(queued_pos, state->local_positions, bc * sizeof(Vec3));
    memcpy(queued_rot, state->local_rotations, bc * sizeof(Quat));
    memcpy(queued_scl, state->local_scales, bc * sizeof(Vec3));
}
```

求值入口必须允许 additive 在第二项 clip 缺失时也进入，override 条件和顺序不变：

```c
if (two_active &&
    (L->mode == ANIM_BLEND_ADDITIVE || queued_clip || three_active)) {
    /* 上述mode分离seed、clip_sample与既有两项weight混合。 */
}
```

位置/缩放继续按旧/新 weight 加权，旋转继续 `blend_rotation_weighted(old, queued, w0, w1)`；完成 delta 后才进入既有 `L->weight`、`additive_weight`、`layer_blend` 和 multilayer gate。不得将 running output 当作 additive delta，也不得改 override seed 或旧两项 shaping。

- [ ] **Step 6: 缺失 clip、层权重、zero-weight/no-pose、loop和零/负时间**

新增 `animation_two_active_additive_missing_clips_use_neutral_seed`：

- 第二项99缺失：半权重输出位置 **6.25**、scale **2**，第二项 time=.25且 `additive_missing_mid@0.2` 一次，避开共享事件区间的 `.25` 上界。
- 旧当前99缺失、新 clip 有效：半权重输出位置 **6.75**、scale **2.25**，第二项 time/event 同样独立。
- 两个场景均验证 active_count=2，证明 `queued_clip==NULL && !three_active` 不阻断 neutral seed。

新增 `animation_two_active_additive_zero_weight_and_prefadeout`：

- layer weight=0时两项 time/priority继续，只跳过可见采样；第二次 `.5` 后 p1=1并只提升一次。
- 非基础 additive 层先 fade-out再建立第二项，旧 time 冻结而第二项 time/event继续；inactive/layer_blend0保持，active_count最终为1且不复活。

新增 `animation_two_active_additive_loop_wrap_and_full_cycle_events`：第二项 loop 且 trans time=4，事件 `additive_loop_end@1.0`；依次 `dt=1,-.25,-1`，time 为 `0,.75,.75`，事件三次，active_count始终2。

新增 `animation_two_active_additive_weight_layer_blend_and_multilayer`：在主手算场景令 additive_weight=.5、layer_blend=.25，总有效 weight=.125，输出位置 **6.5**、scale **2.25**；再令层0 `disable_multilayer=true`，additive 输出消失，基层位置6/scale2/identity不变。

新增 `animation_two_active_additive_zero_duration_and_reverse_dt`：

- 负 transition time 默认1秒，`dt=-.5` 得到半权重与位置7/scale2.5，第二项 time=.25。
- 零 transition time 使用0.0001下限，`dt=-.5` 后 p1=1并只提升一次，所有 priority/weight/time 均 `isfinite`，active_count=1。

先运行这些用例取得实际 RED，再补求值、缺失 clip 和 no-pose；不得修改手算值。若某场景首次已 GREEN，记录历史限制并由 Task 2 定向变异补证，不伪造 RED。

- [ ] **Step 7: 完整 focused、独立 Task 1 审查与提交**

将七个新用例按 missing、weights/promote、zero/prefade、loop、layer weight/multilayer、zero/reverse、activation/third 的顺序加入 `TEST_MAIN_BEGIN`。

```bash
cmake --build build-animation-two-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-two-active-additive/test_animation
./build-animation-two-active-additive/test_anim_locomotion
./build-animation-two-active-additive/test_anim_aim
git diff --check
```

若新增七项且无其他变化，预期 focused **5/5**、animation **145/145**、locomotion **10/10**、AIM **5/5**，CTest注册704；最终只记录实际输出。独立 Task 1 审查重点为 additive-neutral seed、两项权重、缺失 clip、层权重顺序、完成帧、zero/no-pose 和 override 全量兼容。Critical/Important 先补 RED 再修复并范围化复审。

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c
git commit -m "feat: add two active additive transition"
git rev-parse HEAD
```

若审查确实修改 `anim_locomotion.c` 或其他生产文件，将其一并审查和提交，不预先假设需要修改。

### Task 2: 十二类变异、当前文档与第96行台账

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
- Produces: 第 **96** 个 delivered“Cry兼容两项活动additive transition”；14 open、32 kept和9个合同文档不变，三至八项 additive 仍开放。

- [ ] **Step 1: 十二类变异分别 RED 并精确恢复**

每次只改一处，构建并运行 animation/locomotion；记录实际 PASS/FAIL及目标断言，随后精确恢复原表达式并确认临时 diff 为0：

1. 保留第二项 additive 激活拒绝：新激活断言 RED。
2. 第二项从 `state->local_*` seed：未寻址骨骼和缺失 clip 的 neutral 输出 RED。
3. 两项不归一化或漏乘 `1-p1`：weight/7/7.5等手算断言 RED。
4. 第二项 time 不推进：独立 time/TRS断言 RED。
5. 漏第二项事件：mid、loop-wrap和缺失场景事件 RED。
6. 一帧连续提升两项或 p1<1提前提升：active_count/当前 clip断言 RED。
7. 提升丢第二项 time/speed/loop/priority/trans_time：提升后 time 和 metadata断言 RED。
8. 第二项 clip 缺失时跳过 neutral seed/weight：6.25/6.75和事件断言 RED。
9. no-pose 第二项停止或复活：time/priority/active/blend断言 RED。
10. 接受第三项 additive：完整 state 原子断言 RED。
11. additive_weight/layer_blend顺序或 multilayer gate 错用：6.5/scale2.25和基层保持断言 RED。
12. 零duration产生 NaN/Inf 或反向dt未使用 `fabs(dt)`：有限性和 active_count断言 RED。

```bash
cmake --build build-animation-two-active-additive -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active-additive \
  --output-on-failure --no-tests=error \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

若早期断言短路导致目标断言未执行，增加定向探针，不以任意失败替代目标行为证据。逐轮日志保留到独立审查完成，无效探针结果不计证据。全部恢复后复跑 focused **5/5**及实际直接计数，并核对生产和 Task 1测试 diff 为0。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  --grep='^feat: add two active additive transition$' | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容两项活动additive transition'),\n" "$TASK1_SHA8"
```

把 tuple 加入八项活动行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，95个文档 delivered 对96个合同要求。若 finding 多于一个，先修正本切片文档/台账操作，不忽略既有问题。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容两项活动additive transition | `%s` | `engine/src/animation/animation.c` | `if (L->mode == ANIM_BLEND_ADDITIVE) return false;` | `test_animation` |\n' "$TASK1_SHA8"
```

用 `git log --reverse -S'if (L->mode == ANIM_BLEND_ADDITIVE) return false;' -- engine/src/animation/animation.c` 验证 anchor 首次由 Task 1生产提交引入，不能使用历史 anchor 或修改验证器。

当前文档记录第二项 additive、第三项原子拒绝、additive-neutral seed、独立 time/event/TRS、7/2.5/7.5/6.25/6.75/6.5手算、缺失 clip、逐帧单项出队、zero/no-pose、层权重与 multilayer 顺序、旧 override 和 FIFO 兼容。`cryengine_parity.md` 新增 `CRY-ANIM-TWO-ACTIVE-ADDITIVE-001`，只写 source-derived + unit/CTest，不写动态参考差分。

开放边界保留三至八项 additive、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after和完整 parity。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **96 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **96 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record two active additive transition"
```

独立 Task 2 审查确认十二类变异及目标断言、逐轮日志、当前事实、日期历史和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-30-animation-two-active-additive-design.md`
- Modify only if review finds a defect: Task 1生产/测试，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1生产提交、Task 2文档提交、十二类变异证据和96-row台账。
- Produces: 完整本地证据、whole-branch审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-a2additive-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2additive-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-a2additive-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-a2additive-asan/test_animation
./build-a2additive-asan/test_anim_locomotion
./build-a2additive-asan/test_anim_aim

cmake -S engine -B build-a2additive-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2additive-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-a2additive-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期 ASan/UBSan/显式LSan **5/5**、TSan **3/3**，无诊断且不关闭 LSan；记录实际 Clang 版本、直接计数和耗时。

- [ ] **Step 2: 全量、704项普通回归、37项fuzz和七项合同**

```bash
cmake --build build-animation-two-active-additive -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active-additive \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-a2additive-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2additive-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-a2additive-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-two-active-additive \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **704**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录，修复前或中断的 run 不计最终验收。

- [ ] **Step 3: whole-branch 审查**

检查真实 additive-neutral seed、两项 weight/TRS/event、主项和第二项缺失 seed、模式切换、第三项拒绝、逐帧单项出队、提升元数据、zero-weight/no-pose、层权重顺序、multilayer、locomotion、公开布局、旧 override/FIFO、96-row台账和开放边界。Critical/Important 逐项 TDD 修复并范围化复审；修复后重新执行相应完整门禁。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record two active additive validation` 提交本地验证文档，再执行：

```bash
rm -rf build-a2additive-archive-src build-a2additive-archive build-a2additive-clean-src
mkdir build-a2additive-archive-src
git archive HEAD | tar -x -C build-a2additive-archive-src
test ! -e build-a2additive-archive-src/.git
cmake -S build-a2additive-archive-src/engine -B build-a2additive-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2additive-archive -j2 --target core_app
ctest --test-dir build-a2additive-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-two-active-additive \
  "$PWD" build-a2additive-clean-src
test "$(git -C build-a2additive-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-a2additive-clean-src/engine -B build-a2additive-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-a2additive-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-a2additive-clean-src/r \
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
git merge --ff-only animation-two-active-additive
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

追加最终生产SHA、本地/合并/审查/archive/clean和实际远端状态，规格状态改为已实施、独立审查并普通推送。以 `docs: record two active additive remote receipts` 提交后，七项合同必须 **7/7 PASS**；主工作树fast-forward并独立复验七项合同，再普通推送并核对 `ls-remote`。不循环等待或追加收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-two-active-additive
git worktree prune
git branch -d animation-two-active-additive
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。三至八项 additive、复杂 flags、fade/crossfade 完整组合、deferred queue、repeat/start-after、动态参考差分、真实 GPU、多平台实体机、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
