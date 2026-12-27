# Animation 二值 Multilayer 门控 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用层 0 的二值 disable flag 屏蔽层 1–15，同时保留基础层姿态、现有 layer/additive weight 和默认 golden，覆盖 play/stop/crossfade 生命周期。

**Architecture:** 每层增加固定 bool，但只有层 0 的值进入非基础层有效权重计算；新动画 play 重置目标 flag，stop/crossfade 保持。先以缺字段/符号测试取得 RED，再实现最小状态、setter、play 重置和求值门控。

**Tech Stack:** C11、`AnimationLayer`/`AnimBlendState`、现有 C test harness、CTest、CMake、Clang ASan/UBSan/LSan/TSan、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-multilayer-gate-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-multilayer-gate` 和同名分支，保留 sibling；不 reset/rebase 已推送历史，不强推。
- 新字段 `bool disable_multilayer` 位于 `additive_weight` 后；API 精确为 `bool anim_layer_set_multilayer_disabled(AnimBlendState *, u32 layer, bool disabled)`。
- 有效层 0–15；NULL/非法层 false 且整个 state 不变。所有层可存 flag，但只有层 0 决定门控。
- 层 0 flag=true 时层 1–15 有效权重乘 0，false 时乘 1；层 0 自身不求值门控。
- init 全部 false；play 重置目标 flag=false；stop/crossfade 保持；from/to 共用目标 flag，不支持独立 flags。
- 与现有 clamp 后 weight、additive weight、mask 和 crossfade 组合；默认 false 使旧 golden 不变。
- 公开 struct 固定布局变化要求整体重编译；无动态分配、getter、新依赖或全局任意浮点 setter。
- 不改资产、GPU、网络或 Snowflake；pin 固定 `/home/timeshift/opensource/snowflake-pin` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。
- 新用例只加入 `test_animation`，新增 CTest 注册数为 0；普通基线 703、fuzz 基线 37。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。
- 分数汇总、from/to 独立 flags、动态 blending、transition/FIFO、QNX、`#326` 和完整 CryENGINE parity 保持开放。

---

### Task 1: 二值 flag、API、play 重置与求值门控

**Files:**
- Modify: `engine/src/animation/animation.h`
- Modify: `engine/src/animation/animation.c`
- Test: `engine/tests/test_animation.c`

**Interfaces:**
- Consumes: 现有 layer/additive weight、16 层、override/additive 和 crossfade。
- Produces: `AnimationLayer.disable_multilayer` 与 `bool anim_layer_set_multilayer_disabled(AnimBlendState *, u32, bool)`。

- [ ] **Step 1: 隔离树基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-multilayer-gate \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-multilayer-gate -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-multilayer-gate \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-multilayer-gate/test_animation
```

预期 focused **4/4 PASS**、direct **61/61**。基线失败则停止并记录。

- [ ] **Step 2: 添加默认值、目标层写入和失败原子性测试**

在 `test_animation.c` 的 `TEST_MAIN_BEGIN()` 前加入：

```c
TEST(multilayer_gate_defaults_and_atomic_setter)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0u; layer < 16u; ++layer)
        ASSERT_FALSE(st.layers[layer].disable_multilayer);

    AnimBlendState expected;
    memcpy(&expected, &st, sizeof(st));
    expected.layers[0].disable_multilayer = true;
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);
    expected.layers[15].disable_multilayer = true;
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, false));
    expected.layers[15].disable_multilayer = false;
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(NULL, 0u, true));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(&st, 16u, true));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(&st, 17u, true));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(&st, UINT32_MAX, true));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
    ASSERT_FALSE(st.layers[0].disable_multilayer);
}
```

- [ ] **Step 3: 添加基础层保留、override/additive 门控和其他层 flag 隔离测试**

```c
TEST(multilayer_gate_scales_only_nonbase_layers)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_weight(&st, 1u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.5f));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

