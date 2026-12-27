# core_app 零冷却自动开火 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为正式 core_app remote input 增加显式零冷却自动开火，按住期间每个新接受快照最多追加一个 BRCF，默认单发、队列/ACK/服务端裁决不变。

**Architecture:** ActionMap eval 提供 fire_held；自动模式在快照事件应用完后统一提交 deferred edge 或一个 repeat。复用既有 RemoteFireSlot/FIFO/sequence/SHOT ACK/compaction，CLI 只对带 scenario 的正式 remote client 开放。

**Tech Stack:** C11、CoreAppInput/ActionMap、BRCF/BRCE、core_app TLS/AUTH、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-27-core-app-auto-fire-design.md`。
- 工作树 `.worktrees/core-app-auto-fire`，分支 `core-app-auto-fire`。
- 仅当前 core_app 固定 **fire_interval_ticks=0** 武器；非零冷却通用节奏、协商和拒绝回执不在本切片，服务端武器/冷却不改。
- 新内部 API：`BreakRuntimeError core_app_remote_input_set_automatic_fire(CoreAppRemoteInput *, bool)`，默认 false，NULL INVALID。
- 自动模式每快照最多一个 slot：deferred physical edge 优先且不双发；否则 fire_held且未quit才一个 repeat。press+release同快照仍一个 edge；stale snapshot 不追加。
- `fire_edges` 只计 physical edge，新 `fire_repeats` 计 repeat，`fire_backpressure` 计容量满的非致命 repeat 跳过；旧 pending/sequence/ACK/compaction/done 不变。
- Physical edge 保持既有 OVERLOAD；repeat 满时不得覆盖旧 slot或使 snapshot 失败。
- `--auto-fire` 仅 `--connect` + 输入 scenario 有效，其它用法明确 CLI 错误；旧 stats 字段顺序不变，新字段追加。
- BRCF/BRCE/BRPJ、消息 ID、Snowflake、客户端伤害不变。新增 CTest **1**，**732→733**；台账 **75→76 delivered、14 open、32 kept**。
- 严格 TDD，变异精确恢复；QNX、`#326`、共享 live World 和完整 parity 不在本切片。

---

### Task 1: 快照自动调度、统计与背压

**Files:**
- Modify: `engine/apps/core_app/core_app_actions.h:31-37`
- Modify: `engine/apps/core_app/core_app_actions.c:130-192`
- Modify: `engine/apps/core_app/core_app_remote_input.h:8-20,64-71`
- Modify: `engine/apps/core_app/core_app_remote_input.c`
- Test: `engine/tests/test_core_app_remote_input.c`
- Create: `engine/tests/data/core_app_remote_auto_fire.scenario`

**Interfaces:**
- Produces: `core_app_actions_fire_down`、`core_app_remote_input_set_automatic_fire`、`fire_repeats/fire_backpressure`。
- Consumes: `break_kernel_action_map_eval`、`append_fire`、`apply_event`、`compact_fire_prefix`。

- [ ] **Step 1: 基线与测试 scenario**

```bash
cd /home/timeshift/opensource/break/.worktrees/core-app-auto-fire
cmake -S engine -B build-core-app-auto-fire \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-core-app-auto-fire -j2 --target \
  test_core_app_remote_input test_core_app_remote_driver core_app
./build-core-app-auto-fire/test_core_app_remote_input
ctest --test-dir build-core-app-auto-fire -N | tail -1
```

