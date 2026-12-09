# Animation Full Joint Mask Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 Break 的八个动画混合层能逐关节启用/禁用 0–127 号骨骼，同时保持旧 64 位 `bone_mask` 的兼容行为与既有动画输出。

**Architecture:** 在每个 `AnimationLayer` 内增加固定 128 项 `u8` 启用数组，初始化全部为 1。混合包含条件是新启用位与旧位掩码的逻辑与；旧接口和零值语义保持不变。无动态分配、无线程、无资源或 wire 格式变化。

**Tech Stack:** C11、既有 `animation.h/.c`、CTest、项目 test framework、Clang ASan+UBSan/LSan、适用 GCC TSan。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-animation-joint-mask-design.md`；参考固定为 CryENGINE v3.1.2 Build 1742。
- 工作区固定为 `.worktrees/cryengine-behavior-parity`，分支 `cryengine-behavior-parity`；不直接推 master、不自动合并。
- 每层只增加 `u8 joint_enabled[ANIM_BLEND_MAX_BONES]`；`ANIM_BLEND_MAX_BONES == SKELETON_MAX_JOINTS == 128`，层数仍为 8。
- 新 API 有效 set 返回 true；NULL、非法 layer、超出 `bone_count` 或 128 的 joint 返回 false 且不写状态。getter 对非法输入返回 false。
- 新位默认全 1；显式 0 禁用。旧 `bone_mask=0` 仍表示不筛选，旧 0–63 位与 64–127 直通行为不变。
- 不修改既有 golden hash、动画资源格式、IK、GPU 蒙皮、物理或网络；不删除现有测试。
- 每个生产行为必须先取得实际 RED；不能靠缺符号之外的空桩永久通过，也不能用提高超时或过滤断言消除失败。
- 文档只记录实际运行结果。完整 parity、真实 GPU、实体平台和参考引擎动态差分不在本切片中冒充完成。

---

### Task 1: 固定存储、初始化与逐关节公共 API

**Files:**
- Modify: `engine/src/animation/animation.h:29-38,84-93`
- Modify: `engine/src/animation/animation.c:84-120,149-157`
- Test: `engine/tests/test_animation.c:43-110,963-1005`

**Interfaces:**
- Consumes: 既有 `AnimBlendState`、`AnimationLayer`、`ANIM_MAX_LAYERS=8` 和 `ANIM_BLEND_MAX_BONES=128`。
- Produces: `bool anim_layer_set_joint_enabled(AnimBlendState *, u32 layer, u32 joint, bool enabled)` 与 `bool anim_layer_joint_enabled(const AnimBlendState *, u32 layer, u32 joint)`；Task 2 使用每层 `joint_enabled` 数组。

- [x] **Step 1: 写初始化、全范围和非法输入的失败测试**

在 `bone_mask_filters` 后新增并注册：

```c
TEST(joint_enable_defaults_and_all_joints)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    for (u32 layer = 0; layer < ANIM_MAX_LAYERS; ++layer) {
        for (u32 joint = 0; joint < ANIM_BLEND_MAX_BONES; ++joint) {
            ASSERT_TRUE(anim_layer_joint_enabled(&st, layer, joint));
            ASSERT_TRUE(anim_layer_set_joint_enabled(&st, layer, joint, false));
            ASSERT_FALSE(anim_layer_joint_enabled(&st, layer, joint));
            ASSERT_TRUE(anim_layer_set_joint_enabled(&st, layer, joint, true));
            ASSERT_TRUE(anim_layer_joint_enabled(&st, layer, joint));
        }
    }
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, false));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, false));
    ASSERT_EQ(st.layers[2].joint_enabled[64], 0u);
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 2u, 63u));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 1u, 64u));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, true));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, true));
    ASSERT_EQ(st.layers[2].joint_enabled[64], 1u);
    anim_blend_state_destroy(&st);
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 0u));
}

TEST(joint_enable_invalid_calls_are_atomic)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0; layer < ANIM_MAX_LAYERS; ++layer) {
        for (u32 joint = 0; joint < ANIM_BLEND_MAX_BONES; ++joint) {
            ASSERT_EQ(st.layers[layer].joint_enabled[joint], 1u);
        }
    }
    AnimBlendState before;
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_set_joint_enabled(NULL, 0u, 0u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, ANIM_MAX_LAYERS, 0u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, ANIM_MAX_LAYERS + 1u, 0u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 4u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 5u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 127u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 128u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_joint_enabled(NULL, 0u, 0u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, ANIM_MAX_LAYERS, 0u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, ANIM_MAX_LAYERS + 1u, 0u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 4u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 5u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 127u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 128u));
    anim_blend_state_destroy(&st);
}
```

`test_animation.c` 已通过 `test_framework.h` 获得 `memcmp` 所需声明；若编译环境不是这样，显式加入 `#include <string.h>`，不依赖间接包含。