- [ ] **Step 4: 添加 play/stop/crossfade 生命周期测试**

```c
TEST(multilayer_gate_play_stop_and_crossfade_lifecycle)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_FALSE(st.layers[0].disable_multilayer);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    ASSERT_FALSE(st.layers[15].disable_multilayer);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_crossfade(&st, 0u, 1u, 1.0f);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-5f);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_blend_evaluate(&st, 0.6f, g_clips, 2u);
    ASSERT_FALSE(st.crossfade.active);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-5f);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_blend_state_destroy(&st);
}
```

在测试列表开头注册三个测试：

```c
RUN_TEST(multilayer_gate_defaults_and_atomic_setter);
RUN_TEST(multilayer_gate_scales_only_nonbase_layers);
RUN_TEST(multilayer_gate_play_stop_and_crossfade_lifecycle);
```

- [ ] **Step 5: 缺字段/符号 RED**

```bash
cmake --build build-animation-multilayer-gate -j2 --target test_animation
```

预期因缺少 `disable_multilayer` 和 `anim_layer_set_multilayer_disabled` 而编译失败。保存日志，不先加生产桩。

- [ ] **Step 6: 最小生产实现**

`animation.h` 在 `additive_weight` 后添加：

```c
bool disable_multilayer;
```

在 additive-weight setter 后声明：

```c
bool anim_layer_set_multilayer_disabled(AnimBlendState *state,
                                        u32 layer, bool disabled);
```

`animation.c` 的 init 循环设置：

```c
state->layers[i].disable_multilayer = false;
```

`anim_layer_play` 在取得有效 `AnimationLayer *L` 后、写 clip 前设置：

```c
L->disable_multilayer = false;
```

在 additive-weight setter 后实现：

```c
bool anim_layer_set_multilayer_disabled(AnimBlendState *state,
                                        u32 layer, bool disabled) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    state->layers[layer].disable_multilayer = disabled;
    return true;
}
```

evaluate 在现有层 1–15 additive-weight 乘法后添加：

```c
if (li > 0u && state->layers[0].disable_multilayer) w = 0.0f;
```

不改层 0 或 override/additive 分支内部公式。

- [ ] **Step 7: GREEN、兼容回归和提交**

```bash
cmake --build build-animation-multilayer-gate -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-multilayer-gate \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-multilayer-gate/test_animation
git diff --check
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/tests/test_animation.c
git commit -m "feat: add binary multilayer animation gate"
```

预期 focused **4/4 PASS**、direct **64/64**，旧 golden 不变。独立 Task 1 审查关闭全部 Critical/Important。

### Task 2: 变异、当前文档与第 84 行台账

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
- Consumes: Task 1 生产 SHA、缺字段/符号 RED、focused 4/4 和 direct 64/64。
- Produces: 第 **84** 个 delivered“Cry兼容二值multilayer门控”；14 open、32 kept 和 9 个合同文档不变。

- [ ] **Step 1: 八类变异判红并恢复**

每轮只改一处并运行聚焦命令，记录 RED 后精确恢复；最终无生产/Task 1 测试 diff。

1. init 默认 true：默认值及旧 golden RED。
2. 层 0 也执行门控：基础层 4 被屏蔽，真实姿态 RED。
3. evaluate 完全忽略门控：禁用后的 4/5 和 4/6 结果 RED。
4. 只在 override 或 additive 一条路径门控：两个方向分别运行，另一路径结果 RED。
5. 错用当前 `L->disable_multilayer` 代替层 0 flag：其他层 flag 隔离和层 0 控制测试 RED。
6. play 不重置：play 后 false 生命周期断言 RED。
7. stop 临时重置 false：stop 后 true 断言 RED。
8. setter 接受非法层或同时修改另一层：失败原子性/逐字节 expected 检查 RED。

