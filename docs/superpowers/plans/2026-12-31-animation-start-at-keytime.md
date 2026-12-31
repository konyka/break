# Animation Start-At-Keytime Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 交付当前项与第一个内联后继之间的 start-at-keytime，保留 Cry 归一化近端比较、较大步进/反向不命中和后继 keytime 起始播放位置。

**Architecture:** 在 `AnimationLayer` 尾部增加 pending flag 与归一化 keytime，公开旧 transition/start-after 通过共享实现的独立分支保持不变。帧首物化后继 keytime seek、检查前项 `atold<key && atnew>key`，命中后复用现有活动 transition；无 repeat 回退保存 seek。

**Tech Stack:** C11、公开 C API、现有 C test harness、CTest/CMake、Clang sanitizers、Python 状态台账、Mermaid 文档。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-31-animation-start-at-keytime-design.md`；Cry参考固定v3.1.2 Build 1742。
- 只在 `/home/timeshift/opensource/break/.worktrees/animation-start-at-keytime` 和分支 `animation-start-at-keytime` 工作；功能基线 `30c487f909d28e5bb51f4c62cb9c61ccd8d50b65`，设计提交 `fdbabab8`、自审修正 `d8aff549`。
- 已实测基线：focused **5/5（0.04秒）**、animation **201/201**、locomotion **10/10**、AIM **5/5**、CTest注册 **704**。日志 `build-animation-start-at-keytime/baseline-*.log`，不重复基线冒充新证据。
- Snowflake只用 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX暂停且不读取连接信息或凭据。
- 仅新增 `bool queued_start_at_keytime; f32 queued_keytime;` 与 `bool anim_layer_queue_start_at_keytime(AnimBlendState *,u32,u32,f32,bool,f32,f32)`；`AnimQueuedClip`和旧公开签名不变，布局变化要求整体重编译。
- key_time必须有限且在[0,1]；本切片要求已有当前项，空层原子拒绝，不实现空层首项keytime seek。
- pending计queue_count、不计active_count。首次evaluate起 `queued_time=key_time*queued_duration`，pending不采样/发事件，priority保持0。
- 前项只在 `atnew=L->time/current_duration`、`atold=atnew-0.000001f` 满足 `atold<key && atnew>key` 时激活。精确等于不命中；大步进已远离和反向不命中，不得改成普通区间crossing。
- keytime不依赖repeat_count或loop特例。激活后不退回；weight=0仍提升。无repeat非循环前项走既有FIFO提升且保留后继keytime time，不能从0开始。
- 两类pending互斥；pending与普通FIFO/即时transition/start-after/重复keytime/fade/mode/crossfade原子冲突，不得追加活动tail。play/stop/locomotion清flag/keytime并保留capacity/repeat配置。
- 保留 `g_clips[9]`、直接 `anim_locomotion.c` include、start-after、八项活动、ADDITIVE neutral seed和golden。不得实现tail/通用flags、idle/move、deferred queue或自动flags默认策略。
- 新增六项现有 `test_animation` 用例，CTest注册不变；若无其他变化最终直接 **207/207**。只记录实际输出。
- 每个生产任务fresh implementer + 独立reviewer；Critical/Important先补RED再修复与范围化复审。最后whole-branch审查。
- 不reset/rebase已推送历史、不强推；远端前进时普通集成。普通推送后用 `ls-remote` 核对完整SHA。skip/cancelled/pending/not triggered不是PASS，WARP/Proton/lavapipe不是物理GPU。

## File Map

- `engine/src/animation/animation.h`：pending/keytime字段和新API。
- `engine/src/animation/animation.c`：共享入队、pending守卫、帧首seek/激活、FIFO seek保留和清理。
- `engine/src/animation/anim_locomotion.c`：两层keytime清理。
- `engine/tests/test_animation.c`：六项真实行为回归。
- `engine/tests/test_status_ledger.py`：第105项合同要求。
- 当前文档：`docs/cross_engine/cryengine_parity_status.md`、`docs/design/animation_extended.md`、`docs/design/core_style_runtime.md`、`docs/design/core_app_integration.md`、`docs/design/cryengine_parity.md`、`docs/cross_engine/missing_capabilities.md`、`docs/Engine_Modules.md`、`docs/Implementation_Status.md`。
- `docs/superpowers/specs/2026-12-31-animation-start-at-keytime-design.md`：只追加实际实施、验证和远端结果。

---

### Task 1: Keytime API、近端激活、后继seek与六项回归

**Files:**
- Modify: `engine/src/animation/animation.h:43-73,123-134`
- Modify: `engine/src/animation/animation.c:135-174,272-355,357-492,1020-1060`
- Modify: `engine/src/animation/anim_locomotion.c:64-105`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: `AnimationLayer.repeat_count/repeat_last_key/queued_start_after`、共享queue_transition_impl、promote_queued、clock/event/shaping/neutral-seed。
- Produces: `queued_start_at_keytime/queued_keytime`、`anim_layer_queue_start_at_keytime`、帧首key_hit、后继keytime seek与无repeat seek保留；Task 2以此生产SHA登记第105行。

- [ ] **Step 1: 核对基线与固定依赖**

```bash
git merge-base --is-ancestor 30c487f909d28e5bb51f4c62cb9c61ccd8d50b65 HEAD
for f in baseline-configure.log baseline-build.log baseline-focused.log \
         baseline-animation.log baseline-locomotion.log baseline-aim.log baseline-register.log; do
  test -s "build-animation-start-at-keytime/$f"
