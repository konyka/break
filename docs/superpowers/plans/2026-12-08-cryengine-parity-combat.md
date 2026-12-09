# CryENGINE 权威即时命中战斗 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在最新 Break 主线上，以 TDD 交付一个由 Snowflake 认证会话承载的即时命中战斗闭环：合法开火经服务端命中、扣血、死亡和 Aspect 复制，未授权或重复请求不产生伤害。

**Architecture:** `break_kernel` 只拥有 Actor/武器/伤害领域状态；窄命中回调把物理和延迟补偿隔在应用适配层；`break_combat` 负责严格线编解码和每连接授权/去重；`core_app` 在 owner LogicThread 绑定真实 Actor、物理代理和现有 Aspect 复制。网络 I/O 继续由 pin 住的 Snowflake 实现。

**Tech Stack:** C11、CMake/CTest、现有 `test_framework.h`、Snowflake `snow::net`、OpenSSL、Break ECS/Aspect/Physics/Prediction。

## Global Constraints

- 设计依据：`docs/superpowers/specs/2026-12-08-cryengine-parity-combat-design.md`；参考版本固定为 CryENGINE v3.1.2 Build 1742。
- 执行工作树为 `.worktrees/cryengine-behavior-parity`，基线为 `853afc22966ad1bd6b19eefe4c5a36bb48719706`。不得修改或携带主工作树中未提交的 `authority_merge` 文件。
- Snowflake 来源固定为 `/home/timeshift/opensource/snowflake`，pin 固定为 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不得复制其源码、绕过 pin 或实现第二套 socket/reactor/TLS。
- 引擎保持 C11；测试使用 `TEST`/`ASSERT_*`/`RUN_TEST`；构建并行度为 3；新增公开名遵守 `test_repo_naming_contract`。
- 本计划只交付即时命中。projectile、近战、爆炸、多人完整所有权迁移和完整 CryNetwork parity 都是后续规格。
- `core_app` 仍没有完整生产客户端。本计划的真实回路是“生产 `core_app` 服务端 + 独立 `test_core_app_net_client`”，文档不得写成生产客户端完成。
- 每个任务先保存 RED 输出，再最小实现到 GREEN；每个任务单独提交。发现超出设计的错误时停止扩展并回到设计，不靠跳过测试交付。

## 文件边界

| 文件 | 责任 |
|---|---|
| `engine/src/kernel/break_kernel_combat.{h,c}` | Actor 生命、死亡、复活、伤害事务与即时命中编排 |
| `engine/src/kernel/break_kernel_internal.h` | 每 Actor 的内部战斗字段，不暴露网络类型 |
| `engine/src/kernel/break_kernel_actor.c` | spawn/despawn 时初始化和清理战斗字段 |
| `engine/src/kernel/break_kernel_weapons.c` | 死亡后拒绝开火，保留既有弹药/装填语义 |
| `engine/src/network/break_combat_wire.{h,c}` | BRCF/BRCE 的严格小端编解码，不做 I/O |
| `engine/src/network/break_combat_session.{h,c}` | 认证连接到 Actor 的授权、固定收件队列、去重、事件发送 |
| `engine/src/network/break_net_message_registry.{h,c}` | 消息 id、阶段、上限和重复策略 |
| `engine/src/physics/physics.{h,c}` | 带 layer/mask 且忽略指定射手句柄的 raycast |
| `engine/apps/core_app/core_app_combat.{h,c}` | 真实物理/回溯适配、Actor 绑定、Aspect 生命/死亡发布 |
| `engine/apps/core_app/core_app_net_transport.{h,c}` | 可选 combat 运行时所有权及 tick/close/rebaseline 接线 |
| `engine/tests/test_break_kernel_combat.c` | 纯领域和即时命中编排测试 |
| `engine/tests/test_break_combat_wire.c` | golden、round-trip、畸形输入测试 |
| `engine/tests/test_break_combat_session.c` | 授权、乱序/重复、生命周期和发送失败测试 |
| `engine/tests/test_core_app_combat.c` | 真实物理/回溯和 Aspect 适配测试 |
| `engine/tests/test_core_app_net_client.c` | 独立真实客户端战斗场景 |
| `engine/tests/test_core_app_network.cmake` | 生产服务端与独立客户端的进程级门禁 |
| `docs/design/cryengine_parity.md` | 当前参考契约与证据矩阵 |
| `docs/design/items_weapons.md` | 武器、命中、伤害、死亡的实际边界 |
| `docs/design/online_session_network.md` | 新消息和真实 Snowflake 证据 |
| `docs/design/core_app_integration.md` | 生产接线、owner 和生命周期 |
| `docs/Implementation_Status.md` | 只记录实际执行结果 |
| `docs/cross_engine/missing_capabilities.md` | 只关闭已有证据覆盖的条目 |

---

### Task 1: 建立参考契约与 Actor 生命/死亡事务

**Files:**
- Create: `engine/src/kernel/break_kernel_combat.h`
- Create: `engine/src/kernel/break_kernel_combat.c`
- Create: `engine/tests/test_break_kernel_combat.c`
- Modify: `engine/src/kernel/break_kernel_internal.h:16-26`
- Modify: `engine/src/kernel/break_kernel_actor.c:13-21,99-124`
- Modify: `engine/CMakeLists.txt:880-889,5736-5750`
- Modify: `docs/design/cryengine_parity.md`

**Interfaces:**
- Consumes: 既有 `BreakKernel`、`Entity`、`BreakKernelError`、`break_kernel_actor_slot()` 和 owner-thread 规则。
- Produces: 后续任务使用的 `BreakKernelDamage`、`BreakKernelDamageResult`、`break_kernel_combat_apply_damage()`、`break_kernel_combat_revive()`、`break_kernel_combat_health()`。

- [x] **Step 1: 写入 source-derived 参考契约**

在 `docs/design/cryengine_parity.md` 新建当前事实表，明确这些已读源码事实：

