# Animation Initial Keytime Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让现有 start-at-keytime API 在空层创建立即 active 的首项，并在第一次 evaluate 从 keytime*duration 采样、事件和继续播放，且所有后续生命周期正确清理。

**Architecture:** 在 `AnimationLayer` 尾部增加独立的 `initial_keytime_pending/initial_keytime`，与 queued pending 完全分离。空层先复用 play 再设置 initial 状态；首次 evaluate 物化并消费，play/stop/crossfade commit/locomotion 负责重置。

**Tech Stack:** C11、公开 C API、现有 C test harness、CTest/CMake、Clang sanitizers、Python 状态台账、Mermaid 文档。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-31-animation-initial-keytime-design.md`；Cry参考固定v3.1.2 Build 1742。
- 只在 `/home/timeshift/opensource/break/.worktrees/animation-initial-keytime` 和分支 `animation-initial-keytime` 工作；功能基线 `6149cd11aa89777a39dcb1085e065cb7a2e136d7`，设计提交 `ca33c33f`。
- 已实测基线：focused **5/5（0.04秒）**、animation **207/207**、locomotion **10/10**、AIM **5/5**、CTest注册 **704**。日志 `build-animation-initial-keytime/baseline-*.log`，不重复基线冒充新证据。
- Snowflake只用 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX暂停且不读取连接信息或凭据。
- 仅新增 `bool initial_keytime_pending; f32 initial_keytime;`，不新增公开函数。`AnimQueuedClip`和旧签名不变，公开布局变化要求整体重编译。
- 空层start-at-keytime立即active、has_queued=false、queue/active count=1；不是queued pending，也不进入 `layer_has_transition`。
- 第一次evaluate物化 `time=initial_keytime*duration` 并立即清flag/value；缺失或duration<=0保持time=0并消费，后续evaluate不得再次seek。
- `prev_time` 在物化后取得：dt=0只采样key位置，不伪造pre-key事件；正dt只触发实际跨过的key后事件。
- 非空keytime仍走queued字段和原严格近端比较；start-after和无delay首项保持initial=false/0。
- play_current/stop/instant crossfade/fade_done/跨层旧fade提交/locomotion清initial状态；from clip在crossfade提交前仍可物化。
- 保留 `g_clips[9]`、直接locomotion include、tail capacity/repeat配置、非空keytime seek和FIFO time3回退、ADDITIVE neutral seed和golden。不得实现tail/通用flags、deferred queue或自动flags默认策略。
- 新增四项现有 `test_animation` 用例，CTest注册不变；若无其他变化最终直接 **211/211**。只记录实际输出。
- 每个生产任务fresh implementer + 独立reviewer；Critical/Important先补RED再修复与范围化复审。最后whole-branch审查。
- 不reset/rebase已推送历史、不强推；远端前进时普通集成。普通推送后用 `ls-remote` 核对完整SHA。skip/cancelled/pending/not triggered不是PASS，WARP/Proton/lavapipe不是物理GPU。

## File Map

- `engine/src/animation/animation.h`：initial字段。
- `engine/src/animation/animation.c`：空层接受、首次物化与生命周期清理。
- `engine/src/animation/anim_locomotion.c`：两层initial清理。
- `engine/tests/test_animation.c`：四项真实行为回归。
- `engine/tests/test_status_ledger.py`：第106项合同要求。
- 当前文档：`docs/cross_engine/cryengine_parity_status.md`、`docs/design/animation_extended.md`、`docs/design/core_style_runtime.md`、`docs/design/core_app_integration.md`、`docs/design/cryengine_parity.md`、`docs/cross_engine/missing_capabilities.md`、`docs/Engine_Modules.md`、`docs/Implementation_Status.md`。
- `docs/superpowers/specs/2026-12-31-animation-initial-keytime-design.md`：只追加实际实施、验证和远端结果。

---

### Task 1: Initial字段、空层接受、首次物化与四项回归

**Files:**
- Modify: `engine/src/animation/animation.h:43-75`
- Modify: `engine/src/animation/animation.c:220-340,580-679,1036-1085,1684-1699`
- Modify: `engine/src/animation/anim_locomotion.c:64-111`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: 现有queue_transition_impl、play_current、queued keytime/start-after、crossfade/locomotion清理和clip采样/事件。
- Produces: `initial_keytime_pending/initial_keytime`、空层首项active与首次seek；Task 2以此生产SHA登记第106行。

- [ ] **Step 1: 核对基线与固定依赖**

```bash
git merge-base --is-ancestor 6149cd11aa89777a39dcb1085e065cb7a2e136d7 HEAD
for f in baseline-configure.log baseline-build.log baseline-focused.log \
         baseline-animation.log baseline-locomotion.log baseline-aim.log baseline-register.log; do
  test -s "build-animation-initial-keytime/$f"
