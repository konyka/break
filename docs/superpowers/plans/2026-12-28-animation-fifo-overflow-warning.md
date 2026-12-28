# Animation FIFO 超 16 项性能告警 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 动态顺序 FIFO 每次成功追加至 17 项及以上时产生与 Cry 参考对应的性能 WARN，失败入队保持静默，超过 128 项不增加 ERROR/FATAL 或容量限制。

**Architecture:** 在现有尾队列成功提交后调用 `anim_layer_queue_count`，以完整逻辑条数执行 `count>16` 检查并写 `LOG_WARN`。测试通过真实 `LogSink` 捕获记录，不新增公开 API、生产字段或日志 mock。

**Tech Stack:** C11、现有 animation FIFO、`core/log.c` LogSink、现有 C test harness、CMake/CTest、Clang sanitizers、Python 状态台账。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-28-animation-fifo-overflow-warning-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 执行时通过 `superpowers:using-git-worktrees` 创建 `.worktrees/animation-fifo-overflow-warning` 和同名分支，保留 sibling；不 reset/rebase 已推送历史，不强推。
- 成功追加后才告警；条数为当前项、内联首待播项和有效尾项之和。第 16 项静默，第 17、18…项每次一条 WARN。
- 消息精确为 `Animation-queue overflow. More then %u entries. This is a serious performance problem.`，保留参考 `More then`。
- OOM、计数/字节溢出、NULL 和非法层失败不得告警；129 项及以后不增加 ERROR/FATAL、不拒绝入队。
- 不新增公开 API、生产字段或 CTest 注册；不伪造 `AnimFileWarning` 的模型资源路径前缀。
- 新测试只加入现有 `test_animation`，使用真实 LogSink；既有 17 项测试仅隔离 stderr。
- 普通基线 703、fuzz 基线 37、animation 基线 82、locomotion 基线 9；最终预期 83/83 与 9/9。
- 不改资产、GPU、网络或 Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；QNX 暂停，`#326` 未复现、未归因。
- 每个生产任务独立审查，最后 whole-branch 审查；Critical/Important 必须 TDD 修复并范围化复审。

---

### Task 1: 真实 LogSink RED/GREEN 与成功出口告警

**Files:**
- Modify: `engine/src/animation/animation.c:239-251`
- Test: `engine/tests/test_animation.c:2013-2028,2332-2355,2426`

**Interfaces:**
- Consumes: 动态 FIFO `anim_layer_queue_clip/count`、现有 OOM 钩子和 `core/log.h`。
- Produces: `count>16` 的真实 WARN 和 `animation_fifo_overflow_warning_threshold_failure_and_129` 用例。

- [ ] **Step 1: 隔离树基线**

```bash
test "$(git -C /home/timeshift/opensource/snowflake-pin rev-parse HEAD)" = \
  "c72c6285fac34bd0e0f5c5086a1eb0468156d53d"
cmake -S engine -B build-animation-fifo-warning \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-animation-fifo-warning -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-fifo-warning \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-fifo-warning/test_animation
./build-animation-fifo-warning/test_anim_locomotion
```

预期 **4/4、82/82、9/9**，注册 703。

- [ ] **Step 2: 添加真实 sink 与阈值/失败/129 项测试**

在 `test_animation.c` 添加 `#include <core/log.h>`，并在队列测试前加入：

