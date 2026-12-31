# Animation Repeat-Last-Key Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为当前动画交付默认关闭的 repeat-last-key，正反向保持首/尾 key 并锁存 count，loop 优先，且与 FIFO、fade-out、活动 transition、crossfade 和 locomotion 正确组合。

**Architecture:** 在公开 `AnimationLayer` 尾部增加逐层配置和当前项 0/1 计数，复用现有时间推进、事件与采样，只门控“结束移除”，不阻挡 fade/weight 移除。普通队列元数据和八项活动算法不变；新当前与替换路径统一清计数。

**Tech Stack:** C11、公开 C API、现有 C test harness、CTest/CMake、Clang ASan/UBSan/LSan/TSan、Python 状态台账、Mermaid 设计文档。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-31-animation-repeat-last-key-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 工作目录只使用 `/home/timeshift/opensource/break/.worktrees/animation-repeat-last-key`，分支 `animation-repeat-last-key`；功能基线 `048c6571f506c1c9d17fe0550c0a764b06cafb52`，设计提交 `c7df9bf0` 和自审修正 `37091406`。
- 已实测基线：focused **5/5（0.04秒）**、animation **188/188**、locomotion **10/10**、AIM **5/5**、CTest 注册 **704**。原始日志在 `build-animation-repeat-last-key/baseline-*.log`，不得重复跑基线冒充新证据。
- Snowflake 只用 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不得修改；QNX 暂停且不读取 `qnx.txt`、连接信息或凭据。
- `AnimationLayer` 尾部新增 `bool repeat_last_key; u32 repeat_count;`，公开布局变化要求树内和外部调用方整体重编译；`AnimQueuedClip` 不变，不新增动态所有权。
- 新增 `bool anim_layer_set_repeat_last_key(AnimBlendState *, u32, bool)`。NULL/越界原子拒绝；有效 setter 保存逐层配置并清 count。初始化默认 false/0，play/stop/提升/crossfade/locomotion 保留配置但按合同清 count。
- 非循环正 duration 下，只有严格越过尾端或首端才锁存 count=1；恰好到端点先 clamp 且 count=0，下一次同向推进才置1。loop 原 modulo/event 不变并清 count；非正 duration、缺失 clip、零 speed/dt 不虚构 repeat。
- repeat 只挡旧结束移除，不挡 fade-out 到零或 `transition_weight<=0`。普通 FIFO 到尾保留当前与后继；关闭配置后恢复旧提升。不得改变 start-after、deferred queue、独立 per-animation flags 或 Cry 自动 flags 默认策略，这些仍开放。
- 保留 `engine/tests/test_animation.c` 的 `g_clips[9]`（基层 clip0 加 additive clip1–8），不得回退为8或覆盖既有 fixture；新用例复用 clip0/1并逐个重新初始化。
- 新用例只加入现有 `test_animation`，CTest 注册704不变；Task 1增加四项，Task 2增加三项，若无其他变化最终直接 animation **195/195**。只记录实际输出。
- 每个生产任务由 fresh implementer 执行、独立 reviewer 审查；Critical/Important 先补 RED 再修复和范围化复审。最终还需 whole-branch 审查。
- 不 reset/rebase 已推送历史，不强推；master 远端前进时普通集成并保留他人提交。推送后必须用 `ls-remote` 核对完整 SHA。
- 完整门禁和证据口径见 Task 4；skip/cancelled/pending/not triggered 不是 PASS，WARP/Proton/lavapipe 不是物理真实 GPU，长期 goal 不因本切片 complete。

## File Map

- `engine/src/animation/animation.h`：公开层状态与 setter 声明。
- `engine/src/animation/animation.c`：当前时间边界、count 生命周期、FIFO/transition/fade 门控。
- `engine/src/animation/anim_locomotion.c`：两个被覆盖层的 count 重置。
- `engine/tests/test_animation.c`：七项新回归、API 原子性、姿态/事件和队列组合。
- `engine/tests/test_status_ledger.py`：新增第103项合同要求。
- `docs/cross_engine/cryengine_parity_status.md`、`docs/design/animation_extended.md`、`docs/design/core_style_runtime.md`、`docs/design/core_app_integration.md`、`docs/design/cryengine_parity.md`、`docs/cross_engine/missing_capabilities.md`、`docs/Engine_Modules.md`、`docs/Implementation_Status.md`：当前交付事实和开放边界；日期历史保持原文。
- `docs/superpowers/specs/2026-12-31-animation-repeat-last-key-design.md`：只追加实际实施、验证与远端状态。

