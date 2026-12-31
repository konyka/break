# Animation Start-After Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 交付当前项与第一个内联后继之间的 start-after transition，pending 冻结后继 clock/活动计数，repeat_count 或 loop 在下一次 evaluate 激活，且保持所有既有默认行为。

**Architecture:** 在 `AnimationLayer` 尾部增加 `queued_start_after` 表示后继 pending，激活时清除并设置既有 `queued_transition_active`。公开旧 transition API 走共享实现的 false 分支，新 API 走 true 分支；冲突守卫、清理和 ADDITIVE/OVERRIDE 采样继续复用现有路径。

**Tech Stack:** C11、公开 C API、现有 C test harness、CTest/CMake、Clang sanitizers、Python 状态台账、Mermaid 设计文档。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-31-animation-start-after-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 只在 `/home/timeshift/opensource/break/.worktrees/animation-start-after` 和分支 `animation-start-after` 工作；功能基线 `cf6d927578c611180685d272f29b8831e749c4d5`，设计提交 `c0afd032`、自审修正 `dc8f4a13`。
- 已实测基线：focused **5/5（0.04秒）**、animation **195/195**、locomotion **10/10**、AIM **5/5**、CTest注册 **704**。日志 `build-animation-start-after/baseline-*.log`，不重复基线冒充新证据。
- Snowflake 只用 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停且不读取 `qnx.txt`、连接信息或凭据。
- 仅新增 `bool queued_start_after;` 到 `AnimationLayer` 尾部和 `bool anim_layer_queue_start_after(AnimBlendState *,u32,u32,f32,bool,f32)`；`AnimQueuedClip` 与既有公开函数签名不变。公开布局变化要求整体重编译。
- pending 时 `has_queued_clip=true`、`queued_start_after=true`、`queued_transition_active=false`；queue_count包含pending，active_count不包含。pending clock/priority/event冻结。
- 激活只在 evaluate 的 had_pose/clock/two_active之前发生，条件为 `L->looping || L->repeat_count!=0u`。本帧刚形成count时下一次才激活；激活后清pending且不退回。
- 空层首项直接play；无repeat非循环前项沿用现有FIFO提升/队首激活，不把pending卡死。既有无delay transition仍入队即active。
- pending与活动transition、普通FIFO/tail、重复start-after、fade/mode/crossfade冲突时原子拒绝。play/stop/locomotion清pending且保留capacity/repeat配置。
- 保留 `g_clips[9]`、tail所有权、repeat-last-key、八项活动、ADDITIVE neutral seed和golden。不得实现tail/通用flags、start-at-keytime、deferred queue或自动flags默认策略。
- 新增六项现有 `test_animation` 用例，CTest注册不变；若无其他变化最终直接 **201/201**。只记录实际输出。
- 每个生产任务 fresh implementer + 独立 reviewer；Critical/Important先补RED再修复与范围化复审。最后whole-branch审查。
- 不reset/rebase已推送历史、不强推；远端前进时普通集成。普通推送后用 `ls-remote` 核对完整SHA。skip/cancelled/pending/not triggered不是PASS，WARP/Proton/lavapipe不是物理GPU。

## File Map

- `engine/src/animation/animation.h`：pending字段和新API声明。
- `engine/src/animation/animation.c`：共享入队实现、pending守卫、帧首激活与清理。
- `engine/src/animation/anim_locomotion.c`：两层pending清理。
- `engine/tests/test_animation.c`：六项真实行为回归。
- `engine/tests/test_status_ledger.py`：第104项合同要求。
- 当前文档：`docs/cross_engine/cryengine_parity_status.md`、`docs/design/animation_extended.md`、`docs/design/core_style_runtime.md`、`docs/design/core_app_integration.md`、`docs/design/cryengine_parity.md`、`docs/cross_engine/missing_capabilities.md`、`docs/Engine_Modules.md`、`docs/Implementation_Status.md`。
- `docs/superpowers/specs/2026-12-31-animation-start-after-design.md`：只追加实际实施、验证和远端结果。

---

### Task 1: Pending API、帧首激活、冲突守卫与六项回归