done
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  c72c6285fac34bd0e0f5c5086a1eb0468156d53d
```

确认基线201/10/5、focused5/5和704，不重新执行基线。

- [ ] **Step 2: 写六项测试并取得编译RED**

在现有测试之后、`TEST_MAIN_BEGIN`之前新增并注册：

```c
RUN_TEST(animation_start_at_keytime_api_defaults_and_atomic_reject);
RUN_TEST(animation_start_at_keytime_exact_activation_seek_events_and_promote);
RUN_TEST(animation_start_at_keytime_large_step_and_reverse_do_not_activate);
RUN_TEST(animation_start_at_keytime_loop_and_zero_speed_boundaries);
RUN_TEST(animation_start_at_keytime_nonrepeat_fallback_preserves_seek);
RUN_TEST(animation_start_at_keytime_additive_and_lifecycle);
```

API测试：全部16层默认flag=false/keytime=0；空层start-at-keytime返回false且完整state不变。NULL、16、17、UINT32_MAX、keytime负数、>1、NAN/±INFINITY及非法transition_time均原子拒绝。活动transition、普通FIFO/tail、start-after、重复keytime和pending与其他入口冲突均原子拒绝；新API不得借活动tail分支接受。

主手算场景：clip0 duration2、常量位置4，当前repeat=true、speed1、非loop、time=1；clip1 duration4、位置0→8，后继非loop、trans_time=1、key=.5，添加 `pre_key@1.9` 与 `post_key@2.1`，使用已有 `g_evt_count/g_evt_name/test_event_cb`：

```c
/* time=1，归一化恰为.5 */ anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
         ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
         ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.0f, 1e-6f);
         ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
         ASSERT_EQ(g_evt_count, 0);
/* 小步走后，帧首仍是精确.5，故继续pending */ anim_blend_evaluate(&st, .000001f, g_clips, 2u);
         ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
         ASSERT_FLOAT_EQ(st.layers[0].time, 1.000001f, 1e-6f);
/* atnew=.5000005/atold=.4999995，帧首命中并推进 */ anim_blend_evaluate(&st, .25f, g_clips, 2u);
         ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
         ASSERT_TRUE(st.layers[0].queued_transition_active);
         ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.25f, 1e-6f);
         ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, .25f, 1e-6f);
         ASSERT_FLOAT_EQ(st.layers[0].transition_weight, .9f, 1e-6f);
         ASSERT_FLOAT_EQ(st.layers[0].queued_transition_weight, .1f, 1e-6f);
         ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.05f, 1e-5f);
         ASSERT_EQ(g_evt_count, 1);
         ASSERT_STR_EQ(g_evt_name, "post_key");