```c
typedef struct {
    u32 warn_count;
    u32 error_count;
    u32 fatal_count;
    char last_warn[LOG_MESSAGE_CAPACITY];
} AnimationLogCapture;

static void animation_capture_log(const LogRecord *record, void *user) {
    AnimationLogCapture *capture = user;
    if (record->level == LOG_WARN) {
        ++capture->warn_count;
        snprintf(capture->last_warn, sizeof(capture->last_warn), "%s", record->message);
    } else if (record->level == LOG_ERROR) {
        ++capture->error_count;
    } else if (record->level == LOG_FATAL) {
        ++capture->fatal_count;
    }
}

static void animation_fifo_warning_assertions(AnimBlendState *st,
                                               AnimationLogCapture *capture) {
    ASSERT_FALSE(anim_layer_queue_clip(NULL, 1u, 0u, 1.0f, false));
    ASSERT_FALSE(anim_layer_queue_clip(st, 16u, 0u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 0u);
    for (u32 i = 0; i < 16u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(st, 1u, i % 3u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 0u);
    ASSERT_EQ(capture->error_count, 0u);
    ASSERT_EQ(capture->fatal_count, 0u);

    ASSERT_TRUE(anim_layer_queue_clip(st, 1u, 0u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 1u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 17 entries. This is a serious performance problem.");
    ASSERT_TRUE(anim_layer_queue_clip(st, 1u, 1u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 2u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 18 entries. This is a serious performance problem.");

    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_clip(st, 1u, 2u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(st, 1u), 18u);
    ASSERT_EQ(capture->warn_count, 2u);
    ASSERT_TRUE(anim_layer_queue_clip(st, 1u, 2u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 3u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 19 entries. This is a serious performance problem.");

    for (u32 count = 20u; count <= 129u; ++count)
        ASSERT_TRUE(anim_layer_queue_clip(st, 1u, count % 3u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(st, 1u), 129u);
    ASSERT_EQ(capture->warn_count, 113u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 129 entries. This is a serious performance problem.");
    ASSERT_EQ(capture->error_count, 0u);
    ASSERT_EQ(capture->fatal_count, 0u);

    u32 saved_count = st->layers[1].queued_tail_count;
    u32 saved_capacity = st->layers[1].queued_tail_capacity;
    st->layers[1].queued_tail_count = UINT32_MAX - 2u;
    st->layers[1].queued_tail_capacity = UINT32_MAX - 2u;
    ASSERT_FALSE(anim_layer_queue_clip(st, 1u, 0u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 113u);
    st->layers[1].queued_tail_count = saved_count;
    st->layers[1].queued_tail_capacity = saved_capacity;
}

TEST(animation_fifo_overflow_warning_threshold_failure_and_129)
{
    AnimBlendState st;
    AnimationLogCapture capture;
    memset(&capture, 0, sizeof(capture));
    anim_blend_state_init(&st, 4u);
    anim_queue_test_reset();
    bool old_stderr = log_stderr_enabled();
    log_set_stderr_enabled(false);
    LogSinkHandle sink = log_add_sink(animation_capture_log, &capture, LOG_TRACE);
    if (sink == 0u) {
        log_set_stderr_enabled(old_stderr);
        anim_blend_state_destroy(&st);
        ASSERT_TRUE(sink != 0u);
        return;
    }
    animation_fifo_warning_assertions(&st, &capture);
    bool removed = log_remove_sink(sink);
    log_set_stderr_enabled(old_stderr);
    anim_blend_state_destroy(&st);
    ASSERT_TRUE(removed);
}
```

把用例加入 `TEST_MAIN`。在两个既有 17 项测试开始处插入：

```c
bool old_stderr = log_stderr_enabled();
log_set_stderr_enabled(false);
```

在它们各自的 `anim_blend_state_destroy(&st);` 前插入：

```c
log_set_stderr_enabled(old_stderr);
```

不得删除既有存储、顺序或 realloc 断言。

- [ ] **Step 3: 构建并运行行为 RED**

```bash
cmake --build build-animation-fifo-warning -j2 --target test_animation
./build-animation-fifo-warning/test_animation
```

预期新用例在第 17 项后 `warn_count==1` 处 FAIL，实际为 0；其余 82 个用例保持通过。若出现编译/链接错误，先修正测试接口直到得到该行为 RED。

- [ ] **Step 4: 在尾队列成功提交后实现 WARN**

`animation.c` 已包含 `core/log.h`。只修改尾队列追加出口：

```c
if (!grow_queued_tail(L)) return false;
L->queued_tail[L->queued_tail_count++] = item;
u32 count = anim_layer_queue_count(state, layer);
if (count > 16u) {
    LOG_WARN("Animation-queue overflow. More then %u entries. This is a serious performance problem.",
             (unsigned)count);
}
return true;
```

不得移动 grow/count 的提交顺序，不增加 `>128` 分支，不改变首次和内联入队路径。

- [ ] **Step 5: GREEN 与 focused 回归**