---

### Task 1: 当前项 repeat 状态、正反向边界与生命周期

**Files:**
- Modify: `engine/src/animation/animation.h:43-70,120-149`
- Modify: `engine/src/animation/animation.c:212-236,531-543,588-627,640-657,1600-1615`
- Modify: `engine/src/animation/anim_locomotion.c:64-103`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Produces: `AnimationLayer.repeat_last_key`、`AnimationLayer.repeat_count`、`anim_layer_set_repeat_last_key`；当前层正反向锁存和 loop 优先。
- Consumes: 既有 `play_current`、`advance_time_value`、`advance_layer_time`、`anim_crossfade`、`anim_loco1d_apply`、`init_translation_clip`、`test_event_cb`。
- Later tasks rely on: repeat 配置在提升后保留，新当前 count=0；Task 2 只添加移除门控，不改变本任务时间和生命周期。

- [ ] **Step 1: 核对基线证据与固定依赖，不重复基线测试**

```bash
test "$(git rev-parse HEAD)" = "$(git rev-parse animation-repeat-last-key)"
git merge-base --is-ancestor 048c6571f506c1c9d17fe0550c0a764b06cafb52 HEAD
for f in baseline-configure.log baseline-build.log baseline-focused.log \
         baseline-animation.log baseline-locomotion.log baseline-aim.log baseline-register.log; do
  test -s "build-animation-repeat-last-key/$f"
done
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  c72c6285fac34bd0e0f5c5086a1eb0468156d53d
```

基线摘要必须对应 focused 5/5、188/188、10/10、5/5、704；缺失或不符先报告，不改日志。

- [ ] **Step 2: 写 API、正向、反向/loop 与生命周期 RED**

在现有测试定义之后、`TEST_MAIN_BEGIN` 之前插入四项，并注册：

```c
RUN_TEST(animation_repeat_last_key_api_defaults_and_atomic_validation);
RUN_TEST(animation_repeat_last_key_forward_hold_pose_event_and_replay);
RUN_TEST(animation_repeat_last_key_reverse_hold_and_loop_precedence);
RUN_TEST(animation_repeat_last_key_play_stop_crossfade_and_locomotion_reset);
```

API 测试遍历层0–15，初始均 false/0；有效设置 true 后配置为 true，手工置 count=1 再设置 false 必须清0，且其他层不变。保存无动态 tail 的完整 state，分别断言：

```c
ASSERT_FALSE(anim_layer_set_repeat_last_key(NULL, 0u, true));
ASSERT_FALSE(anim_layer_set_repeat_last_key(&st, ANIM_MAX_LAYERS, true));
ASSERT_FALSE(anim_layer_set_repeat_last_key(&st, ANIM_MAX_LAYERS + 1u, true));
ASSERT_FALSE(anim_layer_set_repeat_last_key(&st, UINT32_MAX, true));
ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
```

正向测试用 `init_translation_clip(&g_clips[0], 0u, 1.0f, 0,0,0, 10,0,0)`，加 `repeat_end@1.0`，层0非循环 speed1、repeat=true，使用已有 `g_evt_count/g_evt_name/test_event_cb`：

```c
anim_blend_evaluate(&st, 1.25f, g_clips, 1u);
ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
ASSERT_EQ(st.layers[0].repeat_count, 1u);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 10.0f, 1e-6f);
ASSERT_EQ(g_evt_count, 1);
anim_blend_evaluate(&st, 0.25f, g_clips, 1u);
ASSERT_EQ(g_evt_count, 1);
ASSERT_EQ(st.layers[0].repeat_count, 1u);
anim_layer_play(&st, 0u, 0u, 1.0f, false);
ASSERT_EQ(st.layers[0].repeat_count, 0u);
ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
```

反向/loop 测试从 time=.25、speed=-1、非循环开始，dt=.5 后 time=0/count=1/位置0。然后把同一层 `looping=true` 保留 count=1，分别用 dt=-1 和 +1 验证原绕回、尾端事件次数和每次 count=0；不得通过重新 play 掩盖 loop 清 count。

