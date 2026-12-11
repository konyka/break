# 真实生产 projectile 致死回路 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在真实 core_app 生产服务端、正式生产客户端和独立 fire-only 端的同一 level 回路中，实际证明 16 次接受、15 次伤害、唯一死亡、死亡后第 16 发不新增伤害，以及 BRCE/Aspect 的 15 个实际 false→true 收敛边沿（致死 DAMAGE/DEATH 可 coalesce）。

**Architecture:** 复用现有三进程 production driver，新增互斥 LETHAL 模式和 `combat-projectile-fire-only-lethal` 状态机 sibling。fire-only 依次发送 16 个 canonical BRCF、逐发等待匹配 projectile 的实际 RETIRE，并在第 16 发前等待生产接收端的致死 BRCE/Aspect 收敛；它不创建或应用 receiver。最终证据只来自正式生产客户端、服务端和 driver 断言。

**Tech Stack:** C11、现有 core_app combat/remote、BreakCombatSession、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新依赖、无新 wire 或生产 CLI。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-core-app-projectile-production-lethal-design.md`；Cry 参考固定 **v3.1.2 Build 1742**。
- 代码/远端基线 `f5ca92f34c992f43bf010e435b9a385fce24f280`；规格提交 `84e84b68583b4e2f8d5136079a8720c05b4a6e96`。保留 detached linked worktree 和所有 sibling worktree；不 reset/rebase、不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改、复制或清理。
- 不改 BRCE/BRPJ/BRFG/BRA1 字节、消息 id、registry phase、生产 CLI、武器伤害或权威规则。预期最终无生产源码变化；发现真实产品缺陷时必须另行保留根因和最小 RED。
- 正式 `core_app --connect` 是唯一生产接收端；fire-only 只发送 canonical BRCF、decode RETIRE 作调度并读取有界 trace 屏障，不创建/应用 receiver，不输出 receiver stats。
- 第 15 发 RETIRE 后、第 16 发前必须观察生产接收端 health=-5、唯一 DEATH、Aspect flags=1 和收敛；第 16 发不得新增 DAMAGE/DEATH。
- 原 single/reload/inflight 的名称、WORK_DIR、参数、事件、统计、关闭和 EOF 断言不变。禁止固定 sleep、无界等待、删除断言或降低计数来通过。
- 先取得真实生产行为 RED，再实现；编译/配置/unknown-mode 不是 qualifying RED。不提交已知 RED。所有变异实际 RED、精确恢复并重跑 GREEN。
- 文档只记录本次实际结果；前序 662 项、sanitizer、CI/远端 SHA 不转记。canonical REVIVE 不是生产 REVIVE，动态 Cry、真实死亡画面、跨机、实体平台和生产 full-process Lua/core_app TSan 不声称完成。

## 文件职责

- Modify `engine/tests/test_core_app_net_client.c`：LETHAL 枚举/模式、逐发循环、匹配 projectile id 的 RETIRE 和致死 trace 屏障；保持其它模式。
- Modify `engine/tests/test_core_app_remote_projectile_production.cmake`：互斥 LETHAL、独立结果断言和共享 fire 屏障环境。
- Modify `engine/CMakeLists.txt`：唯一新 `test_core_app_network_remote_projectile_production_lethal`。
- Modify `engine/tests/test_ci_execution_semantics.cmake` 与 `.github/workflows/ci.yml`：新测试选择和当前 39→40 的配置计数。
- Task 2 修改规格、计划及既有设计/状态文档；不把 build 日志加入 git。

---

### Task 1: LETHAL fire-only、真实生产 RED 与 GREEN

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: 现有 `combat_aim()`、`combat_send()`、`combat_fire_only_ready()`、`combat_fire_only_wait_retire()`、canonical BRPJ decoder、`wait_remote_aspect_converged()` 和完整 fire-only 关闭路径。
- Produces: `COMBAT_FIRE_ONLY_LETHAL`、`combat-projectile-fire-only-lethal` 和唯一新生产 CTest，供 Task 2 变异/终审。

- [x] **Step 1: 先注册 LETHAL 合同和精确断言，并保留单发旧行为用于 RED**

在现有 RELOAD/INFLIGHT 默认值后增加 LETHAL 默认值和三者两两互斥检查：

```cmake
if(NOT DEFINED LETHAL)
    set(LETHAL 0)
