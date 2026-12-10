# 弹丸远端出生/退役复制基础 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 交付严格 BRPJ v1 编解码和固定容量、单 owner 的只读弹丸出生/退役镜像，并用直接测试与结构化 fuzz 验证；不在本切片接入生产 Session/World。

**Architecture:** 一个公共头定义事件、codec 和 store API；`break_projectile_wire.c` 只处理 canonical 字节，`break_projectile_replica.c` 只拥有固定槽、事件高水位和换代状态。store 通过真实编码器复用 canonical 校验，不调用战斗、World 或 Snowflake。

**Tech Stack:** C11、现有 core/math/ECS id 类型、项目 test framework、CMake/CTest、Clang ASan+UBSan/LSan、适用 TSan；Snowflake pin 只读。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-projectile-replica-design.md`；参考固定为 CryENGINE v3.1.2 Build 1742，当前只有 source-derived 证据。
- 工作区为外部管理的 `.worktrees/cryengine-projectile-remote` detached HEAD；保留原 worktree，不 reset/rebase 已推送提交，不强推、不合入 master。
- Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不修改或复制源码，不在本切片注册生产 handler。
- 固定 `BREAK_PROJECTILE_WIRE_MAGIC=0x4a505242`、version=1、bytes=88、message id=0x4023；既有 BRCF/BRCE 和 golden 不变。
- 新库 `break_projectile_replica` 在本切片为 focused/test-only；不得声称远端 Launch、生产 core_app、完整客户端、位置复制、预测或共享 live World 已完成。
- 所有新公共结构只使用已有 C11 类型；C++20 公共头合同必须包含新头。不引入新依赖。
- 每个生产行为先取得真实 RED；缺 API 编译/链接 RED 后，最小桩必须再产生行为 RED。所有变异实际 RED 后精确恢复并重跑。
- 文档只记录实际执行结果；完整 parity、动态参考、真实 GPU、跨机、实体平台和全进程 Lua/core_app TSan 保持未完成。

---

### Task 1: BRPJ v1 类型、严格 codec 与直接测试目标

**Files:**
- Create: `engine/src/network/break_projectile_replica.h`
- Create: `engine/src/network/break_projectile_wire.c`
- Create: `engine/tests/test_break_projectile_replica.c`
- Modify: `engine/src/network/break_net_message_registry.h:80-88`
- Modify: `engine/CMakeLists.txt`（break_combat 附近的新独立库与 break_combat_wire 附近的新测试）
- Modify: `engine/tests/test_public_api_cpp20.cpp:14-50`

**Interfaces:**
- Produces: 规格中的 `BreakProjectileReplicaKind`、`BreakProjectileRetirement`、`BreakProjectileReplicaEvent`、`BreakProjectileWireResult` 和 opaque store 声明；Task 2 使用同一事件类型。

```c
BreakProjectileWireResult break_projectile_replica_encode(
    const BreakProjectileReplicaEvent *event, u8 *out, usize capacity);
BreakProjectileWireResult break_projectile_replica_decode(
    const u8 *data, usize size, BreakProjectileReplicaEvent *out);
