# Aspect 迁移 automatic-encoder 直接探针 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用公开 Aspect API 证明非零 automatic-encoder 历史在显式身份迁移失败时保留、成功时清零，并关闭既有终审 Minor 的覆盖缺口。

**Architecture:** 只在 `test_break_online_aspect.c` 复用现有迁移 fixture，以自动编码和只读显式 epoch 控制包观察 high-water/hash。生产代码只有探针揭示真实缺陷时才改；文档和状态台账保持既有能力边界。

**Tech Stack:** C11、BRA2、CTest、Snowflake 既有 Session、Clang ASan/UBSan/LSan、TSan。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-26-aspect-migration-automatic-encoder-probes-design.md`。
- 工作树：`.worktrees/aspect-encoder-probes`，分支 `aspect-encoder-probes`。
- 不改变公共 API、BRA1/BRA2 字节、epoch 规则、AOI/Session 编排或 Snowflake。
- 不新增 CTest 注册项或状态台账交付行；direct 预期 **28→30**，台账保持 **70 delivered + 14 open + 32 kept**。
- 正确实现直接 GREEN 时不得伪造生产 RED；用临时变异验证敏感性并精确恢复，变异不提交。
- 全量运行使用 `TMPDIR=/dev/shm`，显式构建 fuzz targets，包含 `fuzz_editor_remote`。
- 不实现自动迁移、跨 Store/World、多连接协调或共享 live World；QNX 与 `#326` 不在本切片归因。

---

### Task 1: 公开 API 直接探针与变异验证

**Files:**
- Test: `engine/tests/test_break_online_aspect.c:1047-1613`
- Modify only on demonstrated failure: `engine/src/network/break_online_aspect.c:340-475`

**Interfaces:**
- Consumes: `prepare_migration_record`、`make_migration_fixture`、`destroy_migration_fixture`、`break_aspect_encode`、`break_aspect_encode_with_epoch`、`break_aspect_object_migrate_identity`。
- Produces: `aspect_identity_migration_resets_nonzero_automatic_encoder_history` 和 `aspect_identity_migration_rejection_preserves_automatic_encoder_history`；无新公共接口。

- [ ] **Step 1: 隔离工作树与 direct 基线**

```bash
git worktree add .worktrees/aspect-encoder-probes -b aspect-encoder-probes
cd .worktrees/aspect-encoder-probes
cmake -S engine -B build-aspect-encoder-probes \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-aspect-encoder-probes -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link \
  test_public_api_cpp20
ctest --test-dir build-aspect-encoder-probes --output-on-failure \
  -R '^test_break_online_aspect$'
```

预期 **28/28 PASS**。若非 28，先核对是否遗漏既有提交，不修改断言适应错误基线。

- [ ] **Step 2: 添加非零历史与 fresh/replay 断言 helper**

在迁移成功测试前加入以下三个 helper。它们全部使用公开 API，不读取 `AspectObject`：

```c
static void seed_migration_automatic_history(
    AspectMigrationFixture *fixture, const AspectMigrationRecord *record,
    u8 *epoch_two, usize *epoch_two_size)
{
    u8 baseline[256];
    usize baseline_size = 0u;
    *epoch_two_size = 0u;
    ASSERT_EQ(break_aspect_set_u32(fixture->remote, record->handle, 2u, 300u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(fixture->remote, record->handle,
                                  UINT64_C(1) << 1u, BREAK_ASPECT_BASELINE,
                                  baseline, sizeof(baseline), &baseline_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(baseline_size, record->replay_size);
    ASSERT_TRUE(memcmp(baseline, record->replay, baseline_size) == 0);
    ASSERT_EQ(break_aspect_encode(fixture->remote, record->handle, 0u,
                                  BREAK_ASPECT_DORMANT, epoch_two, 256u,
                                  epoch_two_size), BREAK_RUNTIME_OK);
}

static void assert_migration_automatic_fresh(
    AspectMigrationFixture *fixture, BreakOnlineHandle target)
{
    u8 automatic[256], control[256];
    usize automatic_size = 0u, control_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_set_u32(fixture->remote, target, 2u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode(fixture->remote, target, UINT64_C(1) << 1u,
                                  BREAK_ASPECT_BASELINE, automatic,
                                  sizeof(automatic), &automatic_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  fixture->remote, target, UINT64_C(1) << 1u,
                  BREAK_ASPECT_BASELINE, 1u, control, sizeof(control), &control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(automatic_size, control_size);
    ASSERT_TRUE(memcmp(automatic, control, control_size) == 0);
    ASSERT_EQ(break_aspect_apply(fixture->remote, automatic, automatic_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, target), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, target, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 7u);
}

static void assert_migration_automatic_preserved(
    AspectMigrationFixture *fixture, const AspectMigrationRecord *record,
    const u8 *previous, usize previous_size, u64 previous_epoch,
    u8 *next, usize *next_size)
{
    u8 replay[256], control[256];
    usize replay_size = 0u, control_size = 0u;
    u32 health = 0u;
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  fixture->remote, record->handle, 0u, BREAK_ASPECT_DORMANT,
                  previous_epoch, replay, sizeof(replay), &replay_size), BREAK_RUNTIME_OK);
    ASSERT_EQ(replay_size, previous_size);
    ASSERT_TRUE(memcmp(replay, previous, previous_size) == 0);
    ASSERT_EQ(break_aspect_encode(fixture->remote, record->handle, 0u,
                                  BREAK_ASPECT_DORMANT, next, 256u, next_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_encode_with_epoch(
                  fixture->remote, record->handle, 0u, BREAK_ASPECT_DORMANT,
                  previous_epoch + 1u, control, sizeof(control), &control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(*next_size, control_size);
    ASSERT_TRUE(memcmp(next, control, control_size) == 0);
    ASSERT_EQ(break_aspect_object_identity(fixture->remote, record->handle), record->identity);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, record->handle), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 2u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
    ASSERT_EQ(break_aspect_schema_hash(fixture->remote), fixture->schema_hash);
    ASSERT_EQ(break_aspect_apply(fixture->remote, record->replay, record->replay_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(fixture->remote, record->conflict, record->conflict_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, record->handle, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 300u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, record->handle), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, record->handle), 2u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, record->handle), 1u);
}
```

