# Animation 单位区间 Additive Weight Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为层 1–15 增加独立于现有 layer weight 的有限 `[0,1]` additive weight，覆盖 override/additive 真实姿态和跨 play/stop/crossfade 生命周期，保持层 0 与默认 golden 不变。

**Architecture:** 每个 `AnimationLayer` 增加一个固定 `f32`，初始化按 Cry 设层 0=0、层 1–15=1；层 0 不求值乘法，其他层把现有 clamp 后 weight 与该字段相乘。先以缺字段/符号测试取得 RED，再实现最小状态、setter 和求值改动。

**Tech Stack:** C11、`AnimationLayer`/`AnimBlendState`、现有 C test harness、CTest、CMake、Clang ASan/UBSan/LSan/TSan、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-additive-weight-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-additive-weight` 和同名分支，保留 sibling worktree；不 reset/rebase 已推送历史，不强推。
- 新字段 `f32 additive_weight` 位于现有 `weight` 后；新 API 精确为 `bool anim_layer_set_additive_weight(AnimBlendState *, u32 layer, f32 weight)`。
- 有效层 0–15；只接受有限 `[0,1]`。NULL、非法层、负数、大于 1、NaN、±Inf 返回 false 且整个 state 不变。
- init 设层 0=0、层 1–15=1；层 0 不求值乘法。层 1–15 的有效权重为现有 clamp 后 weight × additive_weight，override 和 additive 都使用。
- play、stop、clip 切换和 crossfade 不改 additive weight；init 重置、destroy 清零、setter 显式修改。
- 公开 struct 固定布局变化要求整体重编译；无动态分配、getter、新依赖或原始越界/NaN parity 声明。
- 不改 mask、事件、资产、GPU、网络或 Snowflake；pin 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。
- 新用例只加入现有 `test_animation`，新增 CTest 注册数为 0；普通基线 703、fuzz 基线 37。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。
- 原始越界数值、全局 multilayer、动态 blending、transition/FIFO、QNX、`#326` 和完整 CryENGINE parity 保持开放。

---

### Task 1: 固定 additive weight 状态、API 与求值

**Files:**
- Modify: `engine/src/animation/animation.h`
- Modify: `engine/src/animation/animation.c`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: 现有 `AnimationLayer.weight`、16 层、override/additive 求值和 `init_translation_clip`。
- Produces: `AnimationLayer.additive_weight` 与 `bool anim_layer_set_additive_weight(AnimBlendState *, u32, f32)`。

- [ ] **Step 1: 隔离树基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-additive-weight \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-additive-weight -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-additive-weight \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-additive-weight/test_animation
```

预期 focused **4/4 PASS**、direct **58/58**。基线失败则停止并记录，不修改旧期望。

- [ ] **Step 2: 添加默认值、输入原子性和目标层隔离测试**

在 `test_animation.c` 的 `TEST_MAIN_BEGIN()` 前加入：

```c
TEST(additive_weight_defaults_and_atomic_input_validation)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_FLOAT_EQ(st.layers[0].additive_weight, 0.0f, 0.0f);
    for (u32 layer = 1u; layer < 16u; ++layer)
        ASSERT_FLOAT_EQ(st.layers[layer].additive_weight, 1.0f, 0.0f);

    AnimBlendState expected;
    memcpy(&expected, &st, sizeof(st));
    expected.layers[15].additive_weight = 0.25f;
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    ASSERT_FLOAT_EQ(st.layers[14].additive_weight, 1.0f, 0.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.0f));
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 1.0f));

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_additive_weight(NULL, 0u, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 16u, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 17u, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, UINT32_MAX, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, -0.01f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, 1.01f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, NAN));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, INFINITY));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, -INFINITY));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.0f, 0.0f);
}
```

- [ ] **Step 3: 添加真实 override/additive 和层 0 不受影响的测试**

```c
TEST(additive_weight_scales_override_and_additive_layers)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_weight(&st, 1u, 0.5f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.5f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 1.0f));
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 0u, 1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 4: 添加 play/stop/crossfade 生命周期测试**