done
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  c72c6285fac34bd0e0f5c5086a1eb0468156d53d
```

确认基线207/10/5、focused5/5和704，不重新执行基线。

- [ ] **Step 2: 写四项测试并取得编译RED**

在现有测试之后、`TEST_MAIN_BEGIN`之前新增并注册：

```c
RUN_TEST(animation_initial_keytime_empty_seek_pose_events_and_consumption);
RUN_TEST(animation_initial_keytime_zero_one_invalid_and_additive);
RUN_TEST(animation_initial_keytime_lifecycle_reset);
RUN_TEST(animation_initial_keytime_existing_pending_and_atomic_compatibility);
```

主场景：clip0 duration4、位置0→8，添加 `pre_key@1.9` 和 `post_key@2.1`，空层调用start-at-keytime(key=.5)：

```c
ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f, false, 1.0f, .5f));
ASSERT_TRUE(st.layers[0].active);
ASSERT_FALSE(st.layers[0].has_queued_clip);
ASSERT_TRUE(st.layers[0].initial_keytime_pending);
ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, .5f, 0.0f);
ASSERT_EQ(anim_layer_queue_count(&st, 0u), 1u);
ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
ASSERT_FALSE(st.layers[0].initial_keytime_pending);
ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
ASSERT_FLOAT_EQ(st.layers[0].time, 2.0f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
ASSERT_EQ(g_evt_count, 0);
anim_blend_evaluate(&st, .25f, g_clips, 1u);
ASSERT_FLOAT_EQ(st.layers[0].time, 2.25f, 1e-6f);
ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.5f, 1e-6f);
ASSERT_EQ(g_evt_count, 1);
ASSERT_STR_EQ(g_evt_name, "post_key");
anim_blend_evaluate(&st, .75f, g_clips, 1u);
ASSERT_FLOAT_EQ(st.layers[0].time, 3.0f, 1e-6f);
ASSERT_EQ(g_evt_count, 1);
```

边界场景：key=0首次time=0并清pending；key=1首次time=duration。对duration4的非循环首项，首次dt=0必须满足 `time==4 && repeat_count==0` 且尾端事件不重复，下一次同向正dt才满足 `time==4 && repeat_count==1`，不得因初始seek本身伪造越界。clip_index=99的缺失clip与duration0在首次evaluate均清pending/time=0。非法层、keytime负数/>1/NaN/±Inf和非法transition_time继续完整state原子拒绝。

ADDITIVE场景：基层clip0常量6，空层1建立clip1 delta0→4/duration4/key=.5、ADDITIVE mode，首次dt=0后time=2、公开输出8、active_count=1、has_queued=false。后续dt只从该位置推进，不重新seek。

生命周期测试分别在未物化initial pending下执行公开play、stop、instant crossfade、gradual fade_done、跨层旧fade提交和locomotion两层覆盖，断言flag/value清零；另验证crossfade提交前from clip仍能物化，tail pointer/capacity和repeat配置保持。保留直接locomotion include与 `g_clips[9]`。

兼容场景：已有当前项调用start-at-keytime时只写queued字段，initial保持false/0；原严格近端激活与无repeat time3回退不改。start-after空层play和无delay transition保持initial=false/0。比较所有非法输入的完整state。

- [ ] **Step 3: 运行编译RED**

```bash
set -o pipefail
cmake --build build-animation-initial-keytime -j2 --target test_animation \
  2>&1 | tee build-animation-initial-keytime/task1-compile-red.log