生命周期测试分别建立独立子场景，避免早期断言掩盖其余路径：repeat 边界后 play 清0且配置保留；再次到边界后 stop 清0且配置保留；instant crossfade 提交后清0；gradual crossfade 完成后清0；层0 gradual fade 尚未完成时对层1调用 crossfade，既有“提交另一层旧 fade”路径也清0。locomotion 使用：

```c
AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
AnimLoco1D loco;
ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
for (u32 layer = 0u; layer < 2u; ++layer) {
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, true));
    st.layers[layer].repeat_count = 1u;
}
anim_loco1d_apply(&loco, &st, 2.0f);
for (u32 layer = 0u; layer < 2u; ++layer) {
    ASSERT_EQ(st.layers[layer].repeat_count, 0u);
    ASSERT_TRUE(st.layers[layer].repeat_last_key);
}
```

- [ ] **Step 3: 构建并取得编译 RED**

```bash
set -o pipefail
cmake --build build-animation-repeat-last-key -j2 --target test_animation \
  2>&1 | tee build-animation-repeat-last-key/task1-compile-red.log
```

预期失败：缺 `AnimationLayer` 两个成员和 `anim_layer_set_repeat_last_key` 声明/定义。不得先加 stub 让行为 RED 消失。

- [ ] **Step 4: 加公开合同与非时间生命周期最小实现**

在 `AnimationLayer` 尾部加入两个字段，在 layer setter 区域声明并实现：

```c
bool anim_layer_set_repeat_last_key(AnimBlendState *state,
                                    u32 layer, bool enabled) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    state->layers[layer].repeat_last_key = enabled;
    state->layers[layer].repeat_count = 0u;
    return true;
}
```

`play_current`、`anim_layer_stop` 清 count 但不清配置。以下三个 clip 提交点也清 count：instant crossfade 的 `L->clip_index=new_clip`、覆盖另一层旧 crossfade 的 `prev->clip_index=to_clip`、fade_done 的 `L->clip_index=to_clip`。`anim_loco1d_apply` 对 primary/secondary 清 count，保留配置和动态 tail 所有权。

重跑直接 `test_animation`，预期 API 与部分生命周期转 GREEN，正向/反向/loop 仍行为 RED；记录实际失败，不用编译通过充当行为证据。

- [ ] **Step 5: 实现当前项严格边界与 loop 优先**

只改当前层 wrapper，所有 queued/tail 仍调用原 `advance_time_value`：

```c
static void advance_layer_time(AnimationLayer *L, f32 dt, f32 duration) {
    f32 previous = L->time;
    f32 delta = dt * L->speed;
    f32 unclamped = previous + delta;
    advance_time_value(&L->time, L->speed, L->looping, dt, duration);
    if (L->looping) {
        L->repeat_count = 0u;
    } else if (L->repeat_last_key && duration > 0.0f) {
        if ((delta > 0.0f && unclamped > duration) ||
            (delta < 0.0f && unclamped < 0.0f)) {
            L->repeat_count = 1u;
        }
    }
}
```

clamp 和事件仍由原 helper/调用点负责；本任务不改普通 FIFO 或 transition 完成条件。

- [ ] **Step 6: 跑 GREEN、focused 与独立审查**

```bash
cmake --build build-animation-repeat-last-key -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
./build-animation-repeat-last-key/test_animation \
  2>&1 | tee build-animation-repeat-last-key/task1-animation.log
./build-animation-repeat-last-key/test_anim_locomotion
./build-animation-repeat-last-key/test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-repeat-last-key \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
```

预期 animation **192/192**、focused **5/5**、locomotion **10/10**、AIM **5/5**；只记录实际结果。独立 reviewer 核对公开布局、非法输入原子性、严格越界、loop、所有替换/移除路径、事件不重复和旧 golden。修复必须重复相应 RED/GREEN。

- [ ] **Step 7: 提交当前项能力**

```bash
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c
git commit -m "feat: add animation repeat last key state"
git rev-parse HEAD
```

### Task 2: FIFO、fade-out、活动 transition 与精确边界组合

**Files:**
- Modify: `engine/src/animation/animation.c:1000-1122,1261-1274,1586-1597`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: Task 1 的 `repeat_last_key/repeat_count`、当前项时间锁存与 `play_current` 重置。
- Produces: repeat 当前不被旧结束条件提升；fade/weight 移除保持；后续 start-after 可读取当前 count，但本任务不实现 start-after。