```c
TEST(additive_weight_persists_across_play_stop_and_crossfade)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    anim_layer_stop(&st, 15u);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);

    anim_crossfade(&st, 15u, 1u, 1.0f);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 1.5f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_blend_evaluate(&st, 0.6f, g_clips, 2u);
    ASSERT_FALSE(st.crossfade.active);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_blend_state_destroy(&st);
}
```

在测试列表开头注册三个测试：

```c
RUN_TEST(additive_weight_defaults_and_atomic_input_validation);
RUN_TEST(additive_weight_scales_override_and_additive_layers);
RUN_TEST(additive_weight_persists_across_play_stop_and_crossfade);
```

- [ ] **Step 5: 缺字段/符号 RED**

```bash
cmake --build build-animation-additive-weight -j2 --target test_animation
```

预期编译明确因 `AnimationLayer` 没有 `additive_weight` 且 `anim_layer_set_additive_weight` 未声明而失败。保存实际日志，不先添加生产字段或桩。

- [ ] **Step 6: 最小生产实现**

`animation.h` 在 `weight` 后添加：

```c
f32 additive_weight;
```

在 `anim_layer_set_weight` 后声明：

```c
bool anim_layer_set_additive_weight(AnimBlendState *state,
                                    u32 layer, f32 weight);
```

`animation.c` 的 init 循环中为每层设置：

```c
state->layers[i].additive_weight = (i == 0u) ? 0.0f : 1.0f;
```

在 `anim_layer_set_weight` 后实现：

```c
bool anim_layer_set_additive_weight(AnimBlendState *state,
                                    u32 layer, f32 weight) {
    if (!state || layer >= ANIM_MAX_LAYERS || !isfinite(weight) ||
        weight < 0.0f || weight > 1.0f) return false;
    state->layers[layer].additive_weight = weight;
    return true;
}
```

evaluate 中保留现有 weight clamp，并在用于混合前执行：

```c
f32 w = clampf(L->weight, 0.0f, 1.0f);
if (li > 0u) w *= L->additive_weight;
```

不改 override/additive 分支内部公式。

- [ ] **Step 7: GREEN、兼容回归与提交**

```bash
cmake --build build-animation-additive-weight -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-additive-weight \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-additive-weight/test_animation
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/tests/test_animation.c
git commit -m "feat: add normalized additive layer weights"
```

预期 focused **4/4 PASS**、direct **61/61**，旧 golden 不变。派发独立 Task 1 审查并关闭全部 Critical/Important。

### Task 2: 变异、当前文档与第 83 行台账

**Files:**
- Modify only during mutation and restore exactly: `engine/src/animation/animation.c`
- Modify: `engine/tests/test_status_ledger.py`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1 生产 SHA、缺字段/符号 RED、focused 4/4 和 direct 61/61。
- Produces: 第 **83** 个 delivered“Cry兼容单位区间additive weight”；14 open、32 kept 和 9 个合同文档不变。

- [ ] **Step 1: 七类变异判红并精确恢复**

每次只改一处，运行下方 focused 命令，记录 RED 后用 Edit 恢复；最终无生产/Task 1 测试 diff。

1. init 把层 1–15 默认设为 0：默认值及默认旧行为测试 RED。
2. evaluate 对层 0 也乘 additive_weight：基础层 4 被乘成 0，真实姿态 RED。
3. evaluate 完全忽略 additive_weight：0/0.25 的 override、additive 和 crossfade 姿态 RED。
4. 临时只在 override 分支乘、additive 分支漏乘：层 15 additive 的 5/4/8 结果 RED；再反向只乘 additive 验证 override 的 6/4.5/4 结果 RED，记为同一类覆盖检查。
5. play 或 stop 临时把 additive_weight 重置为 1：生命周期 0.25 断言和 crossfade 结果 RED。
6. setter 临时删除 `isfinite` 和上下界检查：NaN/越界输入被接受，原子验证 RED。
7. setter 临时同时写另一层：目标层隔离的逐字节 expected 检查 RED。

```bash
cmake --build build-animation-additive-weight -j2 --target test_animation
TMPDIR=/dev/shm ctest --test-dir build-animation-additive-weight \
  --output-on-failure --no-tests=error -R '^test_animation$'
```

全部恢复后运行：

```bash
cmake --build build-animation-additive-weight -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-additive-weight \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-additive-weight/test_animation
```