| 合约 id | 参考位置 | 必须固定的行为 |
|---|---|---|
| `CRY-ACTOR-HEALTH-001` | 游戏逻辑层的 `Actor.cpp` 构造函数 | 初始生命与上限均为 100 |
| `CRY-ACTOR-HEALTH-002` | `Actor.cpp::SetHealth` | 新生命不超过上限；只有值变化并越过非正阈值才触发停止开火路径 |
| `CRY-WEAPON-SERVER-001` | `WeaponClientServer.cpp::SvRequestShoot` | 无 Actor 或生命非正的连接不能请求射击 |
| `CRY-HIT-SERVER-001` | `GameRulesClientServer.cpp::ServerHit` | 处理中再次进入的 hit 进入 FIFO，之后按序处理 |
| `CRY-ACTOR-DEATH-001` | `Actor.cpp::NetKill`、`GameRules.cpp::KillPlayer` | 死亡通知驱动客户端状态/表现，客户端不是伤害授权方 |

同时记录：`CHECK_OWNER_REQUEST` 在当前参考源码中的异常行为是安全发现，不得复制为授权绕过；本计划只接受认证连接与其绑定 Actor 相同的情况。每项证据标为 `source-derived`，不是 Cry 可执行差分结果。

- [x] **Step 2: 先注册测试并写失败用例**

把列表改为 `foreach(kernel_test IN ITEMS actor items weapons actions move level area flow combat)`，并把 `src/kernel/break_kernel_combat.c` 加入 `break_kernel`。新增测试：

```c
#include "test_framework.h"
#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_combat.h>

static World *make_world(void) {
    World *world = world_create();
    world_register_component(world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    return world;
}

static Entity spawn_actor(BreakKernel *kernel) {
    ComponentType component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc desc = {"pawn", &component, 1u, NULL};
    u32 class_id = 0u;
    Entity entity = ENTITY_NULL;
    BreakKernelError registered = break_kernel_register_class(kernel, &desc, &class_id);
    if (registered == BREAK_KERNEL_REJECTED) {
        class_id = 1u;
    } else if (registered != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    BreakKernelSpawn spawn;
    memset(&spawn, 0, sizeof(spawn));
    spawn.class_id = class_id;
    if (break_kernel_spawn(kernel, &spawn, &entity) != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    return entity;
}

TEST(actor_starts_at_the_reference_health_and_damage_is_transactional) {
    World *world = make_world();
    BreakKernel *kernel = break_kernel_create(world, NULL);
    ASSERT_NOT_NULL(kernel);
    Entity shooter = spawn_actor(kernel);
    Entity target = spawn_actor(kernel);
    i32 health = -1;
    ASSERT_EQ(break_kernel_combat_health(kernel, target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100);
    BreakKernelDamage hit = {shooter, target, 1u, 7u};
    BreakKernelDamageResult result;
    memset(&result, 0, sizeof(result));
    ASSERT_EQ(break_kernel_combat_apply_damage(kernel, &hit, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.previous_health, 100);
    ASSERT_EQ(result.health, 93);
    ASSERT_EQ(result.target.index, target.index);
    ASSERT_EQ(result.target.generation, target.generation);
    ASSERT_EQ(result.transaction, 1u);
    ASSERT_FALSE(result.died);
    break_kernel_destroy(kernel);
    world_destroy(world);
}

TEST(lethal_damage_stops_the_target_and_repeated_damage_does_not_rekill) {
    World *world = make_world();
    BreakKernel *kernel = break_kernel_create(world, NULL);
    ASSERT_NOT_NULL(kernel);
    Entity shooter = spawn_actor(kernel);
    Entity target = spawn_actor(kernel);
    BreakKernelDamage hit = {shooter, target, 1u, 100u};
    BreakKernelDamageResult result;
    ASSERT_EQ(break_kernel_combat_apply_damage(kernel, &hit, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.health, 0);
    ASSERT_TRUE(result.died);
    u64 transaction = result.transaction;
    ASSERT_EQ(break_kernel_combat_apply_damage(kernel, &hit, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.health, 0);
    ASSERT_FALSE(result.died);
    ASSERT_EQ(result.transaction, transaction);
    break_kernel_destroy(kernel);
    world_destroy(world);
}
```

再添加精确负例：NULL 参数返回 `INVALID`；损坏的 shooter/target generation 返回 `STALE`；非 owner 返回 `REJECTED`；死亡 shooter 返回 `REJECTED`；`damage > 10000u` 返回 `INVALID`；这些路径预填的 result 逐字节不变。复活用例要求 `break_kernel_combat_revive()` 恢复 100、递增 combat generation 并分配新事务 id，旧 Entity 的 generation 语义不被改写。

- [x] **Step 3: 运行并取得编译 RED，再以桩取得行为 RED**

Run:

```bash
cmake -S engine -B build-baseline -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-baseline --parallel 3 --target test_break_kernel_combat
```

Expected: 首次因缺少 `break_kernel_combat.h` 编译失败。加入声明和返回 `BREAK_KERNEL_FAILED` 的桩后重跑，必须看到生命断言失败；保存两种输出，不把缺目标当作最终 RED。

- [x] **Step 4: 实现最小生命/死亡领域**

公共类型固定为：

```c
#define BREAK_KERNEL_DEFAULT_HEALTH 100

typedef struct BreakKernelDamage {
    Entity shooter;
    Entity target;
    u32 weapon_id;
    u32 damage;
} BreakKernelDamage;

typedef struct BreakKernelDamageResult {
    Entity target;
    i32 previous_health;
    i32 health;
    u32 weapon_id;
    u64 transaction;
    bool died;
} BreakKernelDamageResult;

BreakKernelError break_kernel_combat_health(const BreakKernel *kernel,
                                             Entity entity, i32 *out_health);
BreakKernelError break_kernel_combat_apply_damage(BreakKernel *kernel,
                                                  const BreakKernelDamage *damage,
                                                  BreakKernelDamageResult *out);
BreakKernelError break_kernel_combat_revive(BreakKernel *kernel, Entity entity,
                                            BreakKernelDamageResult *out);
```

`break_kernel_combat.h` 纳入 `kernel/break_kernel.h` 以取得既有 `BreakKernelError`/`BreakKernel` 公共类型；`break_kernel.h` 在既有公共声明之后纳入该头。pragma-once 保护双向包含，C++ 侧各有 `extern "C"`。Task 2 的命中类型也放进同一个头，不在其他头复制定义。

`BreakKernelActor` 增加 `i32 health; i32 max_health; u32 combat_generation;`；`BreakKernel` 增加 `u64 combat_transaction;`。`occupy_slot()` 将两者初始化为 100；despawn 清零健康、代际和武器状态。`alive` 继续只表示 Actor 槽是否占用，不改其既有含义。

