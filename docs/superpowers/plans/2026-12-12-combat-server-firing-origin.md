# Hitscan Server Firing Origin Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** hitscan 开火由服务端权威起点结算，方向指向客户端声称命中点，对齐 Cry `SvRequestShoot`/`NetShoot` 的起点与方向约定；projectile 路径保持客户端发射参数（对 Cry 普通子弹是保留缺口，见规格 §8）。

**Architecture:** `BreakCombatSessionConfig` 尾部新增可选 `shooter_origin` 回调；Session hitscan 出队时替换起点与方向/距离后再调用 `break_kernel_combat_fire()`。core_app 注册回调返回服务端 User 位置 + 0.25 眼高。未注册时行为完全不变。

**Tech Stack:** C11、CMake/CTest、break_combat Session、core_app combat runtime、Snowflake reactor（不改）。

规格：`docs/superpowers/specs/2026-12-12-combat-server-firing-origin-design.md`。工作目录：`/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote`。构建目录 `build-baseline`（普通，Snowflake 启用）、`build-combat-asan`、`build-combat-tsan`。

## Global Constraints

- 基线 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc`；detached worktree；不合入 master、不改写历史、不强推、不建 PR。
- Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改。BRCF/BRCE/BRPJ wire、消息 id、registry 不变。
- 新字段只追加到 `BreakCombatSessionConfig` 尾部；`shooter_origin == NULL` 时 hitscan 行为与基线逐位一致。
- 偏差大小不作为拒绝条件；只有回调失败、输出非 finite、声称命中点与服务端起点重合时拒绝，且不退回客户端起点、不扣弹、不发 SHOT。方向退化（normalize 为零向量）亦拒绝，见规格 §4。
- projectile 路径不调用回调。
- 每个任务先取得实际编译/行为 RED 再 GREEN；不得以未运行测试或故意写错的期望作 RED。
- 文档证据层级只写实际取得结果；未运行项写 NOT RUN/PENDING。

---

### Task 1: Session 层服务端起点替换

**Files:**
- Modify: `engine/src/network/break_combat_session.h:14-43`
- Modify: `engine/src/network/break_combat_session.c:29-51,172-209,394-436`
- Test: `engine/tests/test_break_combat_session.c`

**Interfaces:**
- Produces：

```c
typedef BreakKernelError (*BreakCombatSessionOriginFn)(
    void *user, Entity shooter, Vec3 *out_origin);
/* BreakCombatSessionConfig 尾部追加： */
BreakCombatSessionOriginFn shooter_origin;
void *origin_user;
```

- [ ] **Step 1: 写 RED 测试**

在 `Fixture` 增加 `bool use_server_origin; Vec3 server_origin; bool origin_fails; bool origin_nan; u32 origin_calls; bool record_ray; Vec3 ray_origin; Vec3 ray_direction; f32 ray_max_distance; u32 ray_calls; Vec3 block_origin_near_target;`，并增加：

```c
static BreakKernelError fixture_origin(void *user, Entity shooter, Vec3 *out_origin) {
    Fixture *fixture = (Fixture *)user;
    fixture->origin_calls++;
    if (!out_origin || !entity_valid(shooter)) return BREAK_KERNEL_INVALID;
    if (fixture->origin_fails) return BREAK_KERNEL_FAILED;
    *out_origin = fixture->origin_nan ? vec3(NAN, 0.0f, 0.0f) : fixture->server_origin;
    return BREAK_KERNEL_OK;
}