```

- [x] **Step 1: 添加公共类型、固定 golden 和严格失败测试**

创建测试夹具，SPAWN 使用 kind=1、retirement=0、flags=0、weapon=1、event=1、projectile=2、level=3、owner=4、host=5、pos=(1,2,3)、dir=(0,0,1)、vel=(4,5,6)。固定 golden 为：

```c
static const u8 k_spawn_golden[BREAK_PROJECTILE_WIRE_BYTES] = {
    0x42,0x52,0x50,0x4a, 1,1,0,0, 1,0,0,0,
    1,0,0,0,0,0,0,0, 2,0,0,0,0,0,0,0,
    3,0,0,0,0,0,0,0, 4,0,0,0,0,0,0,0,
    5,0,0,0,0,0,0,0, 0,0,0x80,0x3f, 0,0,0,0x40,
    0,0,0x40,0x40, 0,0,0,0, 0,0,0,0,
    0,0,0x80,0x3f, 0,0,0x80,0x40, 0,0,0xa0,0x40,
    0,0,0xc0,0x40
};
```

新测试必须先验证 encode 与该数组逐字节一致、decode 后逐字段一致，再 encode 回同一数组。另建 RETIRE：kind=2、retirement=IMPACT、event=2、projectile=2、level=3，其余字段全零，验证 roundtrip。

加入表驱动拒绝：0..87 的全部长度、89 字节尾随、错误 magic/version/kind/retirement/flags、spawn 的零 event/projectile/level/owner/weapon、零/非有限 direction、其它向量 NaN/Inf、retire 的零 event/projectile/level/非法 retirement，以及 retire 的任一 owner/host/weapon/position/direction/velocity 非零。

编码非法输入或 capacity<88 时输出保持调用前的 0xA5；解码失败输出为全零。测试 `data=NULL`、`out=NULL` 和编码 `event=NULL`，不得崩溃。

- [x] **Step 2: 构建并取得缺 API RED，再用桩取得行为 RED**

添加 `break_projectile_replica` 静态库、`test_break_projectile_replica` 和公共头 include；使用项目已有 `Threads::Threads` 传递 owner 测试所需的真实线程链接，不新增依赖。Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_projectile_replica test_public_api_cpp20
./build-baseline/test_break_projectile_replica
```

Expected: 缺头/符号先 RED。加入声明、目标与只返回 OK/写零的最小 codec 桩后，golden、roundtrip 和非法输入测试必须行为 RED，而非只因链接失败。

- [x] **Step 3: 实现固定布局与 canonical 校验**

`break_projectile_wire.c` 使用局部 put/get 小端 helper 和 memcpy 传 f32 位模式，不做主机浮点算术。编码先校验事件，再写临时 88 字节零缓冲，最后 memcpy 到输出；容量不足返回 FULL。

解码先清输出，再要求 size=88 和 magic/version/reserved 正确；按偏移表读字段。`valid_event` 同时用于 encode/decode，严格执行 spawn/retire 的字段规则，只有完整成功才写 `*out`。

`break_net_message_registry.h` 只追加 `#define BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA 0x4023u` 与注释，不注册 handler、不改变既有条目。

- [x] **Step 4: GREEN、C++20 与变异**

Run:

```bash
./build-baseline/test_break_projectile_replica
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_replica|test_public_api_cpp20|test_break_combat_wire|test_break_net_registry)$'
```

分别临时接受尾随、忽略退役非零字段、接受 spawn NaN，必须 RED；精确恢复后重跑。确认既有 BRCE golden 没有改动。

- [x] **Step 5: 提交 codec**

```bash
git add engine/src/network/break_projectile_replica.h \
  engine/src/network/break_projectile_wire.c \
  engine/src/network/break_net_message_registry.h \
  engine/tests/test_break_projectile_replica.c \
  engine/tests/test_public_api_cpp20.cpp engine/CMakeLists.txt
git commit -m "feat(network): add canonical projectile replica wire"
```

---

### Task 2: 固定镜像槽、owner、回放防护与换代

**Files:**
- Modify: `engine/src/network/break_projectile_replica.h`
- Create: `engine/src/network/break_projectile_replica.c`
- Modify: `engine/tests/test_break_projectile_replica.c`
- Modify: `engine/CMakeLists.txt`（把 store 源加入既有新库）

**Interfaces:**
- Produces: 规格中的 `BreakProjectileReplicaResult` 与以下入口；不新增生产链接方。