记录 remote input 基线内部数和 CTest 732。创建 scenario：

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
1 key mouse-left 1
6 key mouse-left 0
7 quit
```

- [ ] **Step 2: 写直接 RED**

新增测试并注册：

- `automatic_fire_repeats_once_per_snapshot_until_release`：setter(NULL) INVALID；启用后逐 tick 接受 1..7，逐次 prepare/mark_sent。精确请求 view_tick/sequence=1..5，fire_edges=1、fire_repeats=4、pending=5；tick 6/7 无新请求。ACK transaction 1..5 后 pending=0、done=true。默认输入同 scenario 只 edge=1/repeat=0。
- `automatic_fire_same_tick_release_disable_and_stale_are_atomic`：临时 scenario 同 tick press+release仍只 edge；重复 snapshot STALE 不改变统计/FIFO；disable 后新快照不 repeat，旧请求可 ACK 完成。
- `automatic_fire_capacity_backpressure_preserves_fifo`：用现有 `write_text` 创建只有 press、没有 release/quit 的临时 scenario；按住且不 ACK，接受超过 `CORE_APP_SCENARIO_MAX_EVENTS` 个递增 snapshot。结果始终 OK，fire_count/pending 不超过容量，额外快照只增加 backpressure，既有请求 sequence/ACK 顺序不变。既有 physical-edge 容量测试保持 RED/GREEN 基线。

先构建运行，缺 setter/字段/自动行为应真实 RED；不得添加 stub。

- [ ] **Step 3: 实现 ActionMap down 与快照调度**

`core_app_actions_fire_down` 调用 `break_kernel_action_map_eval`，输出 FIRE.down，参数失败返回 INVALID。input 私有增加 automatic/fire_held/deferred_edge 和统计字段。

将 `append_fire` 改为接收 `bool automatic_repeat`：容量检查先于任何写入；repeat 时增加 repeats，否则增加 edges；两者 pending++。默认 apply_event 路径仍只在 pressed 时 `append_fire(false)`。

自动路径每次 key/pad 事件后更新 fire_held；pressed 时只记 deferred_edge。`accept_snapshot` 事件循环完成后：

```c
if (input->automatic_fire) {
    bool appended = false;
    if (input->deferred_fire_edge) {
        BreakRuntimeError result = append_fire(input, false);
        if (result != BREAK_RUNTIME_OK) return result;
        input->deferred_fire_edge = false;
        appended = true;
    }
    if (!appended && input->fire_held && !input->stats.quit_requested) {
        if (input->fire_count == CORE_APP_SCENARIO_MAX_EVENTS) {
            input->stats.fire_backpressure++;
        } else {
            BreakRuntimeError result = append_fire(input, true);
            if (result != BREAK_RUNTIME_OK) return result;
        }
    }
}
```

关闭 automatic 只影响未来调度，不清旧 slots。物理 edge 即使同快照 release 也提交；repeat 在 release/quit 后不再发生。

- [ ] **Step 4: GREEN、变异与提交**

运行 remote input 全量及既有 remote driver/核心构建。临时“自动仍立即 append”“edge 后再 repeat”“release 不清 held”分别使对应测试 RED；恢复后全部通过。

```bash
git add engine/apps/core_app/core_app_actions.h engine/apps/core_app/core_app_actions.c \
  engine/apps/core_app/core_app_remote_input.h engine/apps/core_app/core_app_remote_input.c \
  engine/tests/test_core_app_remote_input.c \
  engine/tests/data/core_app_remote_auto_fire.scenario
git commit -m "feat: add snapshot-driven automatic fire input"
```

### Task 2: CLI/remote 接线与真实五发对照

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h:18-49,144-186`
- Modify: `engine/apps/core_app/core_app_remote.c:580-597,3403-3418,3620-3705`
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/tests/test_core_app_remote_launch.cmake`
- Modify: `engine/tests/test_core_app_remote_server_launch.cmake`
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Create: `engine/tests/test_core_app_remote_auto_fire.cmake`
- Create: `engine/tests/data/core_app_remote_auto_fire_production.scenario`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/superpowers/specs/2026-12-27-core-app-auto-fire-design.md`
- Modify: `docs/superpowers/plans/2026-12-27-core-app-auto-fire.md`

**Interfaces:**
- Consumes: Task 1 setter/stats、`CoreAppRemoteConfig`、既有 launcher。
- Produces: `CoreAppRemoteConfig.automatic_fire`、`--auto-fire`、remote stats 尾部新字段。

- [ ] **Step 1: 写 CLI 和真实回路 RED**