endif()
set(mode_count 0)
foreach(mode RELOAD INFLIGHT LETHAL)
    if(${mode})
        math(EXPR mode_count "${mode_count}+1")
    endif()
endforeach()
if(mode_count GREATER 1)
    message(FATAL_ERROR "RELOAD, INFLIGHT and LETHAL are mutually exclusive")
endif()
if(LETHAL)
    set(fire_mode combat-projectile-fire-only-lethal)
elseif(INFLIGHT)
    set(fire_mode combat-projectile-fire-only-inflight)
elseif(RELOAD)
    set(fire_mode combat-projectile-fire-only-reload)
else()
    set(fire_mode combat-projectile-fire-only)
endif()
```

为首个 RED，暂时让 net client 的 `combat-projectile-fire-only-lethal` 调用既有 ONCE 实现，以便真实三进程先正常完成一发；这只是 qualifying RED 夹具，不得作为最终实现或单独提交。

LETHAL 使用普通 scenario、独立 WORK_DIR 和同一三进程命令。最终生产 stats 必须在既有字段后精确满足：

```text
session=1 level=1 rebased=0 need_full=0 errors=0
projectile_spawned=16 projectile_retired=16 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0
projectile_level=1 projectile_initializations=1 projectile_rebaselines=0
combat_shots=16 combat_damage_events=15 combat_death_events=1 combat_revive_events=0
combat_duplicates=0 combat_event_highwater=63
combat_target=4294967298 combat_health_level=1 combat_health=-5 combat_dead=1 combat_health_valid=1
aspect_initializations=1 aspect_rejected_packets=0 aspect_pending_bytes=0 aspect_pending_completions=0
aspect_target=4294967298 aspect_health=-5 aspect_flags=1 aspect_health_valid=1
combat_aspect_converged=1 combat_aspect_convergences=15
```

Aspect applied/drained 必须相等且为正，observed sequence 必须严格大于最新 BRCE 健康 sequence；record epoch、World applied/acks 和其它时间相关计数不硬编码，applied==acks 且为正。

新增事件顺序至少精确覆盖：

```text
SPAWN event=1/projectile=1/level=1/active=1
SHOT event=2/level=1/transaction=1/health=0/dead=0/valid=0
DAMAGE event=3/level=1/transaction=1/health=93/dead=0/valid=1
RETIRE event=4/projectile=1/level=1/active=0
DAMAGE event=59/level=1/transaction=15/health=-5/dead=0/valid=1
DEATH event=60/level=1/transaction=15/health=-5/dead=1/valid=1
RETIRE event=61/projectile=15/level=1/active=0
SPAWN event=62/projectile=16/level=1/active=1
SHOT event=63/level=1/transaction=16/target=0/health=-5/dead=1/valid=1
RETIRE event=64/projectile=16/level=1/active=0
```

`DAMAGE 59 → DEATH 60 → RETIRE 61 → SPAWN 62 → SHOT 63 → RETIRE 64` 必须按 trace 文本位置严格递增。另行统计全部业务 trace：shot/damage/death/spawn/retire 分别恰为 16/15/1/16/16；death 60 之后不得再出现 damage 或 death。最终收敛行必须为 level=1、BRCE/Aspect health=-5、converged=1，完整 trace 的 true 收敛边沿恰为 15：14 个普通 DAMAGE 各一个，致死 DAMAGE 59 与 DEATH 60 在下一次目标 Aspect 前 coalesce 为一个；第 16 发无健康事件，不新增边沿。BRCE-only `combat_event_highwater=63` 与 projectile RETIRE 64 分开断言，不把 BRPJ 写入 BRCE 镜像。

服务端精确断言：

```text
accepted=16 rejected=0 duplicates=0 events_sent=64 send_failed=0
aspect_errors=0 bind_errors=0 tick_errors=0
projectiles_launched=16 projectile_impacts=16 projectile_blocked=0 projectile_expired=0
projectile_errors=0 projectile_events_sent=64 projectile_send_failed=0
```

保留两个不同认证 session 和 opened/closed/authenticated/session_welcomes_sent=2。fire-only 精确为 `session=2 fire_sent=16 closed=1 protocol_errors=0 launcher_eof=1`，无 receiver stats，三进程均 0，port 文件删除。

在 `engine/CMakeLists.txt` 的原三种生产模式后注册唯一 `test_core_app_network_remote_projectile_production_lethal`，传 `LETHAL=1` 和独立 WORK_DIR，标签/超时与原生产测试一致。

- [x] **Step 2: 让 CI 配置合同先 RED 后 GREEN**

先把新测试加入 `test_ci_execution_semantics.cmake` 的 remote Snowflake 检查，并将两处 39 改成 40。运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: 因 workflow 尚无 lethal 而 RED。随后将新测试加入 `.github/workflows/ci.yml` 的同一 Snowflake 正则，两个计数改 40，重跑 GREEN。只是本地配置证据，不是远端 macOS 执行。

- [x] **Step 3: 取得单发旧行为的真实生产 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production_lethal$'
```