```bash
cmake --build build-animation-fifo-warning -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
TMPDIR=/dev/shm ctest --test-dir build-animation-fifo-warning \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'
./build-animation-fifo-warning/test_animation
./build-animation-fifo-warning/test_anim_locomotion
git diff --check
```

预期 **4/4、83/83、9/9**，CTest 注册 703，无多余 stderr 告警。独立审查确认真实 sink、113 手算计数、OOM 静默、成功后才日志和无模型路径伪造。通过后：

```bash
git add engine/src/animation/animation.c engine/tests/test_animation.c
git commit -m "feat: add animation FIFO overflow warning"
```

### Task 2: 四类变异、当前文档与第 88 行台账

**Files:**
- Modify: `engine/tests/test_status_ledger.py:140-147`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/design/animation_extended.md`
- Modify: `docs/design/core_style_runtime.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1 生产 SHA、行为 RED、focused 4/4、animation 83/83、locomotion 9/9。
- Produces: 第 **88** 个 delivered“Cry兼容FIFO超16项性能告警”；14 open、32 kept 和 9 个合同文档不变。

- [ ] **Step 1: 四类变异分别 RED 并精确恢复**

每次只改一处，构建并运行 `test_animation`，保存实际失败断言：

1. `count>16` 改为 `count>=16`：第 16 项静默断言 RED。
2. 只在 `count==17` 写 WARN：第 18 项后 count==2 断言 RED。
3. 将告警移到 grow 前并改用原条数加一：OOM 失败后 warn_count 保持 2 的断言 RED。
4. 在成功 WARN 后增加 `if (count>128u) LOG_ERROR("overflow")`：129 项 error_count==0 断言 RED。

```bash
cmake --build build-animation-fifo-warning -j2 --target test_animation
./build-animation-fifo-warning/test_animation
```

每项恢复后核对生产与 Task 1 测试 diff 为 0。最终重跑 focused **4/4、83/83、9/9**。

- [ ] **Step 2: 合同-only RED**

```bash
TASK1_SHA8=$(git log -1 --format='%H' \
  -G'Animation-queue overflow' -- engine/src/animation/animation.c | cut -c1-8)
test "${#TASK1_SHA8}" -eq 8
printf "    ('%s', 'Cry兼容FIFO超16项性能告警'),\n" "$TASK1_SHA8"
```

把 tuple 加到动态 FIFO 行后，运行 `python3 engine/tests/test_status_ledger.py`。预期 exit 1，唯一 finding 为缺该交付行，87 个文档 delivered 对 88 个合同要求。

- [ ] **Step 3: 当前文档与合同 GREEN**

```bash
printf '| Cry兼容FIFO超16项性能告警 | `%s` | `engine/src/animation/animation.c` | `Animation-queue overflow.` | `test_animation` |\n' "$TASK1_SHA8"
```

插入动态 FIFO 行后。当前文档记录成功后告警、完整条数、16/17/18、OOM 静默、113 条、129 项无 ERROR/FATAL、无新容量限制和模型路径前缀差异。`cryengine_parity.md` 新增 `CRY-ANIM-FIFO-OVERFLOW-WARNING-001`，引用 `SkeletonAnim_Queue.cpp:712-725`，只写 source-derived + unit/CTest。

从当前开放边界移除“超16项性能告警”，日期历史保持原文；八项活动执行窗口、同时活动动画、复杂 flags、transition、deferred queue 和完整 parity 保持开放。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期树半 **88 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **88 rows + 0 findings**。

- [ ] **Step 4: 提交和独立审查**

```bash
git add engine/tests/test_status_ledger.py \
  docs/cross_engine/cryengine_parity_status.md \
  docs/design/animation_extended.md docs/design/core_style_runtime.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Engine_Modules.md \
  docs/Implementation_Status.md
git commit -m "docs: record animation FIFO overflow warning"
```

独立审查确认变异证据、当前事实、模型路径边界和合同范围；Critical/Important 修复并范围化复审。

### Task 3: 完整门禁、终审、集成与远端收据

**Files:**
- Modify with actual results: `docs/Implementation_Status.md`
- Modify with actual results: `docs/cross_engine/cryengine_parity_status.md`
- Modify final status: `docs/superpowers/specs/2026-12-28-animation-fifo-overflow-warning-design.md`
- Modify only if review finds a defect: Task 1 生产/测试，并重复相应 TDD 循环