预期 focused **4/4**、direct **61/61**。等价变异必须记录原因并增加区分行为的断言，不删除测试。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log --reverse --format='%H' \
  -G'anim_layer_set_additive_weight' -- engine/src/animation/animation.h \
  | head -n 1 | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容单位区间additive weight'),\n" "$TASK1_SHA8"
```

用 Edit 把实际输出 tuple 加到 `test_status_ledger.py` 的整层遮罩行后：

```bash
python3 engine/tests/test_status_ledger.py
```

预期 exit 1，唯一 finding 为缺该交付行；实际 82 个文档 delivered 对 83 个合同要求。

- [ ] **Step 3: 当前文档与合同 GREEN**

用实际命令输出向 `cryengine_parity_status.md` 的整层遮罩行后插入交付行：

```bash
printf '| Cry兼容单位区间additive weight | `%s` | `engine/src/animation/animation.h` | `anim_layer_set_additive_weight` | `test_animation` |\n' "$TASK1_SHA8"
```

其余当前文档记录：字段和 API、有限 `[0,1]`、层 0=0/不乘、层 1–15=1、输入原子性、真实手算姿态 4.5/5、crossfade 1.5/2、play/stop 保持、公开 struct 重编译和旧 golden 不变。`cryengine_parity.md` 新增 `CRY-ANIM-ADDITIVE-WEIGHT-001`，引用规格中的 BasePlayback、五因子公式、初始化、独立 setter 和 AGAdditive 证据，证据只写 source-derived + unit/CTest。

保留日期历史；继续列出原始越界/NaN、全局 multilayer、动态 blending、transition/FIFO 和完整 parity，不预写全量或远端结果。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **83 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **83 rows + 0 findings**。

- [ ] **Step 4: 提交与独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record additive animation layer weights"
```

独立 Task 2 审查确认变异、历史保留、当前事实和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify only if review finds a defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、变异证据和 83-row 台账。
- Produces: 完整本地证据、whole-branch 审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-aaddweight-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-aaddweight-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-aaddweight-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-aaddweight-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-aaddweight-tsan -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-aaddweight-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**；真实诊断如实记录，不关闭 LSan。

- [ ] **Step 2: 全量、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-additive-weight -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-additive-weight \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-aaddweight-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-aaddweight-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-aaddweight-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-additive-weight \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch 审查**

检查独立字段而非复用 weight、层 0/1–15 差异、有限输入原子性、两条混合路径、crossfade 生命周期、公开布局、旧 golden、无生产变异、83-row 台账和原始数值/完整权重链开放边界。Critical/Important 逐项 TDD 修复并范围化复审。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record additive weight validation` 提交本地验证文档，再执行：

```bash
rm -rf build-aaddweight-archive-src build-aaddweight-archive build-aaddweight-clean-src
mkdir build-aaddweight-archive-src
git archive HEAD | tar -x -C build-aaddweight-archive-src
test ! -e build-aaddweight-archive-src/.git
cmake -S build-aaddweight-archive-src/engine -B build-aaddweight-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-aaddweight-archive -j2 --target core_app
ctest --test-dir build-aaddweight-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-additive-weight \
  "$PWD" build-aaddweight-clean-src
cmake -S build-aaddweight-clean-src/engine -B build-aaddweight-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-aaddweight-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-aaddweight-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册 0 不计 PASS；clean 必须 **2/2 PASS**。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并结果复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git status --short
git fetch origin master
git rev-parse origin/master
```

远端前进则普通集成，禁止强推。主工作树无额外本地提交时：

```bash
git merge --ff-only animation-additive-weight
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

按实际 run/job/step 记录主 CI、Windows、Proton、QUIC、Snowflake 和平台 GPU；cancelled/skipped/not triggered 不计 PASS。

- [ ] **Step 6: 收据复验与推送**

追加最终生产 SHA、本地/合并/审查/archive/clean 和实际远端状态。纯收据提交后七项合同必须 **7/7 PASS**，普通推送并核对 `ls-remote`；不循环等待收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-additive-weight
git worktree prune
git branch -d animation-additive-weight
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。原始数值、完整权重链/FIFO、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