Expected: 三进程真实完成既有单发且正常关闭，生产端只有 shots/damage/death/highwater=`1/1/0/3`，最终由 lethal stats/事件断言 RED。不得把 unknown mode、编译失败或缺测试注册当成该 RED。保留原始日志，此 RED 不单独提交。

- [x] **Step 4: 实现 16 发状态机和真实致死屏障**

在 net client 添加 `COMBAT_FIRE_ONLY_LETHAL`，最终 `expected_fires=16`。将现有 ONCE/RELOAD/INFLIGHT 的首发逻辑保留在非 LETHAL 分支；LETHAL 从同一 READY/welcome/初始 25 帧后执行：

```c
for (u64 sequence = 1u; sequence <= 16u; ++sequence) {
    if (combat_send(&client, sequence, false)) fire_sent++;
    check(fire_sent == sequence, "fire_only_lethal_request");
    if (fire_sent != sequence) goto report;
    ready = combat_fire_only_wait_retire_id(&client, 1u, sequence, &closed);
    check(ready, "fire_only_lethal_matching_retire");
    if (!ready) goto report;
    if (sequence == 15u) {
        ready = wait_remote_lethal_converged(remote_trace, 1u);
        check(ready, "fire_only_lethal_remote_death_converged");
        if (!ready) goto report;
    }
}
```

LETHAL 的真实路径调查已证明持续按 W 会在后续下落/墙体处产生 BLOCKED。实际 `prepare_lethal_scenario()` 只对 LETHAL 读取原 scenario 的副本，要求行锚定 `1 key w 1\n` 恰好一处且既有 `150 key w 0\n` 为零，在该唯一位置后有界插入一次 key-up。它还要求结果 key-up 恰好一处、长度恰为原长加插入长、插入位置字节精确，并验证移除该插入后与原文逐字节相同。重复插入点和预存 key-up 两个负夹具必须在生产启动前拒绝。driver 将结果写到独立 WORK_DIR 的 `lethal.scenario` 并只对 LETHAL 使用该派生文件；原 scenario 文件和其它模式不变，不改变命中规则或生产源码。