伤害实现使用 `i64 candidate = (i64)actor->health - (i64)damage->damage`，超出 `INT32_MIN..max_health` 时返回 `OVERLOAD`，不写任何状态。死亡 shooter 或非法 weapon id 返回 `REJECTED`；已死亡 target 返回 OK 且结果表示无新变化。只有实际生命变化才推进事务；`died` 精确等于 `previous_health > 0 && health <= 0`。复活只允许已死亡且存活的 Actor 槽，恢复默认上限并推进事务和 combat generation。

- [x] **Step 5: 运行 focused 回归并提交**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_kernel_combat test_break_kernel_actor test_break_kernel_items \
  test_break_kernel_weapons
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_combat|test_break_kernel_actor|test_break_kernel_items|test_break_kernel_weapons|test_break_kernel_target_contract)$'
```

Expected: 全部通过。临时去掉事务溢出检查、死亡边沿和 despawn 清理，各自必须有对应 RED；恢复后重跑。

Commit:

```bash
git add engine/src/kernel engine/tests/test_break_kernel_combat.c \
  engine/CMakeLists.txt docs/design/cryengine_parity.md
git commit -m "kernel: add authoritative actor health and damage transactions"
```

---

### Task 2: 死亡武器门控与即时命中编排

**Files:**
- Modify: `engine/src/kernel/break_kernel.h`
- Modify: `engine/src/kernel/break_kernel_combat.c`
- Modify: `engine/src/kernel/break_kernel_weapons.c:209-241`
- Modify: `engine/tests/test_break_kernel_weapons.c`
- Modify: `engine/tests/test_break_kernel_combat.c`
- Modify: `docs/design/items_weapons.md`

**Interfaces:**
- Consumes: Task 1 的生命/伤害 API；既有 `break_kernel_weapon_fire()`。
- Produces: `BreakKernelCombatHitProvider`、`BreakKernelCombatShot`、`break_kernel_combat_fire()`，供 Task 3 的命中提供者和 Task 5 的会话层调用。

- [x] **Step 1: 写死亡门控和命中/未命中 RED**

在武器套件中用 `break_kernel_combat_apply_damage()` 使 shooter 死亡，然后断言：

```c
TEST(dead_actor_cannot_fire_or_consume_ammo) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    BreakKernelDamage lethal = {other, actor, WEAPON_ID, 100u};
    BreakKernelDamageResult damage;
    ASSERT_EQ(break_kernel_combat_apply_damage(kernel, &lethal, &damage), BREAK_KERNEL_OK);
    BreakKernelFireIntent before = sentinel_intent();
    BreakKernelFireIntent fire = before;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    ASSERT_EQ(kernel->fire_sequence, 0u);
    destroy_kernel(kernel, world);
}
```

编排接口固定为：

```c
typedef struct BreakKernelCombatHit {
    Entity target;
    Vec3 point;
    f32 distance;
} BreakKernelCombatHit;

typedef BreakKernelError (*BreakKernelCombatRaycastFn)(
    void *user, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick, BreakKernelCombatHit *out_hit);

typedef struct BreakKernelCombatHitProvider {
    void *user;
    BreakKernelCombatRaycastFn raycast;
} BreakKernelCombatHitProvider;

typedef struct BreakKernelCombatShot {
    BreakKernelFireIntent fire;
    BreakKernelCombatHit hit;
    BreakKernelDamageResult damage;
    BreakKernelError hit_error;
    bool has_hit;
} BreakKernelCombatShot;

BreakKernelError break_kernel_combat_fire(
    BreakKernel *kernel, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick,
    const BreakKernelCombatHitProvider *provider, BreakKernelCombatShot *out);
```

测试 fake provider 分别返回目标、空目标和 `BREAK_KERNEL_FAILED`。合法射线先扣弹再解析；未命中不调用伤害；命中调用 Task 1 的伤害事务；提供者失败必须保留已提交开火并在 `hit_error` 中报告，不能伪装为弹药未扣。非法 origin/direction/max_distance 在任何开火前返回 `INVALID`，`out` 不变。

- [x] **Step 2: 验证 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_kernel_weapons test_break_kernel_combat
ctest --test-dir build-baseline --output-on-failure -R \
  '^(test_break_kernel_weapons|test_break_kernel_combat)$'
```

Expected: 缺少接口时编译失败；最小桩下死亡开火、命中扣血和提供者失败语义均失败。

- [x] **Step 3: 实现最小编排**

`break_kernel_weapon_fire()` 在成功槽查询后增加：

```c
if (kernel->actors[slot].health <= 0) {
    return BREAK_KERNEL_REJECTED;
}
```

`break_kernel_combat_fire()` 的顺序固定为：参数和 owner 预检 → `break_kernel_weapon_fire()` → provider raycast → 命中时 `break_kernel_combat_apply_damage()` → 提交调用方的 `BreakKernelCombatShot`。provider 为空返回 `INVALID`；`ENTITY_NULL` 目标表示 miss。`hit_error != BREAK_KERNEL_OK` 时保留 `fire`，不伪造伤害。先构造局部 shot，只有开火已被接受才写 `out`。

- [x] **Step 4: 回归、文档和提交**

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_|test_core_style_prototype)'
```

Expected: 全部通过。`items_weapons.md` 把当前事实改为已有即时命中编排，但仍无生产网络接线；保留 projectile 等后续缺口。

Commit:

```bash
git add engine/src/kernel engine/tests/test_break_kernel_weapons.c \
  engine/tests/test_break_kernel_combat.c docs/design/items_weapons.md
git commit -m "kernel: resolve authoritative hits after accepted weapon fire"
```

---

### Task 3: 物理射手过滤与当前/回溯命中适配

**Files:**
- Modify: `engine/src/physics/physics.h:191-215`
- Modify: `engine/src/physics/physics.c:2182-2224`
- Modify: `engine/tests/test_physics.c`
- Create: `engine/apps/core_app/core_app_combat.h`
- Create: `engine/apps/core_app/core_app_combat.c`
- Create: `engine/tests/test_core_app_combat.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/design/cryengine_parity.md`

**Interfaces:**
- Consumes: Task 2 的 `BreakKernelCombatHitProvider`；既有 `BreakLagComp`、`PhysicsWorld`、`BreakNetEntityMap`。
- Produces: `physics_raycast_filtered_ignore()` 和 `CoreAppCombatScene`，供 Task 6 绑定生产关卡。

- [x] **Step 1: 先写 ignore-handle 的物理 RED**

新增公开签名：

```c
bool physics_raycast_filtered_ignore(const PhysicsWorld *pw, Vec3 origin, Vec3 dir,
                                     f32 max_dist, u32 mask,
                                     PhysicsBodyHandle ignore,
                                     PhysicsBodyHandle *out_body, f32 *out_t);
