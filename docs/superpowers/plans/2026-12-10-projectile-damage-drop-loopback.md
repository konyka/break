# 弹丸衰减生产 CLI 与真实回路 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为既有弹丸距离衰减增加正式 core_app CLI，并以独立 Snowflake 客户端验证最小伤害钳制、延迟事件、去重和死亡，同时保持旧回路逐字兼容；非钳制公式由既有手算领域/Session 用例覆盖。

**Architecture:** 严格解析直接写入已有 `CoreAppNetTransportConfig` 尾字段，不新增领域配置或网络消息。测试客户端参数化现有 projectile 场景，新模式复用同一 TLS/AUTH/BRCF/BRCE/Aspect 数据流，以可信服务端 drop=1000/minimum=0 将每次有效伤害钳到 5。

**Tech Stack:** C11、`core_app`、既有 `BreakCombatSession`、固定 Snowflake、CMake/CTest、项目 test framework、ASan+UBSan/LSan、适用库级 TSan。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-projectile-damage-drop-loopback-design.md`；参考和现有衰减语义来自 `2026-12-10-projectile-damage-drop-design.md`，没有新的动态参考证据。
- 工作区为外部管理的 `.worktrees/cryengine-projectile-remote` detached HEAD；保留原 worktree，不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不修改其源码，不改 BRCF/BRCE、registry 或既有 golden。
- 两个 CLI 字段直接写入已经尾部追加的 `projectile_damage_drop_per_meter` 与 `projectile_damage_drop_min_distance`；不新增 CVar、环境变量、客户端请求字段或生产客户端能力。
- 旧 `combat-projectile` 报告和服务端断言逐字不变；新场景使用独立工作目录，不复制第二份网络实现。
- 新场景的真实命中距发射原点大于零，drop=1000/minimum=0 使每发有效伤害稳定钳到 5。双方会移动，不得把静态 runtime 的命中距离扩展为逐发固定非钳制期望；普通公式仍由手算领域/Session 用例验证。
- 每个生产行为先取得真实 RED；编译/参数缺失 RED 后，还要取得可执行行为 RED。变异实际 RED 后精确恢复，不修改断言或提高超时来掩盖失败。
- 文档只记录实际结果；完整 CryENGINE parity、弹丸复制/预测、共享可变权威 World、动态参考差分、真实 GPU、跨机和实体平台继续未完成。

---

### Task 1: 严格 CLI 解析、帮助和构建前提

**Files:**
- Modify: `engine/apps/core_app/main.c:1-25,29-97,191-202,364-383,420-570,813-860`
- Modify: `engine/tests/test_core_app_target_contract.cmake:28-62,110-129`

**Interfaces:**
- Consumes: 现有 `take_value`、`kValueOptions`、`CoreAppNetTransportConfig.projectile_damage_drop_*`、`projectile_option_seen` 和既有 combat/network 前提。
- Produces: 两个正式选项及静态解析器；不改变公共结构布局。

```text
--combat-projectile-damage-drop-per-meter F
--combat-projectile-damage-drop-min-distance F
```

- [x] **Step 1: 先写帮助、非法值、前提与无 transport RED**

在 target contract 的帮助检查中加入两个完整选项名。联网分支加入：

```cmake
expect_exit(drop_requires_projectile 2 --combat-projectile-damage-drop-per-meter 1)
expect_last_error(drop_requires_projectile
    "--combat-projectile-damage-drop requires --combat-projectile")
expect_exit(drop_rejects_nan 2 --combat-projectile-damage-drop-per-meter NaN)
expect_last_error(drop_rejects_nan
    "invalid --combat-projectile-damage-drop-per-meter value")
expect_exit(drop_rejects_inf 2 --combat-projectile-damage-drop-min-distance=inf)
expect_last_error(drop_rejects_inf
    "invalid --combat-projectile-damage-drop-min-distance value")
expect_exit(drop_rejects_tail 2 --combat-projectile-damage-drop-per-meter 1x)
expect_last_error(drop_rejects_tail
    "invalid --combat-projectile-damage-drop-per-meter value")
expect_exit(drop_rejects_overflow 2 --combat-projectile-damage-drop-min-distance 1e30)
expect_last_error(drop_rejects_overflow
    "invalid --combat-projectile-damage-drop-min-distance value")
expect_exit(drop_missing_value 2 --combat-projectile-damage-drop-min-distance)
expect_last_error(drop_missing_value
    "invalid --combat-projectile-damage-drop-min-distance value")