```

预期exit非零，缺 `initial_keytime_pending/initial_keytime`；保存真实输出。

- [ ] **Step 4: 加字段并允许空层首项initial seek**

字段追加到 `AnimationLayer` 尾部。`play_current` 清initial pending/value，stop同样清理。删除共享实现中的 `if (start_at_keytime && !layer_has_current(L)) return false;`，空层分支改为：

```c
if (!layer_has_current(L)) {
    anim_layer_play(state, layer, clip_index, speed, loop);
    if (start_at_keytime) {
        L->initial_keytime_pending = true;
        L->initial_keytime = key_time;
    }
    return true;
}
```

start-after与无delay仍不写initial。非空queued逻辑完全不改。构建并运行，预期空层接受可GREEN，首次seek仍RED，记录实际输出。

- [ ] **Step 5: 首次evaluate物化并消费**

在每层queued keytime/start-after激活逻辑之前加入：

```c
if (L->initial_keytime_pending) {
    L->initial_keytime_pending = false;
    const AnimClip *clip = clip_at(clips, clip_count, L->clip_index);
    if (clip && clip->duration > 0.0f)
        L->time = L->initial_keytime * clip->duration;
    L->initial_keytime = 0.0f;
}
```

不得把normalized keytime直接写秒、每帧重复seek或把initial纳入transition guard。既有prev_time/advance/fire事件顺序不改。

- [ ] **Step 6: crossfade与locomotion清理**

instant crossfade提交、fade_done提交、覆盖另一层旧fade提交分别清initial pending/value；调用crossfade但未提交时不要清除from clip的initial seek。`anim_loco1d_apply` 对primary/secondary清initial pending/value，保留capacity/repeat配置。公开play已由play_current覆盖，普通提升继续从0开始，非空plain-FIFO keytime seek恢复逻辑不改。

- [ ] **Step 7: focused GREEN、独立审查与提交**

```bash
cmake --build build-animation-initial-keytime -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
./build-animation-initial-keytime/test_animation \
  2>&1 | tee build-animation-initial-keytime/task1-animation.log
./build-animation-initial-keytime/test_anim_locomotion
./build-animation-initial-keytime/test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-animation-initial-keytime \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
ctest --test-dir build-animation-initial-keytime -N
```

预期animation **211/211**、focused **5/5**、locomotion **10/10**、AIM **5/5**、注册 **704**。独立reviewer检查initial/queued隔离、首次物化与事件、缺失/零duration、ADDITIVE、全部提交清理和旧行为。

```bash
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/src/animation/anim_locomotion.c engine/tests/test_animation.c
git commit -m "feat: add initial animation keytime seek"
git rev-parse HEAD
```

### Task 2: 六类变异、第106行合同与当前文档

**Files:**
- Modify: `engine/tests/test_status_ledger.py:160-166`
- Modify: File Map列出的八份当前文档与本规格
- Evidence only: `build-animation-initial-keytime/task2-mutations/`

**Interfaces:**
- Consumes: Task 1生产SHA、211/211和focused5/5。
- Produces: `CRY-ANIM-INITIAL-KEYTIME-001`、第106个delivered；14 open、32 kept、9 documents不变。

- [ ] **Step 1: 六类变异分别RED并恢复**

每轮只改一个概念缺陷，保存diff、直接/CTest输出与状态、目标RED/PASS、四文件hash：

1. 空层仍拒绝或首项未立即active。
2. 漏initial seek或把normalized keytime直接当秒。
3. 每帧重复seek、dt=0伪造pre-key事件或漏key后事件。
4. 缺失/零duration未消费pending，污染后续clip。
5. play/stop/crossfade/locomotion漏清initial状态。
6. 非空keytime/start-after/无delay被改变，或ADDITIVE首项未走neutral-seed。

每轮build成功、animation命名目标RED、三项CTest exit8，locomotion/AIM保持通过；编译错误、错误fixture、陈旧binary、崩溃或任意失败不计证据。恢复后四文件与Task 1一致，直接 **211/10/5**、focused5/5。天然不敏感项单列PASS。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA=$(git log -1 --format='%H' --grep='^feat: add initial animation keytime seek$')
TASK1_SHA8=$(printf '%s' "$TASK1_SHA" | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容空层首项keytime seek'),\n" "$TASK1_SHA8"
```

将真实tuple加入DELIVERED后、文档行尚未加入时：

```bash
set -o pipefail
python3 engine/tests/test_status_ledger.py \
  2>&1 | tee build-animation-initial-keytime/task2-ledger-red.log
```

预期exit1、唯一finding缺第106行，输出 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**。anchor使用 `engine/src/animation/animation.c` 的 `if (L->initial_keytime_pending) {`：

```bash
git log --reverse --format='%H %s' -S'if (L->initial_keytime_pending) {' \
  -- engine/src/animation/animation.c
```