```

测试场景在同一射线上依次放射手、近目标和远目标；要求忽略射手后命中近目标，layer/mask 仍能排除近目标，旧 ignore generation 不错误排除复用槽。现有 `physics_raycast_filtered()` 必须保持旧行为。

- [x] **Step 2: 实现单个物理扩展**

`PhysicsRayFilter` 增加 `PhysicsBodyHandle ignore`。接受器在对象槽等于 ignore.index 且当前 generation 等于 ignore.generation 时排除；旧 `physics_raycast_filtered()` 用 `PHYSICS_BODY_HANDLE_INVALID` 调用新入口。原 mask、有限值、BVH 和返回语义不变。

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_physics
ctest --test-dir build-baseline --output-on-failure -R '^test_physics$'
```

Expected: 新用例在旧实现上不忽略射手而失败，实现后全套通过。

- [x] **Step 3: 写生产场景适配 RED**

`CoreAppCombatScene` 持有借用 `PhysicsWorld`、创建时分配的 `BreakLagComp`、固定两项的 `Entity`/body/persistent-id 映射和当前 tick。接口为：

```c
typedef struct CoreAppCombatScene CoreAppCombatScene;

CoreAppCombatScene *core_app_combat_scene_create(PhysicsWorld *physics,
                                                  u32 history_ticks,
                                                  u32 max_rewind_ticks);
void core_app_combat_scene_destroy(CoreAppCombatScene *scene);
bool core_app_combat_scene_bind(CoreAppCombatScene *scene, u32 slot, Entity entity,
                                PhysicsBodyHandle body, BreakNetEntityId persistent_id);
bool core_app_combat_scene_record(CoreAppCombatScene *scene, u64 tick,
                                  const BreakLagCompBox *boxes, u32 count);
BreakKernelError core_app_combat_scene_raycast(void *user, Entity shooter,
                                               Vec3 origin, Vec3 direction,
                                               f32 max_distance, u64 view_tick,
                                               BreakKernelCombatHit *out_hit);
```

RED 场景：射手与目标各有一个真实 capsule；当前 tick 命中经真实 BVH raycast；目标移动后旧 view tick 经 `BreakLagComp` 命中旧位置；未来 tick/过老 tick 返回 `REJECTED`；射手不能命中自己；未绑定 body、空场景和容量错误不改变输出。

- [x] **Step 4: 实现适配并验证**

当前 tick 用 `physics_raycast_filtered_ignore()`，把 body 映射回 Entity；早于当前 tick 用持久 id 调用 `break_lag_comp_raycast()`，再经绑定映射回 Entity。每次 record 对全部已绑定实体写入其真实 box；失败不推进当前 tick。scene 不拥有物理 body 或 Actor，destroy 只释放自己的历史和映射。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_combat test_physics test_break_lag_compensation
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_combat|test_physics|test_break_lag_compensation)$'
```

Expected: 全部通过。`cryengine_parity.md` 记录当前命中与回溯各自的直接测试，不把其写成公网延迟证明。

Commit:

```bash
git add engine/src/physics engine/apps/core_app/core_app_combat.* \
  engine/tests/test_physics.c engine/tests/test_core_app_combat.c \
  engine/CMakeLists.txt docs/design/cryengine_parity.md
git commit -m "combat: bind physical and rewound hits to actor identities"
```

---

### Task 4: BRCF 开火请求与 BRCE 事件的严格线协议

**Files:**
- Create: `engine/src/network/break_combat_wire.h`
- Create: `engine/src/network/break_combat_wire.c`
- Create: `engine/tests/test_break_combat_wire.c`
- Modify: `engine/src/network/break_net_message_registry.h:60-82`
- Modify: `engine/src/network/break_net_message_registry.c:69-155`
- Modify: `engine/tests/test_break_net_registry.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/design/online_session_network.md`

**Interfaces:**
- Consumes: `BreakNetOwnedMessage`、`BreakNetMessageDefinition` 和 Task 1 的持久 id/战斗字段。
- Produces: `BreakCombatFireRequest`、`BreakCombatEvent`、`break_combat_wire_*_encode/decode()` 和消息 id。

- [x] **Step 1: 写逐字节 golden 与严格解码 RED**

`break_combat_wire.h` 明确包含 `core/types.h`、`math/math.h`、`ecs/net_entity_map.h`；`BreakNetEntityId` 不在 wire 头中重定义。公共常量与类型：

```c
#define BREAK_COMBAT_FIRE_MAGIC 0x46435242u
#define BREAK_COMBAT_EVENT_MAGIC 0x45435242u
#define BREAK_COMBAT_WIRE_VERSION 1u
#define BREAK_COMBAT_FIRE_BYTES 64u
#define BREAK_COMBAT_EVENT_BYTES 80u
#define BREAK_NET_MESSAGE_ID_COMBAT_FIRE 0x4020u
#define BREAK_NET_MESSAGE_ID_COMBAT_EVENT 0x4021u

typedef struct BreakCombatFireRequest {
    u64 sequence;
    u64 level_generation;
    u64 view_tick;
    Vec3 origin;
    Vec3 direction;
    f32 max_distance;
    u32 prediction_handle;
} BreakCombatFireRequest;

typedef enum BreakCombatEventKind {
    BREAK_COMBAT_EVENT_SHOT = 1,
    BREAK_COMBAT_EVENT_DAMAGE = 2,
    BREAK_COMBAT_EVENT_DEATH = 3,
    BREAK_COMBAT_EVENT_REVIVE = 4
} BreakCombatEventKind;