**Files:**
- Modify: `engine/src/animation/animation.h:43-72,122-142`
- Modify: `engine/src/animation/animation.c:135-173,246-355,524-627,996-1160`
- Modify: `engine/src/animation/anim_locomotion.c:64-105`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: `AnimationLayer.repeat_count/repeat_last_key`、既有queue/transition/promote/clear/clock/shaping/neutral-seed。
- Produces: `AnimationLayer.queued_start_after`、`anim_layer_queue_start_after`、pending计数和帧首激活；后续Task 2以此生产提交作为台账SHA。

- [ ] **Step 1: 核对已有基线与固定依赖**

```bash
git merge-base --is-ancestor cf6d927578c611180685d272f29b8831e749c4d5 HEAD
for f in baseline-configure.log baseline-build.log baseline-focused.log \
         baseline-animation.log baseline-locomotion.log baseline-aim.log baseline-register.log; do
  test -s "build-animation-start-after/$f"
done
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  c72c6285fac34bd0e0f5c5086a1eb0468156d53d
```

确认基线摘要195/10/5、focused5/5和704，不重新执行基线。

- [ ] **Step 2: 写六项测试并取得编译RED**

在既有测试之后、`TEST_MAIN_BEGIN`之前新增并注册：

```c
RUN_TEST(animation_start_after_api_defaults_and_atomic_reject);
RUN_TEST(animation_start_after_repeat_forward_clock_weights_and_promote);
RUN_TEST(animation_start_after_reverse_repeat_activates_next_evaluation);
RUN_TEST(animation_start_after_loop_fallback_and_no_delay_control);
RUN_TEST(animation_start_after_nonrepeat_fifo_fallback_and_wait);
RUN_TEST(animation_start_after_additive_and_lifecycle);
```

API测试：全部16层初始 `queued_start_after==false`。空层调用start-after后clip/speed/loop生效、立即active且pending=false。NULL、16、17、UINT32_MAX、NAN、INFINITY、-INFINITY均原子拒绝。已有普通FIFO/tail、活动transition或pending时新start-after必须拒绝且完整state/count/deep-tail保持；特别断言它不会借活动tail追加入口成为立即活动项。

pending冲突测试先保存state：普通 `anim_layer_queue_clip`、即时 `anim_layer_queue_transition`、第二个start-after、fade-in/out均false；`anim_layer_set_mode`不改mode；`anim_crossfade`不改state。另一个子场景让层0已有crossfade、层1 pending，再对层1调用crossfade，必须先拒绝且不得提交层0旧fade。play/stop清pending与逻辑队列。

正向手算测试：clip0位置4、clip1位置8，duration1，当前speed1非loop、repeat=true，后继非loop、trans_time=1，后继加 `start_after_mid@.5` 事件。断言顺序：

```c
/* 入队 */ ASSERT_TRUE(st.layers[0].queued_start_after);
         ASSERT_EQ(anim_layer_queue_count(&st, 0u), 2u);
         ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
/* .5：未完结 */ anim_blend_evaluate(&st, .5f, g_clips, 2u);
         ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
/* .75：本帧刚形成count */ anim_blend_evaluate(&st, .75f, g_clips, 2u);
         ASSERT_EQ(st.layers[0].repeat_count, 1u);
         ASSERT_TRUE(st.layers[0].queued_start_after);
         ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
         ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
         ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
         ASSERT_EQ(g_evt_count, 0);
/* .25：下一次激活 */ anim_blend_evaluate(&st, .25f, g_clips, 2u);
         ASSERT_FALSE(st.layers[0].queued_start_after);
         ASSERT_TRUE(st.layers[0].queued_transition_active);
         ASSERT_FLOAT_EQ(st.layers[0].queued_time, .25f, 1e-6f);
         ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, .25f, 1e-6f);
         ASSERT_FLOAT_EQ(st.layers[0].transition_weight, .9f, 1e-6f);
         ASSERT_FLOAT_EQ(st.layers[0].queued_transition_weight, .1f, 1e-6f);
         ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-5f);
/* .5：p=.75，采样7.6后帧末old-end提升 */ anim_blend_evaluate(&st, .5f, g_clips, 2u);
         ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.6f, 1e-5f);
         ASSERT_EQ(g_evt_count, 1);
/* .25：求值已提升的后继 */ anim_blend_evaluate(&st, .25f, g_clips, 2u);
         ASSERT_EQ(st.layers[0].clip_index, 1u);
         ASSERT_EQ(st.layers[0].repeat_count, 0u);
         ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
         ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
```