- [ ] **Step 1: 写 FIFO/fade、transition、精确端点/零时长 RED**

新增并注册：

```c
RUN_TEST(animation_repeat_last_key_fifo_hold_and_fadeout_release);
RUN_TEST(animation_repeat_last_key_transition_end_and_zero_weight_release);
RUN_TEST(animation_repeat_last_key_exact_end_and_zero_duration_compatibility);
```

FIFO 子场景：层1普通 queue clip0→clip1，repeat=true，dt=1 恰好到尾时 current 仍为0、count=0、queue_count=2；再 dt=.25 后 time=1/count=1且内联/tail不变。把 layer weight=0 再推进，repeat 仍不按结束提升；恢复 weight，setter(false) 清 count，下一帧按旧规则提升 clip1且 count=0。

fade-out 子场景分别验证：

- repeat 当前有待播 clip1，fade-out duration1，dt=1.25 后仍提升 clip1，新当前 count=0、配置保留。
- repeat 当前无待播，fade-out 到零后 weight=0、count=0、active=false，下一帧不复活且旧 time 冻结。

transition 子场景：层1 clip0 speed1非循环+repeat，活动第二项 clip1 speed=.5、loop=true、trans_time=4。dt=1 后旧项到尾但 active_count=2/current0/count0；再 dt=.25 后旧项 count1、第二项 time=.625，仍不提前提升；再 dt=2.75 使 priority=1/weight0，必须提升，current1、speed.5、loop=true、time=0、count=0、active_count=1。

精确边界/兼容子场景必须断言：

```c
anim_blend_evaluate(&st, 1.0f, g_clips, 1u);
ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
ASSERT_EQ(st.layers[0].repeat_count, 0u);
anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
ASSERT_EQ(st.layers[0].repeat_count, 0u);
anim_blend_evaluate(&st, 0.01f, g_clips, 1u);
ASSERT_EQ(st.layers[0].repeat_count, 1u);
```

零 duration 和负 duration 沿用旧 time 推进但 count=0；缺失 clip 索引同样 count=0；零 speed 与零 dt 不虚构完成。测试零/负 duration 时把 layer weight=0，避免把本切片变成负时长采样修复。另建未启用 repeat 的非循环/FIFO 对照，旧 time/pose/提升和 count=0不变。

- [ ] **Step 2: 运行组合 RED**

```bash
set -o pipefail
cmake --build build-animation-repeat-last-key -j2 --target test_animation
./build-animation-repeat-last-key/test_animation \
  2>&1 | tee build-animation-repeat-last-key/task2-combination-red.log
```

预期普通 FIFO 和 transition 旧尾端仍提前提升，fade 移除后的 count 也可能残留；精确端点和零时长若首次即 GREEN，如实记录为 Task 1 已覆盖，不伪造 RED。必要时用不中断探针分别到达各子场景。

- [ ] **Step 3: 门控结束移除，保留 fade/weight 移除**

`transition_done` 只给旧尾端条件加 `!L->repeat_last_key`，weight-zero 原样保留：

```c
bool transition_done = two_active &&
    (L->transition_weight <= 0.0f ||
     (L->active && !L->looping && !L->repeat_last_key &&
      dur > 0.0f && L->time >= dur));
```

两个普通 FIFO 旧结束条件（weight-zero 分支和 visible 分支）也只在 `!L->repeat_last_key` 时按 `time>=dur` 提升。fade-out 到零且有待播的既有分支不加 repeat guard。

非基础层 inactive、blend=0、无后继的既有 weight=0 路径同时 `L->repeat_count=0u`；visible 与 no-pose 两处都处理。不得清 `repeat_last_key`，不得改 queued/tail clock、priority/shaping、additive seed 或每帧最多一次提升。

- [ ] **Step 4: 跑完整 focused GREEN**

```bash
cmake --build build-animation-repeat-last-key -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
./build-animation-repeat-last-key/test_animation \
  2>&1 | tee build-animation-repeat-last-key/task2-animation.log
./build-animation-repeat-last-key/test_anim_locomotion
./build-animation-repeat-last-key/test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-repeat-last-key \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
ctest --test-dir build-animation-repeat-last-key -N
```