static BreakKernelError recording_raycast(void *user, Entity shooter, Vec3 origin,
                                          Vec3 direction, f32 max_distance, u64 view_tick,
                                          BreakKernelCombatHit *out_hit) {
    Fixture *fixture = (Fixture *)user;
    fixture->ray_calls++;
    fixture->ray_origin = origin;
    fixture->ray_direction = direction;
    fixture->ray_max_distance = max_distance;
    /* 服务端起点 z<0 视为墙后：命中被挡。 */
    if (origin.e[2] < 0.0f) {
        memset(out_hit, 0, sizeof(*out_hit));
        out_hit->blocked = true;
        return BREAK_KERNEL_OK;
    }
    return target_raycast(&fixture->target, shooter, origin, direction,
                          max_distance, view_tick, out_hit);
}
```

`fixture_init_with_reactor` 增加参数或新 helper `fixture_init_origin(Fixture *, bool register_origin)`：hitscan 模式使用 `recording_raycast`（user=fixture），`register_origin` 为 true 时设置 `config.shooter_origin = fixture_origin; config.origin_user = fixture;`。

新增并注册测试：

1. `server_origin_replaces_client_origin_and_aims_at_claimed_hit`：server_origin=(0,0,0)；客户端 origin=(0,0,4)、direction=(0,0,2)（非单位）、max_distance=100 → claimed=(0,0,104)。断言 ray_origin=(0,0,0)、ray_direction≈(0,0,1)、ray_max_distance≈104、origin_calls=1、DAMAGE 正常（health 93）、accepted=1。
2. `tampered_client_origin_cannot_bypass_server_occlusion`：server_origin=(0,0,-1)（墙后），客户端 origin=(0,0,4.5)（目标旁）direction=(0,0,1) max=1 → claimed=(0,0,5.5)；断言 ray_origin.z=-1、无 DAMAGE、health 100、SHOT 仍发（has_hit=false）、ammo 31。
3. `unregistered_origin_keeps_client_ray_unchanged`：不注册回调，客户端 origin=(1,2,3) direction=(0,0,1) max=100；断言 ray_origin=(1,2,3)、ray_direction=(0,0,1)、ray_max_distance=100、origin_calls=0。
4. `origin_failure_nan_or_coincident_claim_rejects_without_firing`：三个子情形（origin_fails、origin_nan、server_origin 恰等于 claimed 点），各自 rejected++、accepted 不变、无 emitted 事件、ammo 32、ray_calls=0。
5. `projectile_path_ignores_server_origin`：projectile fixture 同时注册回调；断言 origin_calls=0，SPAWN 的 initial_position/direction 等于客户端请求。

运行：

```bash
cmake --build build-baseline --target test_break_combat_session -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^test_break_combat_session$'
```

Expected：缺 `shooter_origin` 字段/类型的真实编译 RED；若先补声明，则 1/2/4 行为 RED。保存日志 `build-baseline/server-origin/task1-red.log`。

- [ ] **Step 2: 最小实现**

`struct BreakCombatSession` 增加 `BreakCombatSessionOriginFn shooter_origin; void *origin_user;`，create 时复制。hitscan 分支（`else` 于 `session->projectile.system`）在调用 kernel 前：

```c
Vec3 origin = request.origin;
Vec3 direction = request.direction;
f32 max_distance = request.max_distance;
if (session->shooter_origin) {
    Vec3 server_origin;
    if (session->shooter_origin(session->origin_user, slot->shooter, &server_origin) !=
            BREAK_KERNEL_OK ||
        !finite_vec3_local(server_origin)) {
        session->stats.rejected++;
        continue;
    }
    Vec3 unit = vec3_normalize(request.direction);
    Vec3 claimed = vec3_add(request.origin, vec3_scale(unit, request.max_distance));
    Vec3 delta = vec3_sub(claimed, server_origin);
    f32 length = vec3_len(delta);
    if (!finite_vec3_local(claimed) || !isfinite(length) || length <= 0.0f) {
        session->stats.rejected++;
        continue;
    }
    origin = server_origin;
    direction = vec3_scale(delta, 1.0f / length);
    max_distance = length;
}
```

`finite_vec3_local` 为文件内 static helper。`continue` 前不调用 replay mark，与现有拒绝路径一致（请求被丢弃且序号未 mark，与既有 kernel 失败拒绝语义相同）。替换后的 origin/direction/max_distance 传给 `break_kernel_combat_fire`。projectile 分支不改。

- [ ] **Step 3: GREEN 与回归**

运行 Step 1 命令，全部 PASS；另跑 `test_break_kernel_combat|test_core_app_combat|test_core_app_network_combat.*` 确认未注册回调的调用方不受影响。`git diff --check`。

- [ ] **Step 4: 提交**

```bash
git add engine/src/network/break_combat_session.h engine/src/network/break_combat_session.c engine/tests/test_break_combat_session.c
git commit -m "feat(combat): resolve hitscan from a server firing origin"
```

---

### Task 2: core_app 接线与真实回路证据

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.c:296-330,600-625`
- Modify: `engine/tests/test_core_app_combat.c`
- Modify: `engine/tests/test_core_app_net_client.c`（新增篡改起点模式）
- Modify: `engine/CMakeLists.txt`（注册新 CTest）
- Create（如需）: `engine/tests/test_core_app_network_combat_origin.cmake` 或复用既有 combat 回路脚本加模式参数