typedef struct BreakCombatEvent {
    BreakCombatEventKind kind;
    u16 flags;
    u64 level_generation;
    u64 event_id;
    u64 transaction;
    BreakNetEntityId source;
    BreakNetEntityId target;
    u32 weapon_id;
    i32 health;
    u32 prediction_handle;
    f32 hit_distance;
    Vec3 hit_point;
} BreakCombatEvent;
```

BRCF/v1 精确 64 字节：`magic[4] || version:u8 || reserved_zero[3] || sequence:u64le || level:u64le || view_tick:u64le || origin:f32le[3] || direction:f32le[3] || max_distance:f32le || prediction_handle:u32le`。

BRCE/v1 精确 80 字节：`magic[4] || version:u8 || kind:u8 || flags:u16le || level:u64le || event_id:u64le || transaction:u64le || source:u64le || target:u64le || weapon:u32le || health:i32le || prediction_handle:u32le || hit_distance:f32le || hit_point:f32le[3] || reserved_zero:u32le`。

golden 用非平凡值逐字段验证，例如 sequence=`0x0102030405060708`，origin=`(1,-2,3.5)`，event 同时含非零 health 和命中点。解码测试遍历每个截断长度、尾随一字节、错误 magic/version/kind、非零保留字节、非有限浮点、零序号/level/event id；所有失败清零输出。

- [x] **Step 2: 取得 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_combat_wire test_break_net_registry
```

Expected: 初因源文件/接口缺失失败；最小桩下 golden 和非法输入用例失败。

- [x] **Step 3: 实现 codec 与 registry**

先建立清晰的库边界，wire 在无 Snowflake 的构建也可用，session 只在 Snowflake 开启时加入：

```cmake
add_library(break_combat STATIC src/network/break_combat_wire.c)
set_property(TARGET break_combat PROPERTY C_STANDARD 11)
target_include_directories(break_combat PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_combat PUBLIC break_kernel)
if(BREAK_ENABLE_SNOWFLAKE)
    target_sources(break_combat PRIVATE src/network/break_combat_session.c)
    target_link_libraries(break_combat PUBLIC break_net)
endif()
```

`test_break_combat_wire` 链接 `break_combat`；`test_break_combat_session` 位于 Snowflake 测试块并链接 `break_combat break_net_test`。`core_app` 只在既有网络块中链接 `break_combat`，离线目标不获得 Session/Snowflake 依赖。

新增公开结果枚举 `BreakCombatWireResult`：`BREAK_COMBAT_WIRE_OK = 0`、`BREAK_COMBAT_WIRE_INVALID`、`BREAK_COMBAT_WIRE_FULL`。`FULL` 只表示调用方输出容量不足；`INVALID` 覆盖非法参数和不可信线数据。公开函数为：

```c
BreakCombatWireResult break_combat_fire_encode(const BreakCombatFireRequest *request,
                                                u8 *out, usize capacity);
BreakCombatWireResult break_combat_fire_decode(const u8 *data, usize size,
                                                BreakCombatFireRequest *out);
BreakCombatWireResult break_combat_event_encode(const BreakCombatEvent *event,
                                                 u8 *out, usize capacity);
BreakCombatWireResult break_combat_event_decode(const u8 *data, usize size,
                                                 BreakCombatEvent *out);
```

实现只使用显式移位和 `memcpy` 读写整数/f32 位模式；每个写函数先检查所有字段和容量，再提交整个输出。解码先完成全部校验，再写 `out`。

默认 registry 新增两项，均为版本 1、`AUTHENTICATED`、`IDEMPOTENT`，payload 上限分别精确等于 64/80；registry count 从 36/33 调整为 38/35。`test_break_net_registry` 验证默认 envelope 接受两个 id 的真实最大载荷，并继续验证自定义 registry 与默认 codec 的边界。

- [x] **Step 4: 回归、文档和提交**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_combat_wire test_break_net_registry test_break_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_wire|test_break_net_registry|test_break_session)$'
```

Expected: 全部通过。`online_session_network.md` 写入精确布局、方向和“TCP 回路上的可靠性语义不冒充 Cry UDP 无序实现已完成”的边界。

Commit:

```bash
git add engine/src/network engine/tests/test_break_combat_wire.c \
  engine/tests/test_break_net_registry.c engine/CMakeLists.txt \
  docs/design/online_session_network.md
git commit -m "network: add strict combat request and event wire codecs"
```

---

### Task 5: 每连接授权、固定收件队列与事件发送

**Files:**
- Create: `engine/src/network/break_combat_session.h`
- Create: `engine/src/network/break_combat_session.c`
- Create: `engine/tests/test_break_combat_session.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/design/online_session_network.md`

**Interfaces:**
- Consumes: Task 2 的开火编排、Task 4 的 codec、现有 `BreakSessionManager`/`BreakNetReactor`/`BreakReplayWindow`。
- Produces: `BreakCombatSession` 的 open/close/attach/pump/publish API，供 Task 6 持有。

- [x] **Step 1: 写授权、去重和生命周期 RED**

接口固定为：

```c
typedef struct BreakCombatSession BreakCombatSession;
typedef void (*BreakCombatSessionEmitFn)(void *user, const BreakCombatEvent *event);

typedef struct BreakCombatSessionConfig {
    BreakNetReactor *reactor;
    BreakKernel *kernel;
    BreakKernelCombatHitProvider hit_provider;
    BreakNetEntityMap *entities; /* 借用的持久实体映射，覆盖 shooter 与所有可命中目标 */
    u32 world_key;
    BreakCombatSessionEmitFn emit;
    void *emit_user;
    usize max_connections;
    u64 level_generation;
} BreakCombatSessionConfig;

typedef struct BreakCombatSessionStats {
    u64 accepted;
    u64 rejected;
    u64 duplicates;
    u64 send_failed;
    u64 events_sent;
} BreakCombatSessionStats;

BreakCombatSession *break_combat_session_create(const BreakCombatSessionConfig *config);
void break_combat_session_destroy(BreakCombatSession *session);
bool break_combat_session_attach(BreakCombatSession *session,
                                 BreakSessionManager *manager);
bool break_combat_session_open(BreakCombatSession *session,
                               BreakConnectionKey connection, Entity shooter);
bool break_combat_session_close(BreakCombatSession *session,
                                BreakConnectionKey connection);
u32 break_combat_session_pump(BreakCombatSession *session, u32 budget);
BreakNetSendResult break_combat_session_publish(BreakCombatSession *session,
                                                BreakConnectionKey recipient,
                                                const BreakCombatEvent *event);
u32 break_combat_session_publish_all(BreakCombatSession *session,
                                     const BreakCombatEvent *event);