```

无 transport 分支用 `--combat-projectile-damage-drop-per-meter=1` 执行，期望退出 2 且错误精确为 `--combat-projectile-damage-drop is unavailable in this build`。不得改成 unknown argument。

Run:

```bash
cmake --build build-baseline --parallel 3 --target core_app
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_target_contract|test_core_app_nested_contract|test_core_app_crash_build_contract|test_repo_naming_contract)$'
```

Expected: 旧二进制的帮助/新选项用例 RED；记录实际 unknown/missing 输出，不把它当成缺失功能以外的其它根因。

- [x] **Step 2: 实现完整成功的有限浮点解析**

在 `main.c` 显式添加 `<errno.h>` 与 `<math.h>`。在 `parse_frames` 附近加入：

```c
static bool parse_finite_f32(const char *value, f32 *out) {
    char *end = NULL;
    errno = 0;
    f32 parsed = strtof(value, &end);
    if (end == value || *end != '\0' || errno == ERANGE || !isfinite(parsed)) {
        return false;
    }
    *out = parsed;
    return true;
}
```

在两个解析分支中，缺值、解析失败或最小距离平方非有限均使用上述精确 `invalid --... value` 错误。只有成功后才写 `net_config.projectile_damage_drop_*`，并设 `net_option_seen=true`。drop 的有限负值保持原值；minimum 的有限负值在平方有限时接受。

- [x] **Step 3: 接入帮助、预扫描和构建前提**

把两个完整名称加入 transport 的 `kValueOptions`，让 `--config` 预扫描跳过分离值。帮助在所有构建中列出二者。

声明一个所有构建都可见的 `projectile_drop_option_seen=false`，任一选项匹配即置 true。无 transport 最终校验使用：

```c
if (projectile_drop_option_seen) {
    return cli_error("--combat-projectile-damage-drop is unavailable in this build");
}
```

联网最终校验在现有 combat/network 校验附近加入：

```c
if (projectile_drop_option_seen && !net_config.combat_projectile) {
    return cli_error("--combat-projectile-damage-drop requires --combat-projectile");
}
```

保留 `projectile_option_seen`、combat 的 network/aspect 前提和既有错误优先级，不把无 transport 选项变成 unknown。

- [x] **Step 4: GREEN 与三个 CLI 变异**

重跑 Step 1 的同一 CTest 命令。分别临时：接受 NaN；删除 drop 字段赋值；删除 drop→projectile 前提。NaN 与前提必须由 CLI 合同 RED；字段赋值删除由 Task 2 的真实回路在后续联合执行时 RED，不能宣称 Task 1 单独覆盖了它。每次精确恢复并重跑相应测试。

- [x] **Step 5: 提交 CLI 切片**

```bash
git add engine/apps/core_app/main.c engine/tests/test_core_app_target_contract.cmake
git commit -m "feat(core_app): expose projectile damage drop options"
```

---

### Task 2: 参数化真实衰减场景、CTest 与 macOS 选择式

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c:1-16,1840-1894,5290-5420`
- Modify: `engine/tests/test_core_app_network.cmake:405-485,680-695,1214-1230`
- Modify: `engine/CMakeLists.txt:6639-6652`
- Modify: `engine/tests/test_ci_execution_semantics.cmake:364-393`
- Modify: `.github/workflows/ci.yml:1512-1523`

**Interfaces:**
- Consumes: Task 1 的两个合法 CLI；现有 `CombatClient`、`combat_send/expect/done/wait_*` 和 Snowflake driver。
- Produces: `test_core_app_network_combat_projectile_drop`、客户端 `combat-projectile-drop` 模式和共享场景函数。

```c
static void scenario_combat_projectile_mode(u32 damage, u64 lethal_sequence,
                                            const char *report_mode);
```

- [x] **Step 1: 先让 CI 执行合同 RED**

在 `test_ci_execution_semantics.cmake` 的 macOS Snowflake step 中新增对新完整测试名的 `string(FIND ...)` 必需检查，并把 `Total Tests: 30` 与 `0 tests failed out of 30` 改为 31。先不改 workflow。

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: 旧 workflow 缺 `test_core_app_network_combat_projectile_drop` 且计数仍为 30，合同 RED。

- [x] **Step 2: 参数化现有客户端而不改变旧输出**

把现有 `scenario_combat_projectile` 主体迁入 `scenario_combat_projectile_mode`。所有伤害、致死序号和报告模式只从下述原参数派生：

```c
static void scenario_combat_projectile(void) {
    scenario_combat_projectile_mode(7u, 15u, "combat-projectile");
}
static void scenario_combat_projectile_drop(void) {
    scenario_combat_projectile_mode(5u, 20u, "combat-projectile-drop");
}
```