**Interfaces:**
- Consumes：Task 1 的 `shooter_origin/origin_user`。
- Produces：`runtime_shooter_origin(void *user, Entity shooter, Vec3 *out)`（static）。

- [ ] **Step 1: 组件 RED**

在 `test_core_app_combat.c` 增加用例：bind 后通过公开路径（已有测试如何驱动 runtime 则沿用）验证 hitscan 请求的起点被替换——客户端 origin 偏移到 Chaser 附近、方向/距离仍指向 Chaser 之后，最终 SHOT 事件的 `hit_distance` 等于服务端 User 眼位到 Chaser 命中点的距离（与客户端缩短距离区分），而非客户端值。若该测试文件无法驱动完整 runtime，则在 `test_core_app_net_client.c` 增加真实进程模式 `combat-origin-tamper`：发送 origin=Chaser 位置减 0.5、direction 指向 Chaser、max_distance=1.5 的 BRCF；断言收到的 SHOT/DAMAGE 中 hit_distance 与 User→Chaser 距离一致（误差 0.05），并注册 CTest `test_core_app_network_combat_origin_tamper`（复用 `test_core_app_network_combat` 的脚本与参数，增加模式）。先在未接线代码上实际运行取得 RED（hit_distance≈0.5）。

- [ ] **Step 2: 接线**

```c
static BreakKernelError runtime_shooter_origin(void *user, Entity shooter, Vec3 *out_origin) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    if (!runtime || !out_origin || shooter.index != runtime->user.index ||
        shooter.generation != runtime->user.generation) {
        return BREAK_KERNEL_INVALID;
    }
    *out_origin = vec3(runtime->user_position.e[0], runtime->user_position.e[1] + 0.25f,
                       runtime->user_position.e[2]);
    return BREAK_KERNEL_OK;
}
```

Session 配置处设置 `config.shooter_origin = runtime_shooter_origin; config.origin_user = runtime;`。0.25 使用具名常量 `CORE_APP_COMBAT_EYE_HEIGHT`（文件内定义）并在注释外由文档说明与客户端约定一致。

- [ ] **Step 3: GREEN 与回归**

```bash
cmake --build build-baseline --target core_app test_core_app_combat test_core_app_net_client -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_combat|test_break_combat_session|test_core_app_network_combat.*|test_core_app_network_remote_input_fire.*|test_core_app_network_remote_projectile_production.*|test_core_app_network_remote_combat.*)$'
```

全部 PASS；生产 remote fire 两进程与 lethal 等既有数值断言不变（合法客户端起点与服务端一致）。若既有断言因合法浮点差异变化，先查因，不放宽断言。

- [ ] **Step 4: 提交**

`git commit -m "feat(core_app): supply the server firing origin for hitscan"`。

---

### Task 3: 变异、文档、CI

- [ ] **Step 1: 变异**（sha256 before/mutated/restored，日志 `build-baseline/server-origin/`）
  1. 删除替换（始终用客户端起点）→ Task 1 测试 1/2 与 Task 2 tamper RED。
  2. 回调失败时退回客户端起点 → 测试 4 RED。
  3. projectile 分支也调用回调 → 测试 5 RED。
  反向 Edit 精确恢复，GREEN。