bool break_combat_session_rebaseline(BreakCombatSession *session,
                                     BreakKernel *kernel, u64 level_generation);
void break_combat_session_stats(const BreakCombatSession *session,
                                BreakCombatSessionStats *out);
```

测试通过真实 `BreakSessionManager` 的 handler 注册和 `break_net_reactor_enqueue_message_for_test()` 投递，不在 handler 内直接改战斗状态。每个 slot 包含 shooter、当前 level、`BreakReplayWindow` 和容量 8 的固定 BRCF 队列。

必须覆盖：未 open、未认证、错误 level、空弹匣、死亡 shooter、重复序号、窗口内乱序、过老序号、队列满、budget=0、close 后迟到包、key 复用后旧包、容量满。合法乱序请求按到达顺序进入 FIFO；每个序号至多执行一次。重复/非法请求不扣弹、不推进 fire/combat transaction。

- [x] **Step 2: 取得 RED 并实现最小会话层**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
./build-baseline/test_break_combat_session
```

Expected: 先编译失败，桩实现下 handler 入队但 pump 不执行，合法伤害断言失败。

实现时 create 分配全部 slot/队列；attach 只注册 `BREAK_NET_MESSAGE_ID_COMBAT_FIRE`。handler 先检查 Session 为 `AUTHENTICATED`，再解码并复制入队；`pump` 在 owner LogicThread 调用 `break_kernel_combat_fire()`。只有校验和领域执行完成后才 `check_and_mark` 序号。发送事件使用 `break_combat_event_encode()` 和 `break_net_reactor_send()`，OVERLOAD/CLOSED 都计入 `send_failed`，不伪装送达。

计划复核补充：Task 4 的 BRCE 使用持久实体 id，但初版 Task 5 配置漏了映射入口。`entities/world_key` 是借用映射；open 必须解析 shooter，Session 包装命中提供者并在 `break_kernel_combat_fire()` 进入伤害事务之前解析目标 id。映射缺失的目标返回 STALE，保留已接受的开火但不扣血，不用局部 Entity index 冒充跨 World id。SHOT 的 transaction 保存开火序号，DAMAGE/DEATH 保存生命事务号；event id 跨 rebaseline 不复用。

`emit` 在每次领域提交后同步收到事件，顺序为 SHOT → DAMAGE（若生命变化）→ DEATH/REVIVE（若状态跨越）；它使上层能在同一 owner 上更新 Aspect 并安排通知，但不得重入 `pump()`。`publish()` 只发送给指定 recipient；`publish_all()` 按 open slot 下标升序发送并返回成功入队数，失败只计数，不中断其他接收方。

`rebaseline()` 只接受非零新 level 和非空 kernel；它清所有 slot、队列、replay window、旧 level 的待发事件并更新借用 kernel/level。close 清整个 slot；同 key 新 open 重置 replay window 和队列。Session 对象及其 attach 的 handler 必须活过 manager 的所有后续消息分派；runtime 先停止并 drain transport，再销毁 Session 和 manager。

- [x] **Step 3: 验证发送失败与回归**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_combat_session test_break_session test_break_combat_wire
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_session|test_break_session|test_break_combat_wire)$'
```

Expected: 全部通过。临时在 handler 直接执行伤害、close 不清队列、允许序号 0 或省略重复检查，必须有独立 RED。

Commit:

```bash
git add engine/src/network/break_combat_session.* \
  engine/tests/test_break_combat_session.c engine/CMakeLists.txt \
  docs/design/online_session_network.md
git commit -m "network: authorize and deduplicate combat requests per connection"
```

---

### Task 6: core_app 可选战斗运行时与 Aspect 状态发布

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.h`
- Modify: `engine/apps/core_app/core_app_combat.c`
- Modify: `engine/apps/core_app/core_app_net_transport.h`
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/apps/core_app/core_app.c`
- Modify: `engine/apps/core_app/core_app.h`（combat 配置与 owner 生命周期 hook）
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/tests/test_core_app_combat.c`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_target_contract.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/design/core_app_integration.md`

**Interfaces:**
- Consumes: Task 3 的场景命中、Task 5 的会话、现有 Aspect store/replication 和 CoreLevel 的 `actor_runtime/user/chaser/physics`。
- Produces: `CoreAppCombatRuntime`、`core_app_combat_bind/tick/unbind()` 以及默认关闭的 `--combat`。

- [x] **Step 1: 先写配置和生命周期 RED**

`CoreAppNetTransportConfig` 增加 `bool combat;`，`CoreAppConfig` 同样增加对应字段。`--combat` 必须搭配 `--network --aspect-replication`；缺任一条件在打开 socket 前以 usage/2 拒绝。默认配置不产生战斗对象、消息 handler、Aspect schema 变化或 trace。

本切片的生产绑定明确限制为：首个经战斗 open 的认证连接绑定当前 `CoreLevel.user`，`CoreLevel.chaser` 是目标；第二个同时战斗绑定返回 OVERLOAD。它是首个垂直切片的所有权边界，不宣称完整多人 Actor 分配已完成。

在 combat 模式下：

- 为 user/chaser 注册武器 1：伤害 7、弹匣 32、开火间隔 0，并按现有规则装满 32 发；这样 Task 7 的 15 次合法伤害不需要中途装填。离线非 combat 的背包、武器和 trace 完全不变。该配置是本切片夹具，不冒充所有 Cry 武器的默认参数。
- 创建两个只参与命中的同步代理 body，collision layer=2、mask=0；它们不与普通物理对碰撞，但 raycast mask 2 可命中。
- 每 tick 从真实 user/chaser 位置同步代理，并记录 `BreakLagCompBox`。
- Aspect schema 只在 combat 模式追加 `{7,1,I32,4}`（health）和 `{8,1,U32,4}`（bit0 dead，其余位保留为零）；combat 关闭时 schema hash 与旧值一致。
- 伤害后先提交 Actor，再写 Aspect；事件发布使用稳定 transaction/event id。Aspect 写失败必须计入错误，不回滚已发生伤害。

- [x] **Step 2: 取得 RED 并实现绑定**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_combat test_core_app_net_transport core_app
```

Expected: 初因无 `CoreAppCombatRuntime`/配置字段编译失败；桩实现下 `--combat` 前提、Aspect 写入和断线清理用例失败。

新增核心接口：