/* p=1，weight=0提升 */ anim_blend_evaluate(&st, .75f, g_clips, 2u);
         ASSERT_EQ(st.layers[0].clip_index, 1u);
         ASSERT_FLOAT_EQ(st.layers[0].time, 3.0f, 1e-6f);
         ASSERT_EQ(st.layers[0].repeat_count, 0u);
         ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
         ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
```

大步进子场景：duration2/key=.5、repeat=true，从time0一次dt=1.25到归一化.625，下一次dt=0仍pending/active_count1，不得按历史区间跨越激活。反向子场景从time1.5、speed=-1经过key=.5，dt=1.5到0并形成repeat_count=1，下一次dt=0仍pending，repeat_count不能替代key_hit。

loop子场景使用相同duration2/key=.5近端窗口，当前loop=true、time=1，依次dt=.000001和.25，第二次激活且repeat_count=0。零speed子场景key=0、time=0、repeat=true，多次evaluate仍pending，因为atnew>0不成立。

无repeat回退：当前duration2/repeat=false、后继duration4/key=.75，dt=2后按普通FIFO提升；新当前pending=false/time=3/count=0，下一次dt=0采样位置6，不能从0开始。保留该场景的key前事件不触发。

ADDITIVE：基层常量6，层1当前delta2/duration2/repeat=true/time=1.000001，后继常量delta4/duration4/key=.5、trans_time=1。dt=.25激活后queued time=2.25、weights=.9/.1，neutral delta=2.2、公开输出8.2。生命周期用真实普通FIFO三项先分配tail，再play清逻辑队列并建立keytime pending；play/stop/locomotion后flag=false/keytime=0、tail_count=0、pointer/capacity和repeat配置保持。保留直接locomotion include与 `g_clips[9]`。

- [ ] **Step 3: 运行编译RED**

```bash
set -o pipefail
cmake --build build-animation-start-at-keytime -j2 --target test_animation \
  2>&1 | tee build-animation-start-at-keytime/task1-compile-red.log
```

预期exit非零，缺 `queued_start_at_keytime/queued_keytime` 和新API；保存真实输出。

- [ ] **Step 4: 加公开字段、共享入队与pending守卫**

字段追加到 `AnimationLayer` 尾部并声明新API。`clear_queued`清flag/keytime，locomotion两层同样清理。`layer_has_transition`改为：

```c
return L->queued_transition_active || L->queued_start_after ||
       L->queued_start_at_keytime;
```

共享签名扩展为：

```c
static bool queue_transition_impl(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time, bool start_after,
                                  bool start_at_keytime, f32 key_time);
```

旧transition传 `false,false,0.0f`，start-after传 `true,false,0.0f`，新API传 `false,true,key_time`。统一有限校验包括key_time及[0,1]，旧wrapper的0值自然通过。计算L后、活动tail分支前加入：

```c
if (start_at_keytime && !layer_has_current(L)) return false;
if ((start_after || start_at_keytime) && L->queued_transition_active)
    return false;
```

保留旧活动tail逻辑。内联提交：

```c
L->queued_start_after = start_after;
L->queued_start_at_keytime = start_at_keytime;
L->queued_keytime = key_time;
L->queued_transition_active = !(start_after || start_at_keytime);
```

空层只有start-after沿用play；start-at-keytime已在写入前拒绝。构建并运行，预期API/守卫可GREEN，激活与seek仍RED，记录实际结果。

- [ ] **Step 5: 帧首物化seek并执行严格近端比较**

在既有start-after激活检查相邻位置、had_pose和two_active之前加入：

```c
if (L->queued_start_at_keytime) {
    const AnimClip *queued = clip_at(clips, clip_count, L->queued_clip_index);
    if (queued && queued->duration > 0.0f)
        L->queued_time = L->queued_keytime * queued->duration;
    const AnimClip *current = clip_at(clips, clip_count, L->clip_index);
    if (current && current->duration > 0.0f) {
        f32 atnew = L->time / current->duration;
        f32 atold = atnew - 0.000001f;
        if (atold < L->queued_keytime && atnew > L->queued_keytime) {
            L->queued_start_at_keytime = false;
            L->queued_transition_active = true;
        }
    }
}
```

不得改用 `m_fAnimTimePrev` 等价物、普通区间crossing、>=/<=或key_passed公开计数器。pending保持two_active=false；命中后本帧进入既有活动路径。

- [ ] **Step 6: 无repeat FIFO提升保留keytime seek**

在 `promote_queued` 入口保存：

```c
bool start_at_keytime = L->queued_start_at_keytime;
f32 start_time = L->queued_time;
```

只在plain-FIFO最终 `play_current` 后执行：

```c
if (start_at_keytime) L->time = start_time;
```

活动transition两个分支在激活后flag已为false，不改变其既有queued_time保存。公开play/stop走clear_queued，不恢复seek。普通start-after回退保持time0。

- [ ] **Step 7: focused GREEN、独立审查与提交**

```bash
cmake --build build-animation-start-at-keytime -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
./build-animation-start-at-keytime/test_animation \
  2>&1 | tee build-animation-start-at-keytime/task1-animation.log