- [ ] **Step 3: 文档与合同GREEN**

```bash
printf '| Cry兼容空层首项keytime seek | `%s` | `engine/src/animation/animation.c` | `if (L->initial_keytime_pending) {` | `test_animation` |\n' "$TASK1_SHA8"
```

新增 `CRY-ANIM-INITIAL-KEYTIME-001`，只写source-derived + unit/CTest。八份当前文档与规格一致记录：空层首项active/count1、initial与queued隔离、首次物化与只消费一次、事件区间、缺失/零duration、ADDITIVE、全部清理和公开布局整体重编译。当前边界明确“空层首项seek已交付；tail/通用flags仍开放”，历史原文不改。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。独立审查后提交：

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md \
  docs/superpowers/specs/2026-12-31-animation-initial-keytime-design.md
git commit -m "docs: record initial animation keytime"
```

### Task 3: 完整门禁、whole-branch审查与远端交付

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-31-animation-initial-keytime-design.md`
- Modify only after a new RED if review finds a defect: Task 1生产/测试

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-initial-keytime-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-initial-keytime-asan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-initial-keytime-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-initial-keytime-asan/test_animation
./build-initial-keytime-asan/test_anim_locomotion
./build-initial-keytime-asan/test_anim_aim

cmake -S engine -B build-initial-keytime-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-initial-keytime-tsan -j2 \
  --target test_animation test_anim_locomotion test_anim_aim
TMPDIR=/dev/shm ctest --test-dir build-initial-keytime-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_anim_aim)$'
```

预期ASan+UBSan+显式LSan **5/5**、TSan **3/3**、直接 **211/10/5**，无诊断且不关闭LSan。

- [ ] **Step 2: 默认all、未过滤704、37 fuzz与七项合同**

```bash
cmake --build build-animation-initial-keytime -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-initial-keytime \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-initial-keytime-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-initial-keytime-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-initial-keytime-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-initial-keytime \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期普通 **704 = 700 PASS + 4 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**；只记录实际结果。

- [ ] **Step 3: whole-branch审查与验证提交**

独立reviewer比较功能基线与HEAD，核对initial/queued隔离、首次物化、事件、缺失/零duration、ADDITIVE、所有提交清理、四项测试、变异和106行台账。Critical/Important先补RED再修复与范围化复审，并重跑受影响门禁。无阻断项后，将实际结果和审查结论写入三份结果文档：

```bash
git add docs/Implementation_Status.md docs/cross_engine/cryengine_parity_status.md \
  docs/superpowers/specs/2026-12-31-animation-initial-keytime-design.md
git commit -m "docs: record initial animation keytime validation"
```

- [ ] **Step 4: 最终HEAD archive/clean**

先确认三个固定目录不存在，只使用本任务新建目录：

```bash
mkdir -p build-initial-keytime-archive-src
git archive HEAD | tar -x -C build-initial-keytime-archive-src
test ! -e build-initial-keytime-archive-src/.git
cmake -S build-initial-keytime-archive-src/engine -B build-initial-keytime-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-initial-keytime-archive -j2 --target core_app
ctest --test-dir build-initial-keytime-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-initial-keytime "$PWD" build-initial-keytime-clean-src
test "$(git -C build-initial-keytime-clean-src rev-parse HEAD)" = "$(git rev-parse HEAD)"
cmake -S build-initial-keytime-clean-src/engine -B build-initial-keytime-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-initial-keytime-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-initial-keytime-clean-src/r \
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
git merge --ff-only animation-initial-keytime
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

预期 **12/12** 和直接 **211/10/5**。远端前进则普通merge保留双方提交，禁止强推。

- [ ] **Step 6: 实际远端收据、复验与清理**

按实际run/job/step记录主CI、Windows、Proton、Snowflake、QUIC和GPU边界，不把queued/in-progress/cancelled/skipped/not-triggered写成PASS。收据提交后feature七项合同7/7，master fast-forward并独立复验，再普通推送和ls-remote核对。不循环等待或追加收据提交自身CI。

最终任务审查通过后，只清理本切片SDD、工作树和已合并分支，保留 `.worktrees/brwd-world-identity-production`、`.worktrees/cryengine-behavior-parity`、`.worktrees/cryengine-projectile-remote`。tail/通用flags、idle/move、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整parity继续开放，长期goal不complete。