正向场景在激活后关闭 repeat，验证 active-once，即清 count 后仍保持 active、不退回 pending。p=.75 帧先采样输出7.6，随后在同一帧帧末经既有 old-end 条件完成提升，最终 `clip_index=1`、输出8、`repeat_count=0`；最后 .25 步只求值已提升的后继。该场景不独立证明 p=1 weight-zero 提升；共享 weight-zero 机制由已交付的 `animation_repeat_last_key_transition_end_and_zero_weight_release` 覆盖，专用 start-after weight-zero 覆盖仍是明确的证据限制。

反向测试从time=.25、speed=-1、repeat=true开始：dt=.5后count=1但pending/time0保持；下一次dt=0激活，active_count=2、queued time/priority=0。随后有效repeat setter(false)清count，但必须保持active_count=2、pending=false，证明已激活不退回。

loop测试：当前loop=true，start-after入队先pending/active_count1；第一次dt=.25即激活，p=.25、输出4.4、两项time=.25且repeat_count=0。另建无delay `anim_layer_queue_transition` 对照，入队立即active_count2且pending=false。

无repeat回退：当前repeat=false、非loop，pending在dt=1后按既有FIFO提升，新当前time0/count0/pending=false/active_count1，下一帧采样后继。独立零speed+repeat=true对照经过多次evaluate仍pending、queued time0/count0，不伪造完成。

ADDITIVE测试：基层常量6，层1当前delta2、后继delta4，repeat=true、trans_time=1。先使当前形成repeat count，下一次dt=.25激活，断言 `.9*2+.1*4=2.2` 的neutral-seed delta与公开输出8.2。生命周期子场景先在两层通过普通FIFO三项真实分配tail，再play清逻辑队列并建立pending；记录pointer/capacity，play/stop/locomotion后pending=false、tail_count=0、pointer/capacity和repeat配置保持。保留既有测试中的直接 `anim_locomotion.c` include与 `g_clips[9]`。

- [ ] **Step 3: 运行编译RED**

```bash
set -o pipefail
cmake --build build-animation-start-after -j2 --target test_animation \
  2>&1 | tee build-animation-start-after/task1-compile-red.log
```

预期exit非零，缺 `queued_start_after` 与 `anim_layer_queue_start_after`；保存原始输出，不能用旧binary结果替代。

- [ ] **Step 4: 加公开字段、共享入队与pending守卫**

`AnimationLayer`尾部加字段并声明API。`clear_queued`清pending，locomotion两层也清。新增：

```c
static bool layer_has_transition(const AnimationLayer *L) {
    return L->queued_transition_active || L->queued_start_after;
}
```

普通FIFO、fade-in/out、mode、crossfade入口改用该谓词，与活动transition采用同一拒绝时机；crossfade在提交另一层旧fade之前拒绝。

把既有公开 `anim_layer_queue_transition` 改为共享静态实现加两个薄wrapper，签名形式：

```c
static bool queue_transition_impl(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time, bool start_after);
bool anim_layer_queue_transition(AnimBlendState *state, u32 layer,
                                 u32 clip_index, f32 speed, bool loop,
                                 f32 transition_time) {
    return queue_transition_impl(state, layer, clip_index, speed, loop,
                                 transition_time, false);
}
bool anim_layer_queue_start_after(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time) {
    return queue_transition_impl(state, layer, clip_index, speed, loop,
                                 transition_time, true);
}
```

保留共享实现全部旧校验和活动tail逻辑，但在活动tail分支之前增加：

```c
if (start_after && L->queued_transition_active) return false;
```

内联提交处使用：

```c
L->queued_start_after = start_after;
L->queued_transition_active = !start_after;
```

空层仍走既有play。构建并运行直接测试，预期API/计数/守卫可转GREEN，激活场景仍RED；记录实际结果。