```c
BreakProjectileReplicaResult break_projectile_replica_create(
    u32 capacity, u64 level_generation, BreakProjectileReplicaStore **out);
BreakProjectileReplicaResult break_projectile_replica_destroy(
    BreakProjectileReplicaStore *store);
BreakProjectileReplicaResult break_projectile_replica_apply(
    BreakProjectileReplicaStore *store, const BreakProjectileReplicaEvent *event);
BreakProjectileReplicaResult break_projectile_replica_get(
    const BreakProjectileReplicaStore *store, u64 projectile_id,
    BreakProjectileReplicaEvent *out);
BreakProjectileReplicaResult break_projectile_replica_active_count(
    const BreakProjectileReplicaStore *store, u32 *out);
BreakProjectileReplicaResult break_projectile_replica_rebaseline(
    BreakProjectileReplicaStore *store, u64 new_level_generation);
```

- [x] **Step 1: 写容量、生命周期、回放与 owner RED**

用两个容量槽写主行为测试：

1. spawn id=1/event=1，get 的每个出生字段与输入一致，count=1。
2. 同事件和同 id 的另一次 spawn 均 STALE，原槽不变。
3. spawn id=2/event=2，count=2；spawn id=3/event=3 因满容量 OVERLOAD，count/event/projectile 高水位不变。
4. retire id=2/event=3 成功，count=1；这同时证明前一 OVERLOAD 没有错误推进 event 高水位。重复该 retire 为 STALE。
5. spawn id=3/event=4 复用槽成功；随后用任何较低/相同 event 或 projectile id 回放均 STALE。
6. rebaseline 到 level=8 清活跃槽并允许新代 projectile id=1，但保留 event 高水位；旧 level 事件仍 STALE，新代 event id 必须递增。
7. 同代 rebaseline 和非零校验失败不清状态；未知 get/retire 返回 STALE 且不写输出。

新增 create 的 capacity=0/65、level=0、NULL 参数和失败时输出不变检查；不伪称已有分配故障注入覆盖 OOM。用真实 `PlatformThread` 调用 apply/get/count/rebaseline/destroy，全部必须 REJECTED；随后主线程仍可读并成功 destroy，证明非 owner destroy 没有释放。

- [x] **Step 2: 构建并观察缺 store 与最小桩 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_projectile_replica
./build-baseline/test_break_projectile_replica
```

Expected: 缺入口先链接 RED；加入只返回 OK 的兼容桩后，状态/count/owner/回放断言必须行为 RED。

- [x] **Step 3: 实现固定槽与高水位事务**

store 拥有 capacity、level、owner、`last_event_id`、`largest_projectile_id` 和固定数组。每个槽包含 active 与完整 spawn event，不保存外部指针。

apply 先检查指针/owner，再调用真实 `break_projectile_replica_encode` 到局部 88 字节完成 canonical 校验。使用局部 next 状态，只有全部 level/event/id/capacity 检查成功才提交槽和高水位。SPAWN 要求 id 大于本代高水位；RETIRE 要求当前活跃 id。任何失败不改变状态。

`rebaseline` 只在非零且不同代时清槽、更新 level、重置 projectile 高水位；保留 event 高水位。destroy(NULL)=OK；非 owner destroy=REJECTED 且不释放。get/count 不在失败时写输出。

- [x] **Step 4: GREEN、并发边界与变异**

Run:

```bash
./build-baseline/test_break_projectile_replica
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_replica|test_public_api_cpp20)$'
```

分别临时：接受重复 event、允许退役后同 id 重生、满容量覆盖已有槽、换代不清槽、非 owner destroy 仍释放。每项必须 RED 后精确恢复并重跑。owner 测试不得依赖调度时序或查看损坏报告来制造 RED。

- [x] **Step 5: 提交镜像存储**

```bash
git add engine/src/network/break_projectile_replica.h \
  engine/src/network/break_projectile_replica.c \
  engine/tests/test_break_projectile_replica.c engine/CMakeLists.txt