- [x] **Step 2: 构建并确认缺 API 的真实 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_animation
```

Expected: 两个新函数未声明或链接失败。不得把这写成行为已失败；它证明测试依赖的新公共能力尚不存在。

- [x] **Step 3: 添加最小固定存储和实际 API**

`AnimationLayer` 在 `bone_mask` 后增加：

```c
u8 joint_enabled[ANIM_BLEND_MAX_BONES];
```

头文件在旧 mask setter 后声明两个新函数。实现：

```c
bool anim_layer_set_joint_enabled(AnimBlendState *state, u32 layer,
                                  u32 joint, bool enabled) {
    if (!state || layer >= ANIM_MAX_LAYERS || joint >= state->bone_count ||
        joint >= ANIM_BLEND_MAX_BONES) return false;
    state->layers[layer].joint_enabled[joint] = enabled ? 1u : 0u;
    return true;
}

bool anim_layer_joint_enabled(const AnimBlendState *state,
                              u32 layer, u32 joint) {
    if (!state || layer >= ANIM_MAX_LAYERS || joint >= state->bone_count ||
        joint >= ANIM_BLEND_MAX_BONES) return false;
    return state->layers[layer].joint_enabled[joint] != 0u;
}
```

`anim_blend_state_init()` 的现有逐层循环末尾加入：

```c
memset(state->layers[i].joint_enabled, 1,
       sizeof(state->layers[i].joint_enabled));
```

不改变旧字段、其他初始化或 destroy 的整对象清零。

- [x] **Step 4: GREEN 与初始化变异**

```bash
cmake --build build-baseline --parallel 3 --target test_animation
./build-baseline/test_animation
```

Expected: 全部既有测试和两个新测试通过。用 Edit 临时把初始化 `1` 改为 `0`，运行必须在新默认断言处 RED；恢复为 `1` 后重跑 GREEN。再临时删除有效 setter 的实际写入，禁用/恢复断言必须 RED；恢复后重跑。

- [x] **Step 5: 提交独立 API 切片**

```bash
git add engine/src/animation/animation.h engine/src/animation/animation.c \
  engine/tests/test_animation.c
git commit -m "feat(animation): add per-layer joint enable controls"
```

---

### Task 2: 将逐关节启用位接入真实 0–127 混合

**Files:**
- Modify: `engine/src/animation/animation.c:92-96`
- Test: `engine/tests/test_animation.c:112-185,963-1005`

**Interfaces:**
- Consumes: Task 1 的 `joint_enabled` 数组和两个公共函数、既有 `init_translation_clip()`、`anim_layer_play()`、`anim_blend_evaluate()`。
- Produces: `layer_includes_bone()` 的最终组合条件；旧 `anim_layer_set_bone_mask()` 不改签名。

- [x] **Step 1: 写高关节、显式零值和分层隔离测试**

在 `blend_evaluate_two_layers` 后新增并注册：

```c
TEST(joint_enable_filters_high_bones_and_respects_legacy_mask)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    init_translation_clip(&g_clips[0], 64u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);

    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    /* 禁用只影响后续贡献，不负责清除上一帧输出；从 bind pose 验证。 */
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 64u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);

    anim_layer_set_bone_mask(&st, 0u, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 64u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(joint_enable_is_per_layer_through_last_bone)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    init_translation_clip(&g_clips[0], 127u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 127u, 1.0f, 10, 0, 0, 10, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_layer_set_bone_mask(&st, 1u, 1ULL << 0);

    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 10.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 1u, 127u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 0u, 127u));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 1u, 127u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 10.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(joint_enable_composes_with_legacy_bit_63)
{
    AnimBlendState st;
    init_translation_clip(&g_clips[0], 63u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 63);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 8.0f, 1e-6f);

    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 63);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 63u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    anim_layer_set_bone_mask(&st, 0u, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 63u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(legacy_mask_still_excludes_unselected_low_bone)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    init_translation_clip(&g_clips[0], 63u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 63);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}
```

63 位用例覆盖新旧掩码的逻辑与；最后的既有行为用例使误删旧掩码分支也必然 RED。所有期望均使用手算常量 8 和 0，不从生产 mask 反推。

- [x] **Step 2: 运行行为 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_animation
./build-baseline/test_animation
```

Expected: 新测试在禁用高关节后仍观察到 8 或 10，证明旧 `bone>=64` 直通和缺失启用检查会失败。Task 1 测试继续通过。

- [x] **Step 3: 实现唯一组合检查**

将 `layer_includes_bone()` 改为：

```c
static bool layer_includes_bone(const AnimationLayer *layer, u32 bone) {
    if (bone >= ANIM_BLEND_MAX_BONES || !layer->joint_enabled[bone]) return false;
    if (layer->bone_mask == 0) return true;
    if (bone >= 64) return true;
    return (layer->bone_mask & (1ULL << bone)) != 0;
}
```

调用方循环已限制 `bone<bone_count<=128`，所以新增上限只是防御性检查。不得移动掩码判断到 clip/channel 全局层，否则会影响其他层。

- [x] **Step 4: GREEN、兼容金标准和实际变异**

```bash
./build-baseline/test_animation
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_animation|test_anim_pose_authority|test_anim_morph|test_anim_facial|test_anim_compression|test_anim_locomotion|test_anim_aim|test_public_api_cpp20)$'
```