```c
typedef struct CoreAppCombatRuntime CoreAppCombatRuntime;
typedef struct CoreAppCombatTransport {
    BreakSessionManager *sessions;
    BreakNetReactor *reactor;
    BreakAspectReplication *aspects;
    const BreakOnlineHandle *aspect_objects;
} CoreAppCombatTransport;
typedef struct CoreAppCombatBinding {
    BreakKernel *actors;
    PhysicsWorld *physics;
    Entity user;
    Entity chaser;
    u64 level_generation;
} CoreAppCombatBinding;

CoreAppCombatRuntime *core_app_combat_create(const CoreAppCombatTransport *transport);
void core_app_combat_destroy(CoreAppCombatRuntime *runtime);
bool core_app_combat_bind(CoreAppCombatRuntime *runtime,
                          const CoreAppCombatBinding *binding);
bool core_app_combat_open(CoreAppCombatRuntime *runtime, BreakConnectionKey connection);
void core_app_combat_close(CoreAppCombatRuntime *runtime, BreakConnectionKey connection);
bool core_app_combat_tick(CoreAppCombatRuntime *runtime, u64 tick);
void core_app_combat_unbind(CoreAppCombatRuntime *runtime, u64 level_generation);
```

create 复制 `CoreAppCombatTransport` 的借用指针和两个 Aspect 对象句柄，不取得其所有权；runtime 自己创建两项持久 Entity 映射，id 使用 `break_aspect_aoi_id(aspect_objects[i])`，world key 固定为 1。transport 在 `core_app_net_transport.c` 内用真实 manager/reactor/replication/`aspect_objects` 填充它，不增加通用测试后门。`core_app.h` 增加默认关闭的 combat 配置及 bind/unbind hook；bind 每次 owner tick 接收当前真实 binding，同代幂等，transport 在网络 drain 后执行 combat tick，unbind 在旧 level 销毁前调用。bind 创建或 rebaseline `BreakCombatSession`，完成代理、scene 和武器准备，中途失败完整回滚。认证/关闭路径分别调用 `core_app_combat_open/close()`；open 只接受当前已认证连接并绑定 user，第二个并发绑定返回 false。

tick 顺序为同步代理/记录历史 → `break_combat_session_pump()` → 由 emit 回调写 Aspect 并调用 `break_combat_session_publish_all()`。emit 先尝试 Aspect 写入再安排网络通知；Aspect 写失败必须计入错误，不回滚已发生伤害。unbind 只接受当前 level generation，清授权、队列、历史、代理和旧 level 的未发事件，但保留 Session/handler 到 transport 完全停止之后。

- [x] **Step 3: 验证生产关闭顺序与回归**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_combat test_core_app_net_transport \
  test_core_app_lifecycle_load_unload test_core_app_runtime
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_combat|test_core_app_net_transport|test_core_app_target_contract|test_core_app_lifecycle_load_unload|test_core_app_runtime)$'
```

Expected: 全部通过；所有既有默认/离线 trace 逐行不变。停止顺序为停止生产 → drain 网络 → unbind/destroy combat → 销毁 transport；关卡替换先 unbind 旧代，再绑定新代。

Commit:

```bash
git add engine/apps/core_app engine/tests/test_core_app_combat.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_target_contract.cmake engine/CMakeLists.txt \
  docs/design/core_app_integration.md