`combat_fire_only_wait_retire_id()` 复用现有 `client_recv()`、canonical `break_projectile_replica_decode()`、closed/receive_errno 分类，只接受 level=1、RETIRE、IMPACT 和 `projectile_id==sequence`。可以将现有 helper 扩展一个 expected projectile 参数并更新 ONCE/RELOAD/INFLIGHT 的调用都为实际 id=1；不得复制一套更弱的 socket 错误处理。所有等待最多 30 秒，任何错误均进入现有 report/关闭路径。

`wait_remote_lethal_converged()` 读取生产 trace 的完整行，要求按顺序观察：

1. DAMAGE event=59/health=-5/transaction=15/dead=0/valid=1；
2. DEATH event=60/health=-5/transaction=15/dead=1/valid=1；
3. RETIRE event=61/projectile=15；
4. Chaser Aspect health=-5/flags=1/valid=1/converged=1，且对应 observed sequence 严格大于最新 BRCE 健康 sequence；该 Aspect 行只需位于 DEATH 60 之后，可在 RETIRE 61 之前或之后，不额外强制它与 RETIRE 的文本先后。

DAMAGE/DEATH 必须位于 RETIRE 61 前；Aspect 可在 RETIRE 后完成。只有全部满足才允许 sequence 16。可以提取现有 `wait_remote_aspect_converged()` 的完整行读取 helper 以避免复制循环，但原 READY/收敛语义不得改变。第 16 发 RETIRE 后仍调用现有最终 level-1 收敛屏障，然后保持 peer EOF→server runtime_stopped→launcher EOF。

最后将该 mode 注册到 usage、参数识别和 main 分发；remote_trace 缺失/为空是测试错误。fire-only 不得创建 projectile/Aspect receiver、调用 apply 或输出 receiver stats。

- [x] **Step 5: 重跑新回路和全部原生产组合**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_lethal|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_ci_execution_semantics)$'
```

Expected: 5/5 PASS；所有精确统计、关键事件、逐发屏障、三进程关闭和原模式断言成立。若真实时序暴露产品问题，先保存 RED 并定位根因，不改权威语义或降低断言。

- [x] **Step 6: 提交 Task 1 的 GREEN 切片**

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "test(core_app): cover production projectile death"
```

---

### Task 2: 变异、独立评审、文档和完整交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-projectile-production-lethal-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-projectile-production-lethal.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1 的提交、真实 RED/GREEN、生产 trace 和现有 fire-only/server/remote 统计。
- Produces: `CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001`、全部实际门禁和最终远端收据。

- [x] **Step 1: 三项独立变异和精确恢复**

每次只改一处，保存前后 SHA-256，实际 RED 后反向 Edit 恢复并重跑对应 GREEN；禁止 git checkout/reset，不保留变异：

1. **漏发 DEATH**：临时移除 `break_combat_session.c::emit_impact` 中 `shot->damage.died` 的 DEATH emit，保留伤害和 Aspect 写回。运行 lethal，Expected：death=0，BRCE dead 与 Aspect flags=1 不收敛，驱动 RED；恢复后 GREEN。
2. **死亡目标继续扣血**：临时移除 `break_kernel_combat.c::break_kernel_combat_apply_damage` 对 `target->health <= 0` 的早返回。实际第 16 发使 server `events_sent=66`，但生产 receiver 按 already-dead DAMAGE 规则在提交前 REJECTED，driver RED；没有观察到客户端 health=-12，也不把它写成事实。恢复后 GREEN。
3. **漏发第 16 发**：临时把 fire-only LETHAL 循环上限从 16 改为 15。三进程可完成唯一死亡，但 fire_sent/shots/BRCE highwater=15/15/60，缺 SPAWN 62/SHOT 63/RETIRE 64，驱动 RED；恢复后 GREEN。RETIRE 61 仍属于全局 Session/projectile，不写入 BRCE 镜像。

每项记录原始输出和恢复哈希，不把编译失败或测试未运行算作变异杀伤。最终确认相关生产/测试文件无变异残留，再跑原三模式证明无回归。

- [x] **Step 2: 文档同步和 whole-branch 独立评审**