./build-animation-start-at-keytime/test_anim_locomotion
./build-animation-start-at-keytime/test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-start-at-keytime \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
ctest --test-dir build-animation-start-at-keytime -N
```

预期animation **207/207**、focused **5/5**、locomotion **10/10**、AIM **5/5**、注册 **704**。独立reviewer重点检查归一化近端比较、大步进/反向不命中、后继seek与key前后事件、无repeat time3回退、原子守卫、旧API和ADDITIVE。

```bash
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c
git commit -m "feat: add animation start at keytime"
git rev-parse HEAD
```

### Task 2: 十类变异、第105行合同与当前文档

**Files:**
- Modify: `engine/tests/test_status_ledger.py:158-168`
- Modify: File Map列出的八份当前文档与本规格
- Evidence only: `build-animation-start-at-keytime/task2-mutations/`

**Interfaces:**
- Consumes: Task 1生产SHA、207/207、focused5/5。
- Produces: `CRY-ANIM-START-AT-KEYTIME-001`、第105个delivered；14 open、32 kept、9 documents不变。

- [ ] **Step 1: 十类变异分别RED并恢复**

每轮只改一个概念缺陷，保存diff、直接/CTest输出和状态、目标RED/PASS、四文件hash：

1. 近端永不激活；另一轮在atnew==key时提前激活。
2. 改普通区间crossing，使大步进或反向错误激活。
3. 漏归一化duration或后继seek，使time/姿态错误。
4. pending/key前事件误触发或key后事件遗漏。
5. 无repeat回退被堵死或time从0开始。
6. pending计数错误、冲突守卫或活动tail拒绝缺失。
7. play/stop/locomotion漏清flag/keytime。
8. 改变start-after、旧无delay或两类pending互斥。
9. loop被错误禁止或零speed被伪造激活。
10. ADDITIVE未走neutral-seed或shaping。

每轮build成功、animation命名目标RED、三项CTest exit8，locomotion/AIM保持通过；编译错误、错误fixture、陈旧binary、崩溃或任意失败不计证据。恢复后四文件与Task 1一致，直接 **207/10/5**、focused5/5。天然不敏感项单列PASS。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA=$(git log -1 --format='%H' --grep='^feat: add animation start at keytime$')
TASK1_SHA8=$(printf '%s' "$TASK1_SHA" | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容动画start-at-keytime后继激活'),\n" "$TASK1_SHA8"
```

将真实tuple加入DELIVERED后、文档行尚未加入时：

```bash
set -o pipefail
python3 engine/tests/test_status_ledger.py \
  2>&1 | tee build-animation-start-at-keytime/task2-ledger-red.log
```

预期exit1、唯一finding缺第105行，输出 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**。anchor使用 `engine/src/animation/animation.c` 的 `if (L->queued_start_at_keytime) {`：

```bash
git log --reverse --format='%H %s' -S'if (L->queued_start_at_keytime) {' \
  -- engine/src/animation/animation.c
```

- [ ] **Step 3: 文档与合同GREEN**