共享主体必须保留原 TLS/AUTH、25 帧 fixture 等待、quiet frame、重复 sequence 1、逐发等待、死亡事务和死亡后一发。把首发 93 改为 `100-(i32)damage`；循环上界改为 lethal_sequence；每发 health 改为 `100-(i32)(damage*(u32)sequence)`；死亡后序号为 lethal_sequence+1；最后 health 用同一公式。事务断言为 lethal_sequence，旧 15 发公式仍逐字产生 -5/16 发/15 次伤害。

报告用 `%s` 输出 report_mode，字段顺序和空格不变。新模式最终精确为：

```text
combat-projectile-drop accepted=21 duplicates=1 damage_events=20 death_events=1 health=0 dead=1 delayed_hits=20 quiet_frames=1 protocol_errors=0
```

在两种参数分派处识别新客户端模式，usage 同时列出它，并在 `main` 中调用新包装。不要修改 CombatClient 的 BRCE/Aspect 解码或事件计数。

- [x] **Step 3: 注册独立 CTest、driver 和 workflow**

在既有 projectile 注册后加入：

```cmake
add_test(NAME test_core_app_network_combat_projectile_drop
    COMMAND ${CMAKE_COMMAND}
        -DMODE=combat_projectile_drop
        -DCORE_APP=$<TARGET_FILE:core_app>
        -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
        -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile_drop
        -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
        -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
        -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
set_tests_properties(test_core_app_network_combat_projectile_drop PROPERTIES
    LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
```

driver 的未知 MODE 排除、客户端映射和默认 aspect 排除都加入新模式。服务端参数精确为：

```cmake
--aspect-replication --combat --combat-projectile
--combat-projectile-damage-drop-per-meter=1000
--combat-projectile-damage-drop-min-distance=0
```

新增独立结果分支，精确要求 Step 2 的客户端报告以及：

```text
event=network_combat_stats accepted=21 rejected=0 duplicates=1 events_sent=42 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=21 projectile_impacts=21 projectile_blocked=0 projectile_expired=0 projectile_errors=0
```

非 network trace 与离线继续逐行一致。旧分支的正则/数字不改。workflow 的同一选择式加入新测试，两个计数都改为 31，然后重跑 Step 1 合同至 GREEN。

- [x] **Step 4: 取得真实回路 RED 并完成 GREEN**

先构建 `core_app test_core_app_net_client`，再运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_ci_execution_semantics|test_core_app_target_contract)$'
```

在缺新客户端模式/注册/接线的阶段保留实际 RED。完整接线后，新模式必须逐项得到上述数字；旧 combat/projectile 保持原报告。若移动几何使非钳制伤害逐发变化，先记录实际 hit 证据并使用当前明确的钳制场景，不得为求绿删除 quiet/去重/死亡断言。

- [x] **Step 5: 配置与时序变异及恢复**

分别临时：

1. 让 CLI drop 字段保持 0：新模式应退回旧 7 点伤害序列并 RED。
2. 删除 minimum 的平方有限性检查：Task 1 的 `1e30` CLI 合同必须 RED；minimum=0 的钳制场景本身不能伪装成该接线的行为变异。
3. 把 projectile 改回即时命中：quiet_frames=0，新模式必须 RED。

每次精确恢复后，重跑新旧 projectile 与相应 CLI 合同；不能删除旧断言或只运行变异后的新模式来宣称兼容。

- [x] **Step 6: 提交真实回路**

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt \
  engine/tests/test_ci_execution_semantics.cmake .github/workflows/ci.yml
git commit -m "test(core_app): verify projectile damage drop loopback"
```

---

### Task 3: 文档、独立评审、完整验证与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-projectile-damage-drop-loopback-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-projectile-damage-drop-loopback.md`
- Modify: `docs/superpowers/specs/2026-12-10-projectile-damage-drop-design.md`（追加后续交付，不改写原设计历史）
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1–2 的已提交实现、实际 RED/GREEN、变异与真实报告。
- Produces: 既有 `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` 的 CLI 与 drop-specific loopback 证据；不新增无限定 parity 声明。

- [x] **Step 1: 同步实际行为、数字与边界**

记录两个 CLI、严格解析、无 transport 行为、新旧客户端/服务端精确数字、650 项注册预期（以实际 `ctest -N` 为准）和 macOS 选择式 31。更新既有 parity 行，明确 drop=1000/minimum=0、每发钳到 5；source-derived 与 loopback 证据分离，非钳制公式仍由手算领域/Session 证据承担。

在前一切片规格末尾追加本次后续交付，保留原设计决策历史。`missing_capabilities.md` 只收窄本 CLI/验收缺口，保留弹丸复制/预测、共享可变权威 World、其它弹药、动态参考、跨机和实体平台。

- [x] **Step 2: 独立评审并关闭 Critical/Important**