- [ ] **Step 2: CI**：若新增 CTest（如 `test_core_app_network_combat_origin_tamper`），加入 `.github/workflows/ci.yml` Snowflake 正则与计数，`test_ci_execution_semantics.cmake` 同步，不放宽。
- [ ] **Step 3: 文档**：`cryengine_parity.md` 新增 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`（参考 `WeaponClientServer.cpp:134-164,418-495`、`Single.cpp:2058-2105,2773-2780`；证据层级只写实际取得；不回溯升级旧条目；说明无散布/helper/回溯）；更新 `CRY-NETWORK-REMOTE-INPUT-FIRE-001` 及 `online_session_network.md`、`items_weapons.md`、`Implementation_Status.md`、`cross_engine/missing_capabilities.md` 的信任边界描述（hitscan 起点已由服务端结算；projectile 与 max_distance 仍来自客户端）。规格/计划追加执行记录，全量/sanitizer/CI 写 PENDING。
- [ ] **Step 4:** focused + 合同（`test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract`），`git diff --check`，提交 `docs(combat): record hitscan server origin evidence`。

---

### Task 4: 终审、fresh 门禁与推送

- [ ] 整分支独立终审（BASE `2b10771d`），一次修复波 + scoped 复审。
- [ ] fresh：完整构建 + 全部 fuzz targets、未过滤 CTest（记录 total/PASS/SKIP/FAIL）、`-L fuzz`、ASan+UBSan/LSan（Session 单元、core_app combat、combat 回路、remote fire 两进程）、TSan（Session 直接测试等适用项）、两种 no-tests、仓库合同。生产全进程 Lua/core_app TSan NOT RUN。
- [ ] 验证提交 + 该 HEAD 三项合同：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

- [ ] `git fetch origin cryengine-behavior-parity && git merge-base --is-ancestor origin/cryengine-behavior-parity HEAD && git push origin HEAD:refs/heads/cryengine-behavior-parity && git ls-remote ...`；记录 `gh run list`/`gh pr list`。
- [ ] 最终状态文档提交（不含自身 SHA），重跑三项合同后再 fast-forward。

---

## 执行记录

- Task 1：`9affae05`，Session 42 前为 41/41。详细记录见规格 §9。
- Task 2：`a30b8d41`（退化方向拒绝 + 重投断言，Session 42/42）、`40e2fb53`（core_app 回调，组件 21/21；两进程 `test_core_app_network_combat_origin_tamper` RED 0.399 → GREEN 6.98566）。
- Task 3：`cf5e3736`（`test(combat): lock hitscan server origin geometry`）。origin_tamper 容差改为 0.01 并加共线检查，连续 5 次 PASS；组件新增眼高几何与 INVALID 分支用例（23/23）；删除未读字段。计划内三项变异与追加的“眼高 0”“客户端方向”两项都实际 RED，恢复散列后 GREEN。CI Snowflake 49→50，`test_ci_execution_semantics` 先 RED 后 GREEN。文档提交 `docs(combat): record hitscan server origin evidence`。
- Task 4 终审：整分支终审（BASE `2b10771d`）With fixes，仅文档；修复 `4b07f149` 后 scoped 复审全部 ADDRESSED，Ready to merge。可选 M-5/M-6 未做。
- Task 4 fresh 门禁（代码 HEAD `4b07f149`，详见规格 §9.1）：完整构建与 31 个 fuzz target rc=0；未过滤 **674 = 670 PASS + 4 SKIP + 0 FAIL（383.48 秒）**，SKIP 不计 PASS；`-L fuzz` **36/36（6.68 秒）**；ASan+UBSan/LSan 选择集 **36/36（43.47 秒）**，0 诊断；origin_tamper ASan 重复 **10/10**（匹配帧 32，误差 4.76837e-07，along 0.814622，偏离 0）；TSan 直接 **153/153**、canonical fire 7/7，0 警告；普通树 origin_tamper **0/20** 失败、lethal **0/10** 失败；两种 no-tests 与全量后默认复建 rc=0；仓库合同 **6/6**。
- Task 4 验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`（`docs(combat): record hitscan server origin verification`），精确 HEAD 三项合同 3/3 PASS（173.20 秒）。
- Task 4 首轮交付：已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。生产全进程 Lua/core_app TSan NOT RUN；macOS 50 仅配置。