```bash
printf '| Cry兼容动画start-at-keytime后继激活 | `%s` | `engine/src/animation/animation.c` | `if (L->queued_start_at_keytime) {` | `test_animation` |\n' "$TASK1_SHA8"
```

新增 `CRY-ANIM-START-AT-KEYTIME-001`，只写source-derived + unit/CTest。八份当前文档与规格一致记录：归一化近端比较、精确等于/大步进/反向不命中、后继keytime seek与事件、无repeat time3回退、pending冲突/清理、公开布局整体重编译、六项测试和变异范围。当前边界明确“内联keytime已交付；空层首项seek、tail/通用flags仍开放”，历史原文不改。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**。独立审查后提交：

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md \
  docs/superpowers/specs/2026-12-31-animation-start-at-keytime-design.md
git commit -m "docs: record animation start at keytime"
```

### Task 3: 完整门禁、whole-branch审查与远端交付

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-31-animation-start-at-keytime-design.md`
- Modify only after a new RED if review finds a defect: Task 1生产/测试

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-keytime-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-keytime-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-keytime-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-keytime-asan/test_animation
./build-keytime-asan/test_anim_locomotion
./build-keytime-asan/test_anim_aim

cmake -S engine -B build-keytime-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-keytime-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-keytime-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期ASan+UBSan+显式LSan **5/5**、TSan **3/3**、直接 **207/10/5**，无诊断且不关闭LSan。

- [ ] **Step 2: 默认all、未过滤704、37 fuzz与七项合同**

```bash
cmake --build build-animation-start-at-keytime -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-start-at-keytime \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-keytime-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-keytime-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-keytime-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-start-at-keytime \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期普通 **704 = 700 PASS + 4 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**；只记录实际结果。

- [ ] **Step 3: whole-branch审查与验证提交**

独立reviewer比较功能基线与HEAD，核对规格、近端比较、后继seek、大步进/反向边界、FIFO time3回退、六项测试、变异和105行台账。Critical/Important先补RED再修复与范围化复审，并重跑受影响门禁。无阻断项后，将实际本地结果和审查结论写入三份结果文档：

```bash
git add docs/Implementation_Status.md docs/cross_engine/cryengine_parity_status.md \
  docs/superpowers/specs/2026-12-31-animation-start-at-keytime-design.md
git commit -m "docs: record animation start at keytime validation"
```

- [ ] **Step 4: 最终HEAD archive/clean**

先确认三个固定目录不存在，只使用本任务新建目录：

```bash
mkdir -p build-keytime-archive-src
git archive HEAD | tar -x -C build-keytime-archive-src
test ! -e build-keytime-archive-src/.git
cmake -S build-keytime-archive-src/engine -B build-keytime-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-keytime-archive -j2 --target core_app
ctest --test-dir build-keytime-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-start-at-keytime "$PWD" build-keytime-clean-src
test "$(git -C build-keytime-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-keytime-clean-src/engine -B build-keytime-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-keytime-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-keytime-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive注册0不记PASS，clean必须2/2且HEAD一致。保留证据后仅删除三个已证明由本任务创建的目录。

- [ ] **Step 5: master集成复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

可fast-forward时：

```bash
git merge --ff-only animation-start-at-keytime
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

预期 **12/12** 和直接 **207/10/5**。远端前进则普通merge保留双方提交，禁止强推。

- [ ] **Step 6: 实际远端收据、复验与清理**

按实际run/job/step记录主CI、Windows、Proton、Snowflake、QUIC和GPU边界，不把queued/in-progress/cancelled/skipped/not-triggered写成PASS。收据提交后feature七项合同7/7，master fast-forward并独立复验，再普通推送和ls-remote核对。不循环等待或追加收据提交自身CI。

最终任务审查通过后，只清理本切片SDD、工作树和已合并分支，保留 `.worktrees/brwd-world-identity-production`、`.worktrees/cryengine-behavior-parity`、`.worktrees/cryengine-projectile-remote`。空层首项keytime seek、tail/通用flags、idle/move、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity继续开放，长期goal不complete。