预期 animation **195/195**、focused **5/5**、注册 **704**。独立 reviewer 重点检查 repeat flag 与 count 的不同用途、fade/weight 独立移除、no-pose 不复活、新当前重置和默认路径逐字兼容。

- [ ] **Step 5: 提交组合能力**

```bash
git diff --check
git add engine/src/animation/animation.c engine/tests/test_animation.c
git commit -m "feat: compose repeat last key with animation queues"
git rev-parse HEAD
```

### Task 3: 定向变异、第103行合同与当前文档

**Files:**
- Modify: `engine/tests/test_status_ledger.py:154-163`
- Modify: 上方 File Map 列出的八份当前文档
- Modify with actual local results: `docs/superpowers/specs/2026-12-31-animation-repeat-last-key-design.md`
- Evidence only, ignored: `build-animation-repeat-last-key/task3-mutations/`

**Interfaces:**
- Consumes: Task 1/2 生产提交、195/195 和 focused 5/5。
- Produces: `CRY-ANIM-REPEAT-LAST-KEY-001`、第 **103** 个 delivered；14 open、32 kept、9 documents 不变。

- [ ] **Step 1: 八类变异逐轮 RED、恢复与 hash 证明**

每轮只改一个概念缺陷，构建并运行 animation/locomotion/AIM 和三项 CTest，保存 mutant diff、直接输出、CTest 状态、目标 RED/PASS、恢复后的四文件（`animation.h`、`animation.c`、`anim_locomotion.c`、`test_animation.c`）SHA-256：

1. 去掉正向锁存。
2. 去掉反向锁存。
3. loop 被 repeat 覆盖或不再清 count。
4. 普通 FIFO 忽略 repeat；另一轮让 fade-out 被 repeat 阻挡。
5. transition 旧尾端忽略 repeat；另一轮连 transition weight=0 也阻挡。
6. 分别漏掉 play/提升、crossfade、locomotion 清 count。
7. setter 接受非法输入、写其他层或默认改为开启。
8. 用 `>=`/`<=` 在恰好端点提前置 count；另一轮对零 duration/缺失 clip 虚构 count。

若某变异对特定断言天然不敏感，记录 PASS 不变量并用同类的另一轮覆盖；崩溃、错误 fixture、陈旧 binary 不计有效证据。恢复后正式测试必须与 Task 2 diff 为0，直接 animation/locomotion/AIM 为 **195/10/5**，focused为5/5。证据保留至 whole-branch 审查结束。

- [ ] **Step 2: 合同-only RED**

取 Task 2 完整提交并缩为8位，用命令生成的真实值替换本步骤输出，加入 `DELIVERED` 末尾：

```bash
TASK2_SHA=$(git log -1 --format='%H' \
  --grep='^feat: compose repeat last key with animation queues$')
TASK2_SHA8=$(printf '%s' "$TASK2_SHA" | cut -c1-8)
test "${#TASK2_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容动画repeat-last-key'),\n" "$TASK2_SHA8"
```

新行 anchor 使用 `engine/src/animation/animation.c` 的 `!L->repeat_last_key &&`，它必须由 Task 2 首次引入：

```bash
git log --reverse --format='%H %s' -S'!L->repeat_last_key &&' \
  -- engine/src/animation/animation.c
set -o pipefail
python3 engine/tests/test_status_ledger.py \
  2>&1 | tee build-animation-repeat-last-key/task3-ledger-red.log
```

预期 exit 1，唯一 finding 是缺第103行，输出为 **102 delivered + 14 open + 32 kept + 9 documents + 1 finding**。其他 finding 先修正本切片，不改验证器放行。

- [ ] **Step 3: 当前文档与合同 GREEN**

 parity 表新增 `CRY-ANIM-REPEAT-LAST-KEY-001`，引用本规格的 Cry 行号，只写 source-derived + unit/CTest。用同一 `TASK2_SHA8` 生成并插入交付表行，不手填占位符：

```bash
printf '| Cry兼容动画repeat-last-key | `%s` | `engine/src/animation/animation.c` | `!L->repeat_last_key &&` | `test_animation` |\n' "$TASK2_SHA8"
```