git commit -m "feat(network): add bounded projectile replica store"
```

---

### Task 3: 结构化 fuzz 与 CI 显式构建

**Files:**
- Create: `engine/tests/fuzz_projectile_replica.c`
- Modify: `engine/CMakeLists.txt`（fuzz target 与 smoke 注册）
- Modify: `.github/workflows/ci.yml` 的 Linux GCC ASan、Windows MSVC、Windows MinGW 显式 fuzz target 列表
- Modify: `engine/tests/test_ci_execution_semantics.cmake:333-361`

**Interfaces:**
- Consumes: Task 1–2 的公共 codec/store API。
- Produces: `fuzz_projectile_replica` 和 `fuzz_projectile_replica_smoke`，标签 `fuzz;network;combat`。

- [x] **Step 1: 先让 CI 显式目标合同 RED**

在 `test_ci_execution_semantics.cmake` 对现有显式 fuzz target 的循环列表加入 `fuzz_projectile_replica`，先不改 workflow。Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: 相关 Linux/Windows 显式构建步骤缺新 target，合同 RED。

- [x] **Step 2: 实现有界结构化 fuzz**

fuzzer 固定 seed 支持 `--seed N --iterations N`，默认 2000。种子包含合法 spawn/retire、全部短截断、尾随、非有限向量和非 canonical retire。变异包括 bit flip、插入、删除、截断、kind/retirement/flags 改变、id/event 高低位置零/置一。

每次 decode 后：

- 若接受，必须 size=88，重新编码成功且与原输入逐字节一致。
- 若拒绝，输出必须全零。
- 将接受的事件应用到 capacity=8 的真实 store；独立参考模型检查 count<=8、活跃 id 唯一、get 只返回已接受出生记录、退役不重复生效，且每次失败不会改变参考状态。
- 每隔固定轮次执行一次显式 rebaseline，验证旧代事件不能修改新代。

main 至少实际接受一个合法 spawn 和一个合法 retire，防止所有输入都被拒绝的假 fuzz；错误诊断打印 seed/iteration/offset。

- [x] **Step 3: 注册、CI 列表与 GREEN**

加入 `add_executable(fuzz_projectile_replica EXCLUDE_FROM_ALL ...)`、链接新库和：

```cmake
add_test(NAME fuzz_projectile_replica_smoke
         COMMAND fuzz_projectile_replica --seed 97 --iterations 2000)
set_tests_properties(fuzz_projectile_replica_smoke PROPERTIES
    LABELS "fuzz;network;combat")
```

把 `fuzz_projectile_replica` 加入三个 CI 显式构建列表，重跑 Step 1 合同。Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  fuzz_projectile_replica test_break_projectile_replica
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(fuzz_projectile_replica_smoke|test_break_projectile_replica|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
```

Expected: 新 fuzz 和全部既有 fuzz 均 PASS；fuzz 标签实际总数由 35 增至 36。

- [x] **Step 4: 变异与提交**

临时让 fuzz 接受尾随或让 store 满容量覆盖，驱动/模型必须 RED；精确恢复后重跑。提交：

```bash
git add engine/tests/fuzz_projectile_replica.c engine/CMakeLists.txt \
  .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake
git commit -m "test(network): fuzz projectile replica events"
```

---

### Task 4: 文档、独立评审、完整验证与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-projectile-replica-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-projectile-replica.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1–3 的提交与实际 RED/GREEN/fuzz 结果。
- Produces: `CRY-NETWORK-PROJECTILE-SPAWN-001` 的 source-derived + unit/fuzz 有限证据，不产生生产集成声明。

- [x] **Step 1: 同步当前事实和严格边界**

记录 88 字节布局、字段来源、owner/容量/回放/换代规则、实际测试数量和 fuzz 结果。parity 新条目不写 loopback/native/CI；只写 source-derived + unit/fuzz。`missing_capabilities.md` 只承认 focused/test-only 基础，不关闭生产复制缺口。`online_session_network.md` 与 `core_app_integration.md` 明确尚未接入生产路径，避免读者从 message id 推断已可用。

- [x] **Step 2: 独立评审并修复阻断问题**