更新规格、计划、战斗/网络/core_app/parity/状态/缺口文档。记录实际 LETHAL 状态机、逐发 id、致死屏障、事件 59/60/61→62/63/64、15 次伤害、唯一死亡、15 个实际收敛边沿（含致死对 coalescing）、双份服务端发送和实际关闭收据。新增 parity id 只使用 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级旧条目。

前半快照以 `docs(network): record production projectile lethal implementation` 提交。随后 whole-branch 评审确认实现侧无缺陷，agent-797 发现唯一计划 Important：pending TSan 命令会违反生产 full-process NOT RUN 边界。该命令在 `157ad49079d7179105e33bb7a9e086dc9cc4faa2` 中于任何此类执行前删除；agent-797 scoped 复审为 **ADDRESSED、无新破坏**，whole-branch 现零开放发现，Step 2 完成。

调用 `superpowers:requesting-code-review`，评审从代码基线 `f5ca92f34c992f43bf010e435b9a385fce24f280` 到当前 HEAD 的完整规格、实现、测试和文档。任务级规格/质量与 whole-branch 均须零开放 findings；Critical/Important 先 RED 后修复并 scoped 复审，Minor 不静默丢弃。重点审查事件算术、死亡后第 16 发、屏障只读性、fire-only 角色和原模式回归。

- [x] **Step 3: focused、全部 fuzz、no-tests 和 sanitizer**

前半快照的五项 focused 与 verbose lethal 证据保持独立历史。本轮已实际执行修正后的 Step 3：精确 focused **22/22（38.10 秒）**、fuzz-label **36/36（6.86 秒）**、ASan+UBSan/LSan **21/21（50.82 秒）**、七个 direct/component TSan 二进制合计 **99/99**，两种 no-tests 构建通过。生产 full-process Lua/core_app TSan 继续 NOT RUN；没有执行 production-lethal TSan CTest。

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_lethal|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_net_transport|test_core_app_network_aspect|test_core_app_remote_combat|test_core_app_remote_aspect|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_break_online_aspect|test_break_online_aspect_session|test_break_combat_wire|test_public_api_cpp20|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_remote_combat test_core_app_remote_aspect test_break_online_aspect \
  test_break_online_aspect_session test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_break_combat_wire fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_lethal|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_net_transport|test_core_app_network_aspect|test_core_app_remote_combat|test_core_app_remote_aspect|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_break_combat_wire_smoke|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_remote_combat test_core_app_remote_aspect test_break_online_aspect \
  test_break_online_aspect_session test_break_projectile_session \
  test_break_combat_session test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_core_app_remote_combat
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_core_app_remote_aspect
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_online_aspect
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_online_aspect_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_projectile_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_combat_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_projectile_replica
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
cmake --build build-baseline/remote-projectile-no-tests --parallel 3 --target core_app
```

Expected: 实际选择均 PASS，无 sanitizer/leak 诊断，分别记录数字和时间。生产全进程 Lua/core_app TSan 因既有 longjmp 边界保持 NOT RUN，不为制造失败而执行；canonical/direct TSan 不外推为所有进程。

- [x] **Step 4: 完整构建、未过滤全量和仓库合同**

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
  fuzz_crash_cluster fuzz_update_manifest fuzz_http_head fuzz_editor_remote \
  fuzz_projectile_replica
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics)$'
git diff --check
git status --short --branch
```

记录新的实际 total/PASS/SKIP/FAIL 和时间，SKIP 不计 PASS；不得转记前序 662。若出现失败，使用 systematic-debugging 定位并保留 RED，不过滤、不删除断言。日志保留在未提交 build 目录，不加入 git。

- [x] **Step 5: 提交验证文档并验证该 HEAD**

Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的精确 HEAD 三项合同为 **3/3 PASS（168.93 秒）**。最终状态文档仍不预写自身 SHA 或声称自身已推送；若 tracked 文档随后改变，必须在新 HEAD 重跑，不转移旧 SHA 的结果。Step 6 仅完成首轮交付和本地最终状态提交，controller 最终 push 保持 PENDING。