- [ ] **Step 5: 帧首激活并冻结pending时钟**

在每层 `AnimationLayer *L=&state->layers[li]` 之后、既有 `had_pose` 之前加入规格中的精确条件：

```c
if (L->queued_start_after && (L->looping || L->repeat_count != 0u)) {
    L->queued_start_after = false;
    L->queued_transition_active = true;
}
```

不要改queued/tail的 `advance_time_value` 调用。pending自然保持two_active=false，激活帧才进入既有two_active及后续time/event/shaping/TRS路径；普通FIFO无repeat回退不改。

- [ ] **Step 6: focused GREEN、独立审查与提交**

```bash
cmake --build build-animation-start-after -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
./build-animation-start-after/test_animation \
  2>&1 | tee build-animation-start-after/task1-animation.log
./build-animation-start-after/test_anim_locomotion
./build-animation-start-after/test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-start-after \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
ctest --test-dir build-animation-start-after -N
```

预期animation **201/201**、locomotion **10/10**、AIM **5/5**、focused **5/5**、注册 **704**。独立reviewer检查pending计数/时钟、帧首时序、loop、激活不退回、无repeat回退、原子守卫、tail所有权、ADDITIVE与旧API兼容。修复须先重现RED。

```bash
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c
git commit -m "feat: add animation start after transition"
git rev-parse HEAD
```

### Task 2: 十类变异、第104行合同与当前文档

**Files:**
- Modify: `engine/tests/test_status_ledger.py:154-164`
- Modify: File Map列出的八份当前文档与本规格
- Evidence only: `build-animation-start-after/task2-mutations/`

**Interfaces:**
- Consumes: Task 1生产SHA、201/201和focused5/5。
- Produces: `CRY-ANIM-START-AFTER-001`、第104个delivered；14 open、32 kept、9 documents不变。

- [ ] **Step 1: 十类变异分别RED并恢复**

每轮只改一个概念缺陷，保存diff、直接/CTest输出与状态、命名目标RED/PASS、四文件SHA恢复：

1. repeat count永不激活；另一轮在本帧刚形成count时提前激活。
2. pending期间推进后继time/priority/event。
3. loop前项仍等待。
4. 激活后清count导致重新pending。
5. 无repeat非循环回退被堵死。
6. pending漏计queue_count或错计active_count。
7. pending未纳入普通FIFO/fade/mode/crossfade/重复入队守卫；必要时分轮覆盖独立入口。
8. play/stop/locomotion漏清pending。
9. start-after错误追加活动tail或改变旧无delay入口。
10. ADDITIVE激活未走neutral-seed或shaping。

每轮构建animation/locomotion/AIM并运行三项CTest；有效轮应build成功、animation目标RED、CTest exit8，locomotion/AIM保持通过。编译失败、错误fixture、陈旧binary、崩溃或任意失败不计证据。恢复后四文件与Task 1一致，直接 **201/10/5**、focused5/5。记录天然不敏感PASS，不用任意失败代替目标RED。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA=$(git log -1 --format='%H' \
  --grep='^feat: add animation start after transition$')