调用 `superpowers:requesting-code-review`，提供规格、计划与 `7498dceed03fa6e6d1159966c7446611b3190d38..HEAD` 的实际差异。检查 canonical 字节、输出原子性、owner/生命周期、event/id 高水位、容量失败、换代、测试/fuzz 是否假绿，以及文档是否把 focused 基础误写为生产完成。

Critical/Important 必须先增加能捕获缺陷的 RED，再修复并由主实现重跑。Minor 记录但不扩大范围。

- [x] **Step 3: focused、全部 fuzz、no-tests 与 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_replica|test_public_api_cpp20|test_break_combat_wire|test_break_net_registry|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  test_break_projectile_replica test_public_api_cpp20 fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target test_break_projectile_replica
./build-combat-tsan/test_break_projectile_replica
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

记录实际数量、退出码和诊断；不外推为全进程 Lua/core_app TSan。

- [x] **Step 4: 完整普通构建和未过滤全量回归**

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
git diff --check
git status --short --branch
```

本切片新增直接测试和 fuzz smoke 各一项；若基线无其它变化，总数由 650 变为 **652**，对应 **648 PASS + 4 个既有条件 SKIP + 0 FAIL**，fuzz 为 **36**。以实际输出为准，不隐藏失败或把 skip 计为 PASS。

- [x] **Step 5: 提交实际验证记录**

```bash
git add docs/superpowers/specs/2026-12-10-projectile-replica-design.md \
  docs/superpowers/plans/2026-12-10-projectile-replica.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record projectile replica verification"
```

- [x] **Step 6: 对验证提交运行最终 HEAD 合同**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重新执行。

- [x] **Step 7: fast-forward 推送和真实远端核对**

```bash
git ls-remote origin refs/heads/cryengine-behavior-parity
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

推送前远端必须仍是本地祖先；若前进则停止，不强推。空 Actions 不是 CI 通过，PR 为空就如实记录。

- [x] **Step 8: 最终远端状态文档事务**

实际推送后记录首个交付 SHA、CI/PR。最终状态提交不在文件内自引用其 SHA；对该提交重跑 Step 6，fast-forward 推送并核对最终完整 SHA。保留两个 worktree，不合入 master，长期 CryENGINE parity 继续 active。

执行记录：验证提交 `21134249933a5b946f1cb148cd356e2d59eabad3` 的 Step 6 实测 **3/3 PASS**（187.58 秒）。推送前后远端分别为 `7498dceed03fa6e6d1159966c7446611b3190d38` 和上述验证提交；首轮 `gh run list` 为空、`gh pr list --state all` 为 `[]`，因此 CI 为 NOT RUN，PR 为无。最终状态提交只记录这些既有事实，其完整 SHA 由最终 `ls-remote` 和交付回复提供。

## 计划自审记录

- 规格 §1–3 的 focused 范围、参考和方案由 Global Constraints/Task 1 落实；没有生产 World、远端 Launch 或第二套传输声明。
- 规格 §4 的固定 88 字节布局、canonical 与输出原子性由 Task 1 的固定 golden、全截断/尾随和对抗矩阵覆盖。
- 规格 §5 的固定容量、owner、event/id 高水位、槽复用和换代由 Task 2 覆盖；满容量失败不得推进高水位。
- 规格 §6–7 的 RED/GREEN、结构化 fuzz、CI 显式构建、sanitizer、全量、独立评审、文档和远端事务由 Task 1–4 覆盖。
- 类型一致：wire 返回 OK/INVALID/FULL；store 返回 OK/INVALID/REJECTED/STALE/OVERLOAD/OOM；projectile/event id 为 u64，owner/host 使用 BreakNetEntityId，所有向量为既有 Vec3。
- 本切片新增两个 CTest，目标总数 652、648 PASS+4 SKIP、36 fuzz 只是由当前 650 基线推导的检查；最终以实际注册和输出为准。