八份当前文档一致记录：显式逐层 opt-in、默认false/0、正反向保持、严格越界才锁存、loop优先、FIFO保持、fade/weight移除、生命周期重置、公开布局整体重编译、七项新测试和变异范围。当前开放边界把 `repeat/start-after` 拆成“repeat-last-key 已交付、start-after 仍开放”；按日期历史保持原文，不伪称自动 flags、动态参考差分或完整 parity。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **103 rows + 0 findings**。

- [ ] **Step 4: 独立审查并提交文档**

审查变异目标、恢复 hash、当前/历史措辞、anchor 来源、公开 ABI 说明和开放边界。Critical/Important 先补 RED 再修复。

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md \
  docs/superpowers/specs/2026-12-31-animation-repeat-last-key-design.md
git commit -m "docs: record animation repeat last key"
```

### Task 4: 完整门禁、whole-branch 审查、集成与远端交付

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-31-animation-repeat-last-key-design.md`
- Modify only after a new RED if review finds a defect: Task 1/2 生产与正式测试

**Interfaces:**
- Consumes: Task 1–3 提交、103-row 合同和本地 focused/mutation 证据。
- Produces: 完整本地门禁、最终 HEAD archive/clean、独立 whole-branch 结论、master 集成复验、普通推送与真实远端收据。

- [ ] **Step 1: ASan+UBSan+显式LSan 与 TSan**

```bash
cmake -S engine -B build-rlk-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-rlk-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-rlk-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-rlk-asan/test_animation
./build-rlk-asan/test_anim_locomotion
./build-rlk-asan/test_anim_aim

cmake -S engine -B build-rlk-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-rlk-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-rlk-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期 ASan focused **5/5**、TSan **3/3**，直接 **195/10/5**，无诊断且不关闭 LSan；记录实际 Clang 版本和耗时。

- [ ] **Step 2: 默认 all、未过滤704、37 fuzz 与七项合同**

```bash
cmake --build build-animation-repeat-last-key -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-repeat-last-key \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-rlk-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-rlk-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-rlk-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-repeat-last-key \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期普通 **704 = 700 PASS + 4 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**；只记录实际输出。失败必须归因和修复后重跑，取消或 skip 不计通过。

- [ ] **Step 3: whole-branch 审查与本地验证文档**

独立 reviewer 比较 `master...HEAD`，检查规格/计划覆盖、七项测试、所有移除路径、公开布局、mutations、103-row 台账和开放边界。Critical/Important 先补 RED、修复、范围化复审，并重跑受影响的完整门禁。

将实际本地结果和审查结论追加到规格与当前状态文档，提交：

```bash
git add docs/Implementation_Status.md docs/cross_engine/cryengine_parity_status.md \
  docs/superpowers/specs/2026-12-31-animation-repeat-last-key-design.md
git commit -m "docs: record animation repeat last key validation"
```

- [ ] **Step 4: 最终 HEAD archive/clean**

```bash
mkdir -p build-rlk-archive-src
git archive HEAD | tar -x -C build-rlk-archive-src
test ! -e build-rlk-archive-src/.git
cmake -S build-rlk-archive-src/engine -B build-rlk-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-rlk-archive -j2 --target core_app
ctest --test-dir build-rlk-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-repeat-last-key \
  "$PWD" build-rlk-clean-src
test "$(git -C build-rlk-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-rlk-clean-src/engine -B build-rlk-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-rlk-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-rlk-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册0不记 PASS，clean 必须2/2；先确认三个固定目录由本任务创建，再保留日志并清理，不使用泛化删除。

- [ ] **Step 5: master 集成复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

若可 fast-forward：

```bash
git merge --ff-only animation-repeat-last-key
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

预期 focused+合同 **12/12**，直接 **195/10/5**。远端已前进则普通 merge、保留双方提交并重跑同一门禁，禁止强推。

- [ ] **Step 6: 实际远端收据、复验与清理**

按实际 run/job/step 记录主CI、Windows、Proton、Snowflake、QUIC和GPU边界；没有全绿不得写全绿，未运行不得写通过。收据提交后七项合同必须7/7，master fast-forward并复验，再普通推送和 `ls-remote` 核对。不要循环等待或追加收据提交自身CI。

只清理本切片工作树/分支，保留三个 sibling：`.worktrees/brwd-world-identity-production`、`.worktrees/cryengine-behavior-parity`、`.worktrees/cryengine-projectile-remote`。start-after、自动 flags、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整 parity 继续开放，长期 goal 不 complete。