生产客户端 `core_app_remote_auto_fire_production.scenario` 逐字继承 working reference 的 header、tick 55 `mouse-move` 和 tick 400 quit，仅把 tick 60 press 后的 release 改为 tick 65。直接 Task 1 测试继续使用 tick 1/6 fixture；生产测试复用动态 `core_app_remote_fire_view_server.scenario` 与同一 `core_app_remote_fire.bindings`，避免 TLS/AUTH 首 snapshot 跳过早期输入。新 CTest 在同一 WORK_DIR 下分别运行 auto/default 两组合法真实 server+remote，预写 fire.report readiness，server launcher `COMBAT_PROJECTILE=0`，client launcher 传入该生产 scenario 和 bindings。

auto 组 `CLIENT_AUTO_FIRE=ON`，预期 `combat_shots=5`、fire_edges=1、fire_repeats=4、requests=ACK=5、pending=0、backpressure=0；default 组 shots=1、repeat=0、requests=ACK=1。两组的 BRCE SHOT/DAMAGE 行数分别为 5/1。release 只停止新 repeat，已排队 slot 可在 presented World 后续对齐时发送；同批 send 可共享 view_tick，跨批不得回退。测试断言 send 数量、sequence=1..N、view_tick 不回退，不固定发送 tick；最终 repeat=4 和五发证明 release 后没有新调度。

另执行无 scenario 的正式 remote CLI，预期 exit 2 且 stderr 含 `--auto-fire requires --scenario`；不带 connect 的 `--auto-fire` 也失败。CTest 注册 `test_core_app_network_remote_auto_fire`，labels `network;snowflake;core_app;combat`，TIMEOUT=180，总数 733。

先实现测试脚本/注册并运行：缺 CLI/统计时 RED，不得用测试客户端伪造五发。

- [ ] **Step 2: 生产配置与 stats 接线**

`CoreAppRemoteConfig` 和 `CoreAppRemoteStats` 末尾分别增加 automatic_fire、fire_repeats/fire_backpressure。remote open 在 input 创建后与 invert/latch 一起调用 Task 1 setter；remote_input_write_stats 复制两个新计数。最终 `network_client_stats` 仅在末尾追加：

```text
fire_repeats=%llu fire_backpressure=%llu
```

main 解析 `--auto-fire` 时设置 `remote_config.automatic_fire=true`、`net_option_seen=true`、`remote_option_seen=true`。在 remote_endpoint 校验中加入：

```c
if (remote_config.automatic_fire && !remote_config.scenario_path)
    return cli_error("--auto-fire requires --scenario");
```

现有 remote_option_seen 负责无 connect 错误，不增加服务端配置。

launcher：CLIENT_AUTO_FIRE 为 true 时给正式 remote 命令追加 `--auto-fire`；server launcher 默认仍 `--combat-projectile`，只有显式 `COMBAT_PROJECTILE=0` 时省略它，旧测试不变。

- [ ] **Step 3: GREEN、回归与变异**

构建 core_app/remote driver，运行新 CTest及既有 remote input、remote fire、projectile production、CLI contract。临时不调用 setter，新 auto 组应变回 1 发 RED；临时把 repeat 也计入 fire_edges，统计断言 RED。精确恢复后新 CTest和回归全绿。

```bash
git add engine/apps/core_app/core_app_remote.h engine/apps/core_app/core_app_remote.c \
  engine/apps/core_app/main.c engine/tests/test_core_app_remote_launch.cmake \
  engine/tests/test_core_app_remote_server_launch.cmake \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/tests/test_core_app_remote_auto_fire.cmake \
  engine/tests/data/core_app_remote_auto_fire_production.scenario engine/CMakeLists.txt \
  docs/superpowers/specs/2026-12-27-core-app-auto-fire-design.md \
  docs/superpowers/plans/2026-12-27-core-app-auto-fire.md
git commit -m "feat: enable automatic fire in remote core app"
```

### Task 3: 文档、审查与完整门禁

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Tasks 1–2 实际 SHA、RED/GREEN、变异和计数。
- Produces: 第 76 个 delivered 行，明确通用非零冷却仍开放。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

以 Task 1 实际 SHA 新增 `core_app 零冷却自动开火` 行；先只改合同，预期缺交付行 **1 finding**，同步文档后两个台账半边 **76 rows、0 findings**，开放行 14 不变。