这些 helper 通过完整 BRA2 包比较观察 epoch，不能沿用 BRA1 的 `packet[20]` epoch 偏移；同时直接断言 `automatic[28] == 1`、`next[28] == previous_epoch + 1`，避免只比较同一编码器生成的控制包。

- [ ] **Step 3: 添加成功与失败两个直接测试**

成功测试分别建立 source 的非零历史；异槽时还给旧 target 建立历史后 destroy，再迁移到 generation 3：

```c
TEST(aspect_identity_migration_resets_nonzero_automatic_encoder_history)
{
    u32 same_slot;
    for (same_slot = 0u; same_slot < 2u; ++same_slot) {
        AspectMigrationFixture fixture;
        AspectMigrationRecord old_target;
        BreakOnlineHandle source, target;
        u8 history[256];
        usize history_size = 0u;
        ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
        source = fixture.source.handle;
        seed_migration_automatic_history(&fixture, &fixture.source,
                                         history, &history_size);
        target = source;
        target.generation = 2u;
        if (!same_slot) {
            target.index = 1u;
            target.generation = 1u;
            ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                                 target, UINT64_C(48), &old_target));
            seed_migration_automatic_history(&fixture, &old_target,
                                             history, &history_size);
            ASSERT_EQ(break_aspect_object_destroy(fixture.remote, target), BREAK_RUNTIME_OK);
            target.generation = 3u;
        }
        ASSERT_EQ(break_aspect_object_migrate_identity(
                      fixture.remote, source, target, fixture.source.identity),
                  BREAK_RUNTIME_OK);
        assert_migration_fresh_target(&fixture, target);
        assert_migration_automatic_fresh(&fixture, target);
        ASSERT_EQ(break_aspect_apply(fixture.remote, fixture.source.replay,
                                     fixture.source.replay_size), BREAK_RUNTIME_STALE);
        destroy_migration_fixture(&fixture);
    }
}
```

失败测试先以 `target.generation=3` 触发同槽 STALE，再准备具有独立 automatic 历史的 used target 触发异槽 REJECTED。每次失败后调用上述 preservation helper：source 的 previous epoch 从 2 增至 3，used target 保持 epoch 2。注册测试入口：