git commit -m "core_app: bind authoritative combat to actors and aspect state"
```

---

### Task 7: 真实 Snowflake 客户端战斗闭环

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_network.cmake`
- Modify: `engine/CMakeLists.txt:6482-6650`
- Modify: `engine/tests/test_core_app_ctest_config_contract.cmake`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/cross_engine/missing_capabilities.md`

**Interfaces:**
- Consumes: Task 4 的真实消息、Task 5 的认证 Session、Task 6 的生产 `core_app --combat`。
- Produces: `test_core_app_network_combat` 真实进程场景和客户端 `combat` 模式。

- [x] **Step 1: 先写进程级 RED**

CTest 注册：

```cmake
add_test(NAME test_core_app_network_combat
    COMMAND ${CMAKE_COMMAND}
        -DMODE=combat
        -DCORE_APP=$<TARGET_FILE:core_app>
        -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
        -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
        -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat
        -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
        -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
set_tests_properties(test_core_app_network_combat PROPERTIES
    LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
```

驱动在 `run_server` 的该模式分支中向真实 `core_app` 追加 `--aspect-replication --combat`，其余 TLS/AUTH-v2 参数沿用既有路径；不得省略 combat 前提。客户端 `combat` 模式执行：

1. 用既有 TLS/AUTH-v2 完成认证并读 session welcome。
2. 从既有 core snapshot 读取 level generation/frame，从 Aspect 读取 user/chaser 位置；发送 sequence 1、当前 level、当前 view tick、朝向 chaser 的 BRCF，不硬编码一个未核实的关卡坐标。
3. 重复同一报文一次，再发 sequence 2。
4. 等待 BRCE shot/damage 和 Aspect health=86（两次伤害 7+7）；要求 damage transaction 递增且重复请求没有第三个伤害。
5. 用 Task 6 的 32 发弹匣继续合法开火；第 15 次伤害后目标 health<=0，验证恰好一个 death 事件和 dead bit；死亡后的请求不再产生伤害。测试中途不得依赖未实现的自动装填。
6. 另开未授权连接尝试请求；它不能改变目标 health。测试结束回收两个连接和服务端。

- [x] **Step 2: 运行旧实现取得真实 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_combat$'
```

Expected: 新增客户端/驱动骨架初因缺 codec/场景支持失败；连到未接战斗的生产服务端后，必须因没有 BRCE 或 health 未变化而超时失败。不得用缺目标或旧二进制充当 RED。

- [x] **Step 3: 完成真实场景并做负向变异**

Run:

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_combat$'
```

Expected: PASS，报告至少包含 `accepted`、`duplicates`、`damage_events`、`death_events`、`health`、`dead`；精确断言 health 和事件数，不只找成功字样。

负向变异分别验证：删除重复检查、信任载荷自报身份、跳过死亡门控、跳过 Aspect 写回、把 drain 改成不应用，每种都必须让该场景或对应 focused 测试失败；恢复后重跑。

- [x] **Step 4: 更新当前事实并提交**

`Implementation_Status.md` 只追加本次实际命令、报告字段和结果。`missing_capabilities.md` 将即时命中的这一条改为“生产服务端 + 独立客户端 loopback 已交付”；保留 projectile、完整生产客户端、多人完整绑定、公网和其他平台缺口。

Commit:

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt \
  engine/tests/test_core_app_ctest_config_contract.cmake \
  docs/Implementation_Status.md docs/cross_engine/missing_capabilities.md
git commit -m "test(core_app): verify authoritative combat over Snowflake"
```

---

### Task 8: Fuzz、sanitizer、完整回归与远端交付

**Files:**
- Create: `engine/tests/fuzz_break_combat_wire.c`
- Modify: `engine/apps/core_app/core_app_combat.c`（终审命中修正）
- Modify: `engine/tests/test_core_app_combat.c`
- Modify: `engine/tests/test_core_app_net_client.c` 与 `data/core_app_combat_reload.scenario`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml` 的 fuzz 目标列表与既有 macOS Snowflake 战斗场景（不改依赖门）
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/design/cryengine_parity.md`

**Interfaces:**
- Consumes: 前七项全部产物。
- Produces: 可重复的 fuzz、sanitizer 和远端验收证据。

- [x] **Step 1: 先建立会拒绝旧解码器的 fuzz 不变量**

`fuzz_break_combat_wire.c` 对 BRCF/BRCE 做位翻转、截断、插入、删除、保留字段覆写、kind 极值和浮点非有限注入。每次 decode 后验证：

```c
if (result == BREAK_COMBAT_WIRE_OK) {
    u8 encoded[BREAK_COMBAT_EVENT_BYTES];
    ASSERT_EQ(break_combat_event_encode(&event, encoded, sizeof(encoded)),
              BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(memcmp(encoded, data, size), 0);
} else {
    BreakCombatEvent zero;
    memset(&zero, 0, sizeof(zero));
    ASSERT_EQ(memcmp(&event, &zero, sizeof(zero)), 0);
}
```

对 BRCF 使用同样的独立 canonical round-trip；输出长度不同则只能比较合法输入的精确原始字节，不允许把尾随字节归一化后仍接受。先以故意接受尾随字节的旧桩确认 fuzz 失败，再恢复正常解码器。

- [x] **Step 2: 普通、ASan+UBSan、TSan focused**

新建独立树，避免继承旧缓存：

```bash
CC=clang cmake -S engine -B build-combat-asan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-combat-asan --parallel 3 --target \
  test_break_kernel_combat test_break_combat_wire test_break_combat_session \
  test_core_app_combat test_physics test_break_net_registry core_app \
  test_core_app_net_client fuzz_break_combat_wire
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_combat|test_break_combat_wire|test_break_combat_session|test_core_app_combat|test_physics|test_break_net_registry|test_core_app_network_combat|fuzz_break_combat_wire_smoke)$'
```

Expected: 全部通过且无 sanitizer/leak 报告。TSan 树运行纯库、Session 和 transport 适用测试；若真实 `core_app` 进程仍触发仓库已记录的 Lua longjmp 环境问题，保留该场景为未通过/未验证，不写成 TSan 全绿，并用 CI 的受支持环境补齐。

- [x] **Step 2a: 终审发现的命中语义修正**

先为两个真实差异添加 RED：非单位方向的当前命中把 BVH 参数当成世界距离，回溯也忽略墙。方向在适配入口归一化；当前查询用 `nextafterf` 包含精确射程边界；回溯使用同 tick 的独立遮挡体历史，Actor id 不与 body 槽混用。墙新增、存在、park 移除均有真实物理回归。

真实生产回路随后发现旧 fixture 实际依赖穿墙，临时诊断又定位到地面接触噪声和载具遮挡。保留全部战斗断言，场景改为左移且 aim 使用真实 snapshot 加 0.25 高度偏移，诊断已删除。近平行轴对照另发现 BVH 的 `1e-8` 阈值与回溯精确零不同，统一后通过；Actor 错误在比较距离前返回。最新 `test_core_app_combat` 为 13/13，真实回路通过，ASan+UBSan 10/10、TSan 7/7 已在最后行为修正后重跑通过。细节见 `docs/design/items_weapons.md`。

- [x] **Step 3: 完整普通回归与工作树检查**

Run:

```bash
cmake --build build-baseline --parallel 3
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
git diff --check
git status --short --branch
```

Expected: 构建成功；完整 CTest 0 未解释失败；条件 skip 逐项记录；没有意外 Not Run；工作树没有构建产物或未计划文件。任何失败先在 `853afc22` 干净基线复现并分类，不能通过扩大排除表达式隐藏。

- [ ] **Step 4: 评审、提交和推送**

按 `superpowers:requesting-code-review` 做规格符合性与代码质量评审。所有 Critical/Important 先添加回归测试再修复，随后重跑 Step 2–3。

提交最后的 fuzz/文档变更：

```bash
git add engine/tests/fuzz_break_combat_wire.c engine/CMakeLists.txt \
  .github/workflows/ci.yml docs/Implementation_Status.md \
  docs/design/cryengine_parity.md
git commit -m "test(combat): fuzz wire decoders and record parity evidence"
```

确认本地分支只含本计划提交，再推送独立分支：

```bash
git log --oneline origin/master..HEAD
git diff --stat origin/master..HEAD
git push -u origin cryengine-behavior-parity
```

推送后立即查询并保存真实结果：

```bash
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
```

对 CI、Windows D3D12、Proton 和其他实际触发的工作流逐一检查 run/job 结论。Snowflake 私有凭证缺失时该 lane 仍记 UNAVAILABLE；真实 GPU、实体 Windows/macOS 和跨机验收未运行则保留 NOT RUN。远端失败必须定位并修复，不能把推送成功写成验收通过。

## 计划自审记录

- 参考契约、生命/死亡、死亡门控、即时命中、当前/回溯、严格协议、授权去重、生产绑定、真实回路和文档均有对应任务。
- 开火与伤害是两个独立事务；网络通知失败不会伪装成射击未发生。
- 伤害不来自客户端报文；跨 World 使用持久 id；旧 level/旧连接/旧 generation 均不能写入新状态。
- 现有 `authority_merge` RED 草稿不在本分支，本计划不依赖它。
- 首个切片不包含 projectile、多人完整生产客户端或全模块 parity；这些边界必须在最终文档中继续可见。