```bash
git add docs/superpowers/specs/2026-12-11-core-app-projectile-production-lethal-design.md \
  docs/superpowers/plans/2026-12-11-core-app-projectile-production-lethal.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record production projectile lethal verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS。HEAD 再变化时重跑同一命令，不转移旧 SHA 结果。

- [ ] **Step 6: fast-forward 推送和最终状态事务**

```bash
git ls-remote origin refs/heads/cryengine-behavior-parity
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

推送前远端必须为本地祖先、工作树干净；不强推、不合入 master、不自动建 PR。空 Actions 为 CI NOT RUN，PR=[] 如实记录。

随后记录首轮验证 SHA 和 CI/PR，做不预写自身 SHA 的最终状态提交，并在该提交上重跑三项最终 HEAD 合同，再普通 fast-forward 和以 `ls-remote` 确认最终 SHA。最终状态提交可在控制器最终推送前保持 Step 6 pending，避免自引用。长期 CryENGINE parity 继续 active，不调用长期目标完成。

## 计划自审记录

- 规格 §1–4 的基线、Snowflake、拓扑、LETHAL sibling 和非目标由 Global Constraints 与 Task 1 文件范围覆盖。
- 规格 §5 的逐发 canonical send、匹配 projectile id、第 15 发致死屏障、第 16 发和有界关闭由 Task 1 Step 4 覆盖；DAMAGE/DEATH 不错移到 RETIRE 后。
- 规格 §6 的事件算术为 15 发前高水位 56、致死 59/60/61、第 16 发 62/63/64、全局 Session 最终 64；BRCE-only 镜像最终为 63。16/15/1/0、15 个实际收敛边沿（致死对 coalesce）、双份 64/64 和 fire=16 均有精确断言。
- 规格 §7 的单发旧行为 RED、漏 DEATH、死亡后扣血和漏第 16 发三类变异均有实际 RED/恢复/GREEN 步骤，不假定需要永久生产改动。
- 规格 §8 的文档、任务/whole-branch 评审、focused/fuzz/sanitizer/no-tests/全量、最终 HEAD 合同和 fast-forward 事务均由 Task 2 覆盖。
- 类型一致：sequence/projectile id 使用 u64，health 使用 i32，fire/count 为 u32；trace 统计不把双份 server 发送当生产客户端重复应用。
- 新 CTest 恰好一个，macOS Snowflake 配置 39→40；完整数量和远端结果只以实际执行/收据为准。
- 最终评审计划修正：在任何此类执行前删除了 production-lethal TSan CTest 命令；direct/component TSan 命令保留，生产 lethal full-process Lua/core_app TSan 继续 NOT RUN。


## 执行快照（2026-12-11，仅 Task 2 前半）