```c
TEST(aspect_identity_migration_rejection_preserves_automatic_encoder_history)
{
    AspectMigrationFixture fixture;
    AspectMigrationRecord used_target;
    BreakOnlineHandle source, target;
    u8 epoch_two[256], epoch_three[256], epoch_four[256], target_next[256];
    usize epoch_two_size = 0u, epoch_three_size = 0u;
    usize epoch_four_size = 0u, target_next_size = 0u;
    ASSERT_TRUE(make_migration_fixture(&fixture, 0u, 1u));
    source = fixture.source.handle;
    target = source;
    target.generation = 3u;
    seed_migration_automatic_history(&fixture, &fixture.source,
                                     epoch_two, &epoch_two_size);
    ASSERT_EQ(break_aspect_object_migrate_identity(
                  fixture.remote, source, target, fixture.source.identity),
              BREAK_RUNTIME_STALE);
    assert_migration_automatic_preserved(&fixture, &fixture.source,
                                         epoch_two, epoch_two_size, 2u,
                                         epoch_three, &epoch_three_size);

    target.index = 1u;
    target.generation = 1u;
    ASSERT_TRUE(prepare_migration_record(fixture.authoritative, fixture.remote,
                                         target, UINT64_C(48), &used_target));
    seed_migration_automatic_history(&fixture, &used_target,
                                     epoch_two, &epoch_two_size);
    ASSERT_EQ(break_aspect_object_migrate_identity(
                  fixture.remote, source, target, fixture.source.identity),
              BREAK_RUNTIME_REJECTED);
    assert_migration_automatic_preserved(&fixture, &fixture.source,
                                         epoch_three, epoch_three_size, 3u,
                                         epoch_four, &epoch_four_size);
    assert_migration_automatic_preserved(&fixture, &used_target,
                                         epoch_two, epoch_two_size, 2u,
                                         target_next, &target_next_size);
    destroy_migration_fixture(&fixture);
}
```

在 `TEST_MAIN_BEGIN()` 的两个既有迁移成功测试之后加入两个 `RUN_TEST`，不得增加 CMake `add_test`。

- [ ] **Step 4: 运行 direct 和 focused GREEN**

```bash
cmake --build build-aspect-encoder-probes -j2 --target test_break_online_aspect
./build-aspect-encoder-probes/test_break_online_aspect
TMPDIR=/dev/shm ctest --test-dir build-aspect-encoder-probes \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
```

预期 direct **30/30**、focused **5/5**。若正确实现未通过，先保留失败输出并用 systematic-debugging 归因；只有确认生产缺陷才做最小修复，测试不得改成接受旧 epoch。

- [ ] **Step 5: 临时变异取得区分性 RED，再恢复**

仅当生产文件相对 HEAD 无修改时执行。先记录 `sha256sum engine/src/network/break_online_aspect.c`。第一处临时变异在 `initialize_migrated_object` 的 `memset` 前后保存并恢复目标 `encoder_epoch/hash`：

```c
u64 encoder_epoch = object->encoder_epoch;
u64 encoder_hash = object->encoder_hash;
memset(object, 0, sizeof(*object));
object->encoder_epoch = encoder_epoch;
object->encoder_hash = encoder_hash;
```

重编并运行 direct，预期成功探针 RED。精确反向后，在同槽错误下一代返回前临时加入：

```c
source_object->encoder_epoch = 0u;
source_object->encoder_hash = 0u;
```

重编并运行 direct，预期失败探针 RED。精确反向，随后必须：

```bash
sha256sum engine/src/network/break_online_aspect.c
git diff --exit-code -- engine/src/network/break_online_aspect.c
cmake --build build-aspect-encoder-probes -j2 --target test_break_online_aspect
./build-aspect-encoder-probes/test_break_online_aspect
```

预期恢复后 **30/30**。若之前确有生产修复，不覆盖修复；使用独立补丁反向法并记录实际哈希，不套用上述 `git diff --exit-code`。

- [ ] **Step 6: 提交直接探针**

```bash
git diff --check
git add engine/tests/test_break_online_aspect.c
git commit -m "test: cover aspect migration automatic encoder history"
```

若探针揭示并修复生产缺陷，把实现加入同一提交前的 focused 复验，提交信息改为 `fix: reset migrated aspect encoder history`，并如实记录最初 RED。

### Task 2: 文档、完整门禁、审查与推送

**Files:**
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Test: `engine/tests/test_status_ledger.py`（预期不改）

**Interfaces:**
- Consumes: Task 1 的真实 direct/focused/变异输出及测试提交 SHA。
- Produces: 可审计的覆盖证据和最终普通 fast-forward 推送；无新运行时接口。

- [ ] **Step 1: 更新现有设计与追加状态**

在 automatic epoch 与显式迁移章节补充两个测试名，明确直接验证非零历史 reset/preservation。`missing_capabilities.md` 和 `cryengine_parity_status.md` 追加当前证据，不篡改历史计数；`Implementation_Status.md` 记录实际 RED/GREEN、变异、测试 SHA 和开放边界。不得新增 delivered/open/kept 行，不把 direct **30/30** 写成新能力。

```bash
python3 engine/tests/test_status_ledger.py
python3 engine/tests/verify_status_ledger.py
git diff --check
```

预期 **70 rows、0 findings**；若 tree contract 因文档表述失败，只修正对应文档，不降低台账合同。