调用 `superpowers:requesting-code-review`，提供两份规格、计划和从 `77d96d0328477be47745530312bf942371ff05b8` 到当前 HEAD 的实际差异。重点检查严格解析、ERANGE/尾随/平方溢出、无 transport、配置字段不位移、参数化旧输出不变、新场景无假通过、CI 注册/计数和文档边界。

评审发现必须先以能捕获缺陷的测试取得 RED，再修复并重跑；评审不运行测试时由主实现执行。

- [x] **Step 3: focused、fuzz、no-tests 与 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_weapons|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_public_api_cpp20)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  test_break_kernel_projectile test_break_kernel_weapons test_break_kernel_combat \
  test_break_combat_session test_core_app_combat test_core_app_net_transport \
  test_public_api_cpp20 core_app test_core_app_net_client
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_weapons|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_public_api_cpp20)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_kernel_projectile test_break_kernel_weapons test_break_kernel_combat \
  test_break_combat_session test_core_app_combat
./build-combat-tsan/test_break_kernel_projectile
./build-combat-tsan/test_break_kernel_weapons
./build-combat-tsan/test_break_kernel_combat
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_core_app_combat
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

记录实际数字与诊断。既有库级 TSan 不扩展为全进程 Lua/core_app TSan；no-tests 必须覆盖无 transport 的 CLI 编译路径。

- [x] **Step 4: 显式 fuzzer 构建与完整普通回归**

```bash
cmake --build build-baseline --parallel 3
cmake --build build-baseline --parallel 3 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak \
  fuzz_asset_gltf fuzz_mycompose_tree fuzz_mycompose_intent \
  fuzz_core_app_checkpoint fuzz_core_app_scenario fuzz_core_app_network \
  fuzz_core_app_identity_shared fuzz_world_delta_wire \
  fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record \
  fuzz_crash_cluster fuzz_update_manifest fuzz_http_head fuzz_editor_remote
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
git diff --check
git status --short --branch
```

本切片新增一个 CTest；若无其它变化总数为 650，期望 **646 PASS + 4 个既有条件 SKIP + 0 FAIL**。以实际输出为准，逐项记录 skip，不把 skip 计入 PASS，不用过滤隐藏失败。

- [x] **Step 5: 提交验证记录**

```bash
git add docs/superpowers/specs/2026-12-10-projectile-damage-drop-loopback-design.md \
  docs/superpowers/plans/2026-12-10-projectile-damage-drop-loopback.md \
  docs/superpowers/specs/2026-12-10-projectile-damage-drop-design.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(combat): record damage drop loopback verification"
```

- [x] **Step 6: 对验证提交运行最终 HEAD 合同**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再改变 HEAD 时重新执行，不使用父提交结果。

- [x] **Step 7: fast-forward 推送与远端核对**

先确认远端仍等于本次本地祖先，再执行：

```bash
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

远端前进则停止并保留现场，不强推。空 Actions 列表不是 CI 通过；没有 PR 就如实记录。

- [x] **Step 8: 最终远端状态提交**

实际推送后更新规格/计划/`Implementation_Status.md` 的首个交付 SHA、CI/PR 状态。最终文档提交不能自引用自身 SHA，最终 SHA 由最终 `ls-remote` 与交付回复记录。对该提交重跑 Step 6，fast-forward 推送并重新核对。保留两个 worktree，不合入 master，长期 CryENGINE parity 继续 active。

实际首轮交付：验证记录提交 `95960be62d4fde61cfd82e0516179c58e5bf9521` 已从 `77d96d0328477be47745530312bf942371ff05b8` fast-forward 推送，`ls-remote` 返回同一 SHA。Actions 为空、PR 为 `[]`，主 CI 未触发，记为 NOT RUN。最终状态文档提交按上述事务验证并推送，不在文件内预写其自身 SHA。

## 计划自审记录

- 规格 §1–3 的目标、CLI、严格解析和前提由 Task 1 的真实可执行合同覆盖；没有新增配置字段或第二套网络。
- 规格 §4–5 的共享场景、精确新旧输出、独立 CTest 和 macOS 31 项由 Task 2 覆盖；变异分别证明 drop 接线、minimum 平方校验和延迟命中。非钳制衰减继续由现有手算领域/Session 用例证明。
- 规格 §6 的 RED/GREEN、变异、focused/fuzz/sanitizer、完整回归、最终 HEAD、文档和远端状态由 Task 1–3 覆盖。
- 类型一致：CLI 以 f32 写入既有字段；场景 damage 为 u32、lethal_sequence 为 u64，健康计算显式转 i32，不改 wire 类型。
- 旧模式仍由 damage=7/lethal=15 逐字得到既有报告，新模式 damage=5/lethal=20 对应 21 次接受、20 次伤害、42 个服务端事件；不把独立测试客户端称为完整生产客户端。