```bash
cmake --build build-animation-multilayer-gate -j2 --target test_animation
TMPDIR=/dev/shm ctest --test-dir build-animation-multilayer-gate \
  --output-on-failure --no-tests=error -R '^test_animation$'
```

全部恢复后：

```bash
cmake --build build-animation-multilayer-gate -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-multilayer-gate \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-multilayer-gate/test_animation
```

预期 focused **4/4**、direct **64/64**。等价变异需记录并补区分断言，不删除测试。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log --reverse --format='%H' \
  -G'anim_layer_set_multilayer_disabled' -- engine/src/animation/animation.h \
  | head -n 1 | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容二值multilayer门控'),\n" "$TASK1_SHA8"
```

把实际输出 tuple 用 Edit 加到 `test_status_ledger.py` 的 additive-weight 行后：

```bash
python3 engine/tests/test_status_ledger.py
```

预期 exit 1，唯一 finding 为缺该交付行；实际 83 个文档 delivered 对 84 个合同要求。

- [ ] **Step 3: 当前文档与合同 GREEN**

用实际输出向 `cryengine_parity_status.md` 的 additive-weight 行后插入：

```bash
printf '| Cry兼容二值multilayer门控 | `%s` | `engine/src/animation/animation.h` | `anim_layer_set_multilayer_disabled` | `test_animation` |\n' "$TASK1_SHA8"
```

其余当前文档记录字段/API、只有层 0 控制、基础层保留、真实 5/4 和 6/4 结果、与 additive weight 组合、play/stop/crossfade 生命周期、原子失败、struct 重编译和默认 golden。`cryengine_parity.md` 新增 `CRY-ANIM-MULTILAYER-GATE-001`，引用规格中的汇总、BasePlayback、w2、初始化和 CA_DISABLE_MULTILAYER 证据，只写 source-derived + unit/CTest。

保留日期历史；继续列出分数汇总、from/to 独立 flags、动态 blending、transition/FIFO 和完整 parity，不预写全量或远端结果。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **84 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **84 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record binary multilayer animation gate"
```

独立 Task 2 审查确认变异、历史保留、当前事实和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify only if review finds a defect: Task 1 的生产/测试文件，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、变异证据和 84-row 台账。
- Produces: 完整本地证据、whole-branch 审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-amgate-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-amgate-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-amgate-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-amgate-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-amgate-tsan -j2 \
  --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-amgate-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**；真实诊断如实记录，不关闭 LSan。

- [ ] **Step 2: 全量、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-multilayer-gate -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-multilayer-gate \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-amgate-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-amgate-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-amgate-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-multilayer-gate \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch 审查**

检查层 0 与当前层 flag 不混淆、基础层保留、两条混合路径、与 additive weight 组合、play/stop/crossfade、原子失败、公开布局、旧 golden、无生产变异、84-row 台账和分数/FIFO 开放边界。Critical/Important 逐项 TDD 修复并范围化复审。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record multilayer gate validation` 提交本地验证文档，再执行：

```bash
rm -rf build-amgate-archive-src build-amgate-archive build-amgate-clean-src
mkdir build-amgate-archive-src
git archive HEAD | tar -x -C build-amgate-archive-src
test ! -e build-amgate-archive-src/.git
cmake -S build-amgate-archive-src/engine -B build-amgate-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-amgate-archive -j2 --target core_app
ctest --test-dir build-amgate-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-multilayer-gate \
  "$PWD" build-amgate-clean-src
cmake -S build-amgate-clean-src/engine -B build-amgate-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-amgate-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-amgate-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册 0 不计 PASS；clean 必须 **2/2 PASS**。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git status --short
git fetch origin master
git rev-parse origin/master
```

远端前进则普通集成，禁止强推。主工作树无额外本地提交时：

```bash
git merge --ff-only animation-multilayer-gate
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
git worktree remove .worktrees/animation-multilayer-gate
git worktree prune
git branch -d animation-multilayer-gate
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。分数汇总、完整权重链/FIFO、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