TASK1_SHA8=$(printf '%s' "$TASK1_SHA" | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容动画start-after后继激活'),\n" "$TASK1_SHA8"
```

把真实输出加入 `DELIVERED` 末尾，在文档行尚未加入时运行：

```bash
set -o pipefail
python3 engine/tests/test_status_ledger.py \
  2>&1 | tee build-animation-start-after/task2-ledger-red.log
```

预期exit1、唯一finding缺第104行，输出 **103 delivered + 14 open + 32 kept + 9 documents + 1 finding**。新行anchor为 `engine/src/animation/animation.c` 的 `L->queued_start_after &&`，验证首次引入：

```bash
git log --reverse --format='%H %s' -S'L->queued_start_after &&' \
  -- engine/src/animation/animation.c
```

- [ ] **Step 3: 文档与合同GREEN**

用同一真实SHA生成交付行：

```bash
printf '| Cry兼容动画start-after后继激活 | `%s` | `engine/src/animation/animation.c` | `L->queued_start_after &&` | `test_animation` |\n' "$TASK1_SHA8"
```

新增 `CRY-ANIM-START-AFTER-001`，只写source-derived + unit/CTest。八份当前文档和规格一致记录：pending API/计数、冻结clock、下一次evaluate激活、loop防卡死、激活不退回、无repeat首项回退、冲突与清理、公开布局整体重编译、六项测试与变异证据。当前边界把start-after拆为“内联后继已交付；tail/通用flags仍开放”，日期历史不改写。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**。独立审查后提交：

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md \
  docs/superpowers/specs/2026-12-31-animation-start-after-design.md
git commit -m "docs: record animation start after"
```

### Task 3: 完整门禁、whole-branch审查与远端交付

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-31-animation-start-after-design.md`
- Modify only after a new RED if review finds a defect: Task 1生产/测试

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-start-after-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-start-after-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-start-after-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-start-after-asan/test_animation
./build-start-after-asan/test_anim_locomotion
./build-start-after-asan/test_anim_aim

cmake -S engine -B build-start-after-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-start-after-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-start-after-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期ASan+UBSan+显式LSan **5/5**、TSan **3/3**、直接 **201/10/5**，无诊断且不关闭LSan。保存实际Clang版本、日志和耗时。

- [ ] **Step 2: 默认all、未过滤704、37 fuzz与七项合同**

```bash
cmake --build build-animation-start-after -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-start-after \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-start-after-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-start-after-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-start-after-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-start-after \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期普通 **704 = 700 PASS + 4 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**；只记录真实结果，失败先归因修复再重跑。

- [ ] **Step 3: whole-branch审查与验证提交**

独立reviewer比较功能基线与HEAD，核对规格、六项测试、pending时序、所有守卫/清理、公开布局、变异和104行台账。Critical/Important先补RED再修复与范围化复审，并重跑受影响门禁。无未解决阻断项后，将实际本地结果和审查结论写入三份结果文档：

```bash
git add docs/Implementation_Status.md docs/cross_engine/cryengine_parity_status.md \
  docs/superpowers/specs/2026-12-31-animation-start-after-design.md
git commit -m "docs: record animation start after validation"
```

- [ ] **Step 4: 最终HEAD archive/clean**

先确认 `build-start-after-archive-src`、`build-start-after-archive`、`build-start-after-clean-src` 不存在；只使用本任务新建目录：

```bash
mkdir -p build-start-after-archive-src
git archive HEAD | tar -x -C build-start-after-archive-src
test ! -e build-start-after-archive-src/.git
cmake -S build-start-after-archive-src/engine -B build-start-after-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-start-after-archive -j2 --target core_app
ctest --test-dir build-start-after-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-start-after "$PWD" build-start-after-clean-src
test "$(git -C build-start-after-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-start-after-clean-src/engine -B build-start-after-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-start-after-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-start-after-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive注册0不记PASS，clean必须2/2且完整HEAD一致。保存证据后仅删除三个已证明由本任务创建的目录。

- [ ] **Step 5: master集成复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

可fast-forward时：

```bash
git merge --ff-only animation-start-after
cmake --build build-aoi-net -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-aoi-net \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion|test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
./build-aoi-net/test_animation
./build-aoi-net/test_anim_locomotion
./build-aoi-net/test_anim_aim
git push origin master
test "$(git ls-remote origin refs/heads/master | cut -f1)" = "$(git rev-parse HEAD)"
```

预期 **12/12** 和直接 **201/10/5**。远端已前进则普通merge并保留双方提交，禁止强推。

- [ ] **Step 6: 实际远端收据、复验与清理**

按实际run/job/step记录主CI、Windows、Proton、Snowflake、QUIC和GPU边界；不把queued/in-progress/cancelled/skipped/not-triggered写成PASS。收据提交后feature七项合同7/7，master fast-forward并独立复验，再普通推送和ls-remote核对。不循环等待或追加收据提交自身CI。

最终任务审查通过后，只清理本切片SDD、工作树和已合并分支，保留 `.worktrees/brwd-world-identity-production`、`.worktrees/cryengine-behavior-parity`、`.worktrees/cryengine-projectile-remote`。tail/通用flags、start-at-keytime、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity继续开放，长期goal不complete。