- Task 1 Steps 1–6 已完成：实现 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199`，三项评审合同修复 `83ea4b7062f03fbaa078856948a32cb71c9c3317`；独立 scoped 评审清洁。Task 2 BASE 是后者。
- Task 2 Step 1 已完成：漏 DEATH、死亡目标继续扣血、LETHAL 上限 15 三项都先构建成功并取得真实 lethal RED，再反向 Edit、`sha256sum -c` 精确恢复并分别 lethal GREEN。没有使用 checkout/reset，没有提交 RED 或保留变异。
- 漏 DEATH 的实际 RED 为 death=0、BRCE dead=0/highwater=59、Aspect flags=1/converged=0，30 秒 pre-16 屏障失败。继续扣血的实际 RED 为 server events_sent=66、生产 receiver 对 already-dead DAMAGE REJECTED；没有观察到 -12 客户端提交。停在 15 的实际 RED 为 fire/shots/highwater=15/15/60，缺 62/63/64，RETIRE 61 保留；receiver SIGPIPE 仅为次级症状。
- 恢复后 lethal 三次分别为 **1/1 PASS（0.27/0.28/0.28 秒）**。最终三份原文件 SHA-256 全部匹配，lethal+single+reload+inflight+CI semantics 为 **5/5 PASS（0.56 秒）**，verbose lethal **1/1 PASS（0.27 秒）**；源 scenario、Snowflake pin、旧模式与永久生产行为均未改变。
- 真实 trace 为 59/60/61→62/63/64，BRCE highwater=63 与 projectile RETIRE 64 分开成立。加强后的 validator 要求 14 个 pre-59 普通 true 边沿和 1 个 coalesced 致死边沿，总数 15；目标 Aspect 插入致死对中间、或将一个 pre-59 边沿移到尾部而总数不变，均被 validator-only 负副本拒绝。
- 派生 scenario 的 exactly-once/原文恢复检查及两个 pre-launch 负夹具通过；pre-16 trace 屏障的共同 30 秒 deadline 同时约束外循环和内读取循环。fire-only 不创建/应用 receiver，最终生产接收证据不归于它。
- 新 parity id `CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001` 仅含 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不升级旧条目。canonical REVIVE 仍无关；无 BRCF、remote presentation 或动态 Cry 声明。
- Step 2 已由 clean whole-branch 与 agent-797 scoped ADDRESSED 完成；Steps 3–4 的 fresh 门禁全部通过。Step 5 的验证提交、精确 HEAD 合同和状态由 Task 2 report 记录，不在 tracked 文档中预写自身 SHA。Step 6、CI/远端交付保持 PENDING。macOS **40** 仅配置；生产 full-process Lua/core_app TSan NOT RUN。原始日志只存于排除的 `build*/projectile-lethal-final-20261211-230516/`，详见 Task 2 report。


## 最终门禁执行记录（2026-12-11）

whole-branch 实现评审无开放发现；agent-797 已在执行前将 TSan 计划修复复审为 **ADDRESSED、无新破坏**，无 implementation-side defect。Steps 2–4 完成。production-lethal TSan CTest 和 full three-process Lua/core_app TSan 均未运行，继续 NOT RUN。

- focused **22/22（38.10 秒）**，fuzz-label **36/36（6.86 秒）**。
- ASan+UBSan+LSan 构建 **11.74 秒**，选择 **21/21（50.82 秒）**，无诊断。
- TSan 构建 **10.04 秒**；direct/component 七项为 **10/10、8/8、13/13、12/12、10/10、36/36、10/10（合计 99/99）**，无诊断，不能外推到生产全进程。
- 两种 no-tests **4.67/5.26 秒**；完整构建 **4.66 秒**；29 个 fuzz target 构建 **3.99 秒**。
- 未过滤 **663 = 659 PASS + 4 SKIP + 0 FAIL（375.63 秒）**。四个 SKIP 为 D3D12 dependency gate 与三个既有 core_app NM 合同，不计 PASS。
- 全量后 no-tests **0.20 秒**；仓库合同 **3/3（3.75 秒）**。

证据根为 `build-baseline/projectile-lethal-final-20261211-230516/`、`build-combat-asan/projectile-lethal-final-20261211-230516/` 和 `build-combat-tsan/projectile-lethal-final-20261211-230516/`。Step 5 的验证提交、精确 HEAD 合同、文档后覆盖复跑及最终 worktree 状态由 Task 2 report 记录，不预写自身 SHA。Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的三项合同 **3/3 PASS（168.93 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `f5ca92f34c992f43bf010e435b9a385fce24f280` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**，PR=`[]` 且未创建，无强推或 master 合并。本次最终状态提交不包含自身 SHA、不声称已推送；其精确 HEAD 须 fresh 三项合同，再由 controller fast-forward，最终 SHA 由 controller 的 `ls-remote`/最终回复给出，Step 6 在此之前 PENDING。