- [ ] **Step 2: Clang ASan+UBSan+LSan 与纯库 TSan**

```bash
CC=clang CXX=clang++ cmake -S engine -B build-aspect-encoder-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-aspect-encoder-asan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-aspect-encoder-asan --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'

CC=clang CXX=clang++ cmake -S engine -B build-aspect-encoder-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-aspect-encoder-tsan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-aspect-encoder-tsan \
  --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication)$'
```

预期 sanitizer focused **5/5**、纯库 TSan **2/2**，零 sanitizer 报告。

- [ ] **Step 3: 完整构建、未过滤 CTest 与 fuzz**

构建默认全部目标和显式 fuzz targets（CI 列表加 `fuzz_editor_remote`）：

```bash
cmake --build build-aspect-encoder-probes -j2
cmake --build build-aspect-encoder-probes -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_asset_gltf fuzz_decode_image fuzz_vfs_pak \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_break_online_voice \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_crash_symbols \
  fuzz_crash_record fuzz_crash_cluster fuzz_update_manifest fuzz_http_head \
  fuzz_break_xml fuzz_runtime_metrics_retry_load fuzz_runtime_metrics_decompress \
  fuzz_prediction_wire fuzz_break_combat_wire fuzz_physics_replay_context \
  fuzz_core_app_character_prediction fuzz_core_app_identity_shared \
  fuzz_projectile_replica fuzz_editor_remote \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache
TMPDIR=/dev/shm ctest --test-dir build-aspect-encoder-probes \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-aspect-encoder-probes \
  --output-on-failure --no-tests=error -j2 -L fuzz
```

以实际注册数为准，预期较上一切片仍为 **731 registered**，其中四个既有条件 SKIP 不冒充 PASS；独立 fuzz 预期 **37/37**。任何 FAIL/Not Run 先归因，不能沿用旧 SHA 收据。

- [ ] **Step 4: 七项合同、最终 HEAD archive 与独立审查**

```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-encoder-probes \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

最终提交后先验证无 `.git` 的 HEAD archive 能 configure/build `core_app`。这两个 compat/config CTest 有意只在真实 Git checkout 注册，直接脚本也会 fail-closed，因此不得在无 `.git` 归档中把它们写成 PASS：

```bash
archive=/home/timeshift/opensource/break/build-aspect-encoder-archive
archive_build=/home/timeshift/opensource/break/build-aspect-encoder-receipt
rm -rf "$archive" "$archive_build"
mkdir -p "$archive"
git archive HEAD | tar -x -C "$archive"
cmake -S "$archive/engine" -B "$archive_build" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$archive_build" -j2 --target core_app
```

再用独立、真实 Git clean checkout 检出同一个完整 HEAD SHA，运行原生注册的 compat/config 合同：

```bash
head=$(git rev-parse HEAD)
checkout=/home/timeshift/opensource/break/build-aspect-encoder-clean-checkout
receipt="$checkout/build-aspect-encoder-clean-receipt"
rm -rf "$checkout" "$receipt"
git clone --no-hardlinks --no-checkout /home/timeshift/opensource/break "$checkout"
git -C "$checkout" checkout --detach "$head"
test -e "$checkout/.git"
cmake -S "$checkout/engine" -B "$receipt" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$receipt" -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir "$receipt" --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

预期 archive 构建 exit 0、clean checkout **2/2**。逐任务和 whole-branch 审查必须检查 BRA2 包比较、自动历史是否非零、source/target 两条拒绝路径、变异恢复和文档边界；Important/Critical 修复后重跑受影响门禁。

- [ ] **Step 5: 提交文档、推送并记录实际远端结果**

```bash
git add docs/design/online_session_network.md \
  docs/design/ecs_snapshot_replication_aoi.md docs/design/runtime_network.md \
  docs/cross_engine/missing_capabilities.md \
  docs/cross_engine/cryengine_parity_status.md docs/Implementation_Status.md
git commit -m "docs: record aspect encoder migration probes"
cd /home/timeshift/opensource/break
git merge --ff-only aspect-encoder-probes
git push origin master
git rev-parse HEAD
git ls-remote origin refs/heads/master
git status --short --branch
```

若远端已前进，停止自动推送并检查真实分叉，不强推。按实际 `gh run list --commit <HEAD>` 和逐项 job 记录 CI/Windows/Proton/QUIC/Snowflake；取消、skip、NOT RUN 分开。收据若形成新提交，在收据 HEAD 重跑合同门禁并普通推送，不循环等待纯收据工作流。清理仅限本切片 worktree/build/branch。自动/跨 World 迁移、多连接协调、共享 live World、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