**Interfaces:**
- Consumes: Task 1 生产提交、Task 2 文档提交、变异证据和 88-row 台账。
- Produces: 完整本地证据、whole-branch 审查、普通推送、实际远端收据和本切片清理。

- [ ] **Step 1: Sanitizer focused**

```bash
cmake -S engine -B build-fifowarn-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-fifowarn-asan -j2 \
  --target test_animation test_anim_locomotion test_public_api_cpp20 core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 \
TMPDIR=/dev/shm ctest --test-dir build-fifowarn-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion|test_public_api_cpp20|test_core_app_lifecycle_locomotion)$'

cmake -S engine -B build-fifowarn-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DENGINE_USE_TSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-fifowarn-tsan -j2 --target test_animation test_anim_locomotion
TMPDIR=/dev/shm ctest --test-dir build-fifowarn-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_animation|test_anim_locomotion)$'
```

预期 ASan/UBSan/显式 LSan **4/4**、TSan **2/2**，无诊断且不关闭 LSan。

- [ ] **Step 2: 全量、703 项普通回归、37 项 fuzz 和七项合同**

```bash
cmake --build build-animation-fifo-warning -j2
TMPDIR=/dev/shm ctest --test-dir build-animation-fifo-warning \
  --output-on-failure --no-tests=error -j2

cmake -S engine -B build-fifowarn-fuzz \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-fifowarn-fuzz -j2 --target \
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
TMPDIR=/dev/shm ctest --test-dir build-fifowarn-fuzz \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-animation-fifo-warning \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

普通注册保持 **703**、0 FAIL；fuzz **37/37**、合同 **7/7**。实际 PASS/SKIP/耗时按输出记录。

- [ ] **Step 3: whole-branch 审查**

检查真实 sink 而非 mock、成功后日志、完整 FIFO 条数、16/17/18、OOM 静默、113 条、129 项无 ERROR/FATAL、无队列语义变化、模型路径差异、88-row 台账和开放边界。Critical/Important 逐项 TDD 修复并范围化复审。

- [ ] **Step 4: 最终 HEAD archive/clean**

先用 `docs: record FIFO overflow warning validation` 提交本地验证文档，再执行：

```bash
rm -rf build-fifowarn-archive-src build-fifowarn-archive build-fifowarn-clean-src
mkdir build-fifowarn-archive-src
git archive HEAD | tar -x -C build-fifowarn-archive-src
test ! -e build-fifowarn-archive-src/.git
cmake -S build-fifowarn-archive-src/engine -B build-fifowarn-archive \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-fifowarn-archive -j2 --target core_app
ctest --test-dir build-fifowarn-archive -N \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'

git clone --no-hardlinks --branch animation-fifo-overflow-warning \
  "$PWD" build-fifowarn-clean-src
cmake -S build-fifowarn-clean-src/engine -B build-fifowarn-clean-src/r \
  -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON -DENGINE_RHI_BACKEND=vulkan \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin
cmake --build build-fifowarn-clean-src/r -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-fifowarn-clean-src/r \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

archive 注册 0 不计 PASS；clean 必须 **2/2 PASS**。保留证据后删除三个固定顶层临时目录。

- [ ] **Step 5: 合并复验与普通推送**

```bash
cd /home/timeshift/opensource/break
git fetch origin master
git status --short
git rev-parse HEAD origin/master
```

远端前进则普通集成，禁止强推。可 fast-forward 时：

```bash
git merge --ff-only animation-fifo-overflow-warning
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

追加最终生产 SHA、本地/合并/审查/archive/clean 和实际远端状态，规格状态改为已实施、审查并推送。纯收据提交后七项合同必须 **7/7 PASS**，普通推送并核对 `ls-remote`；不循环等待收据提交自身 CI。

- [ ] **Step 7: 清理本切片**

```bash
cd /home/timeshift/opensource/break
git worktree remove .worktrees/animation-fifo-overflow-warning
git worktree prune
git branch -d animation-fifo-overflow-warning
git status --short --branch
```

只删除本切片 SDD 和工作树，保留 sibling。八项活动执行窗口、同时活动动画、复杂 flags、独立 transition、deferred queue、真实 GPU、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