文档明确默认 off、快照调度、edge/repeat/backpressure、CLI 限制、真实5比1对照、服务端零冷却不变；不得写成通用非零冷却/完整 ActionMap/自动武器协商已交付。

- [ ] **Step 2: Sanitizer、完整构建与测试**

使用以下完整 sanitizer 命令：

```bash
CC=clang CXX=clang++ cmake -S engine -B build-core-app-auto-fire-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-core-app-auto-fire-asan -j2 --target \
  test_core_app_remote_input test_core_app_remote_driver
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-core-app-auto-fire-asan --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_remote_input|test_core_app_remote_driver)$'
report=$(mktemp /dev/shm/core-app-auto-fire-asan-report.XXXXXX)
trap 'rm -f "$report"' EXIT
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ./build-core-app-auto-fire-asan/test_core_app_remote_driver --self-test "$report"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ./build-core-app-auto-fire-asan/test_core_app_remote_driver --prediction-view-self-test
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ./build-core-app-auto-fire-asan/test_core_app_remote_driver --prediction-context-self-test
CC=clang CXX=clang++ cmake -S engine -B build-core-app-auto-fire-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=OFF -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-core-app-auto-fire-tsan -j2 --target test_core_app_remote_input
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-core-app-auto-fire-tsan \
  --output-on-failure --no-tests=error -R '^test_core_app_remote_input$'
```

ASan+UBSan+LSan 的实际验收是 **remote_input CTest 1/1 + 三个 driver 直接自检各 exit 0**，TSan **1/1**，均无诊断。保留上述 driver 目标构建和原 CTest 选择器；该选择器及 `ctest -N` 只匹配 remote_input、`Total Tests: 1`，因为 `test_core_app_remote_driver` 在 CMake 中只有 `add_executable`、没有 `add_test`。不得写成 **2/2 CTest**，也不得为凑数新增注册而改变完整 **733** 总数。默认树构建全部目标和 30 个显式 fuzz targets，运行完整 CTest、独立 fuzz、七项合同：

```bash
cmake --build build-core-app-auto-fire -j2
cmake --build build-core-app-auto-fire -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-core-app-auto-fire \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-core-app-auto-fire \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-core-app-auto-fire \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项 **7/7**。

- [ ] **Step 3: 独立审查与 clean 验证**

逐任务和 whole-branch 审查：默认路径零变化、ActionMap down、同快照 atomic、release/quit/stale、容量与 FIFO、统计兼容、CLI 负路径、真实 server/client 和通用节奏边界。Critical/Important 修复并复审。

最终代码 HEAD 做无 `.git` archive core_app 构建；clean Git checkout 使用 `build-af-clean`、checkout 内 `r` 构建目录，保留 256/260 路径边界。两树 Snowflake/network ON/OpenGL，clean compat/config **2/2**；archive 未注册合同不写 PASS：

```bash
head=$(git rev-parse HEAD)
archive=$PWD/build-auto-fire-archive
archive_build=$PWD/build-auto-fire-archive-build
rm -rf "$archive" "$archive_build"
mkdir -p "$archive"
git archive "$head" | tar -x -C "$archive"
test ! -e "$archive/.git"
cmake -S "$archive/engine" -B "$archive_build" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$archive_build" -j2 --target core_app
checkout=$PWD/build-af-clean
receipt="$checkout/r"
rm -rf "$checkout"
git clone --no-hardlinks --no-checkout \
  /home/timeshift/opensource/break/.worktrees/core-app-auto-fire "$checkout"
git -C "$checkout" checkout --detach "$head"
test -e "$checkout/.git"
test "$(git -C "$checkout" rev-parse HEAD)" = "$head"
cmake -S "$checkout/engine" -B "$receipt" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$receipt" -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir "$receipt" --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

- [ ] **Step 4: 提交、推送与远端收据**

最终文档提交后复跑七项合同，主工作树普通集成并核对 SHA，绝不强推。按实际 run/job/steps 记录 CI、Windows、Proton、Snowflake/QUIC，success 但测试 skipped 仍 NOT RUN。纯收据提交复验合同并普通推送，不循环等待其 CI。只清理本切片资源。

通用非零冷却自动武器、修饰键/hold ActionMap、真实 muzzle、共享 live World、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