先以 `ctest -N -R` 核对实际名称；不存在的名称必须调整命令，不能把零测试当通过。既有 `blending_matches_the_cross_architecture_golden_hashes` 的三个值保持原样。

用 Edit 分别验证：
1. 删除 `!layer->joint_enabled[bone]` 条件 → 新增禁用断言 RED。
2. 把新位检查改成只作用于 `bone<64` → 64/127 用例 RED。
3. 误删旧 `bone_mask` 分支 → 旧掩码负例和金标准/组合用例 RED。
4. 把高关节直通改成 `return layer->bone_mask == 0` → 64/127 在非零旧掩码下的正例均 RED。

每次只改一处，运行后精确恢复并最终重跑。

- [x] **Step 5: 提交混合实现**

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c
git commit -m "fix(animation): apply joint masks through all 128 bones"
```

---

### Task 3: 文档、独立评审、完整验证与远端交付

**Files:**
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-10-animation-joint-mask-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-animation-joint-mask.md`

**Interfaces:**
- Consumes: Task 1–2 的已提交实现与实际 RED/GREEN 输出。
- Produces: 可复核的当前能力、证据等级、剩余限制和真实远端状态；不产生全模块 parity 声明。

- [x] **Step 1: 同步当前文档与计划复选框**

在 `animation_extended.md` 增加当前条目，列出数组布局、两个 API、默认启用、显式禁用、旧掩码组合和非法输入原子性。`cryengine_parity.md` 增加 `CRY-ANIM-JOINT-MASK-001`，参考指向 `SkeletonAnim.cpp:203-223` 与 `CommandBuffer_Create.cpp:671-673`，证据等级只写实际 unit/CTest。

`missing_capabilities.md` 用当前追加条目标记 0–127 与显式禁用已交付，但保留完整 virtual layers、真实 GPU、动态参考差分等边界。历史段落不改写。`Implementation_Status.md` 记录真实 RED、修复、变异和测试数字，不预写未运行项。

- [x] **Step 2: 独立评审并逐项关闭阻断问题**

调用 `superpowers:requesting-code-review`，提供规格、计划和 `origin/master..HEAD` 差异。评审至少检查：默认初始化覆盖八层/128 项、非法输入不写、64 位移位安全、分层隔离、旧零值兼容、金标准未改、无数组越界或 ABI 未审查问题。

Critical/Important 必须先增加能捕获原缺陷的 RED，再修复并重跑。Minor 不得冒充阻断缺陷； reviewer 不运行时，主实现者必须另行执行验证。

- [x] **Step 3: 构建并运行 focused、fuzz 与 sanitizer**

```bash
cmake --build build-baseline --parallel 3 --target test_animation test_public_api_cpp20
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_animation|test_public_api_cpp20)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target test_animation
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ./build-combat-asan/test_animation
cmake --build build-combat-tsan --parallel 3 --target test_animation
./build-combat-tsan/test_animation
```

Expected: 每个命令实际退出 0；新测试数量取可执行文件输出。TSan 这里只覆盖 `test_animation` 本身，不外推为完整 core_app/Lua 全进程结论。

- [ ] **Step 4: 完整普通回归、no-tests 与最终 HEAD archive**

  完整普通构建、647 项 CTest（643 通过、4 项条件跳过、0 失败）与 no-tests core_app 构建已取得退出 0；最终 HEAD archive 待剩余文档提交后执行。

```bash
cmake --build build-baseline --parallel 3
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
git diff --check
git status --short --branch
```

以实际 `ctest -N` 为准；若只改变既有 `test_animation`，总数应保持 647。条件 skip 逐项记录，不能计入 PASS。提交剩余修复/文档后重跑：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS。文档再改 HEAD 时必须再跑，不使用父提交结果。

- [ ] **Step 5: 提交、推送并核对真实远端状态**

```bash
git add docs/design/animation_extended.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md \
  docs/superpowers/specs/2026-12-10-animation-joint-mask-design.md \
  docs/superpowers/plans/2026-12-10-animation-joint-mask.md
git commit -m "docs(animation): record full joint mask delivery"
git push origin cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

记录实际 SHA、run/job 和 PR。空列表不是 CI 通过；不绕过权限，保留 worktree。长期 CryENGINE parity 目标继续 active。

## 计划自审记录

- 规格 §1–2 的参考证据、兼容取舍和范围由 Global Constraints 与 Task 1–2 覆盖；没有引入动态分配或把旧 mask=0 偷换成参考零值。
- 规格 §3 的存储、API、默认、非法输入、destroy 由 Task 1 的实际代码和原子性测试覆盖。
- 规格 §4 的组合条件、0/63/64/127、分层隔离和既有输出由 Task 2 的真实混合与不变 golden 覆盖。
- 规格 §5–7 的错误、文档、TDD、变异、评审、sanitizer、全量、最终 HEAD 和远端状态由 Task 2–3 覆盖。
- 类型一致：`u8`/`bool`/`u32` 来自现有头；函数签名在所有任务一致；`ANIM_BLEND_MAX_BONES` 始终等于 128。
