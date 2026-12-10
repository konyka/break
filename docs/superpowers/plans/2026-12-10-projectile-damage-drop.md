# 弹丸距离伤害衰减 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为现有权威匀速点弹丸补齐 CryENGINE 首次碰撞的距离伤害衰减，同时保持旧即时命中、默认弹丸和 BRCF/BRCE 完全兼容。

**Architecture:** 衰减参数属于可信 `BreakKernelWeaponDesc`，弹丸槽内部快照发射原点、原始方向和参数。碰撞后先以独立局部计算得到有效伤害，再复用既有权威伤害、Session 事件和 Aspect 写回；core_app 只负责生产配置传递与真实物理验证。

**Tech Stack:** C11、现有 `break_kernel`/`BreakCombatSession`/core_app、固定 Snowflake pin、项目 test framework、CTest、Clang ASan+UBSan/LSan、适用 GCC TSan。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-projectile-damage-drop-design.md`；参考固定为 CryENGINE v3.1.2 Build 1742，本切片采用可移植 `sqrt_fast_tpl == sqrtf` 分支，证据仍是 source-derived。
- 工作区为外部管理的 `.worktrees/cryengine-projectile-remote` detached HEAD；保留原 `.worktrees/cryengine-behavior-parity`，不 reset/rebase 已推送提交，不强推、不合入 master。
- Snowflake 只使用 `/home/timeshift/opensource/snowflake` 的 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不修改或复制其源码，不改 BRCF/BRCE 字段、长度或 golden。
- 只实现首次碰撞衰减；不加入穿透、连续衰减、重力、阻力、水面、反弹、爆炸、弹丸复制/预测、player/AI 自动分流或 CLI。
- `damage_drop_per_meter > 0.0001f` 才启用；最小距离比较严格为 `>`；进入分支后 `floorf` 并钳到 5。原始方向不能替换成归一化方向或总速度方向。
- 新公共结构字段必须追加，旧六字段武器初始化得到零默认值；不承诺旧二进制 ABI，所有树内调用方重新编译。
- 每个生产行为先取得实际 RED；编译/链接 RED 之后，最小兼容桩仍须产生行为 RED。变异必须实际 RED 后精确恢复，不能修改断言来掩盖失败。
- 文档只写实际执行结果。完整 CryENGINE parity、衰减专用跨进程场景、动态参考差分、真实 GPU、跨机、实体平台和全进程 Lua/core_app TSan 保持未完成。

---

### Task 1: 可信武器衰减参数与定义校验

**Files:**
- Modify: `engine/src/kernel/break_kernel.h:53-60`
- Modify: `engine/src/kernel/break_kernel_weapons.c:52-73`
- Modify: `engine/tests/test_break_kernel_weapons.c:1-50,351-408`
- Modify: `engine/CMakeLists.txt:17-34`
- Modify: `engine/tests/test_public_api_cpp20.cpp`（仅当现有 include 链未覆盖新字段时）

**Interfaces:**
- Consumes: 现有 `break_kernel_weapon_define`、物品定义与 owner 检查。
- Produces: 以下两个追加字段；Task 2 从 `kernel->weapons[shot.fire.weapon_id]` 按值读取。

```c
typedef struct BreakKernelWeaponDesc {
    u32 weapon_id;
    u32 ammo_item_id;
    u32 damage;
    u32 magazine_capacity;
    u32 fire_interval_ticks;
    u32 reload_ticks;
    f32 damage_drop_per_meter;
    f32 damage_drop_min_distance;
} BreakKernelWeaponDesc;
```

- [x] **Step 1: 先写有效值、阈值和非法浮点 RED**

在 `test_break_kernel_weapons.c` 增加 `TEST(projectile_damage_drop_definition_validation)`。使用现有 `make_world`、`make_kernel`、`AMMO_ID`、`WEAPON_ID`，先定义 ammo，再以旧六字段初始化描述并追加两个字段：

```c
BreakKernelWeaponDesc desc = {WEAPON_ID, AMMO_ID, 7u, 2u, 2u, 3u};
desc.damage_drop_per_meter = -1.0f;
desc.damage_drop_min_distance = -4.0f;
ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_OK);
ASSERT_FLOAT_EQ(kernel->weapons[WEAPON_ID].damage_drop_per_meter, -1.0f, 0.0f);
ASSERT_FLOAT_EQ(kernel->weapons[WEAPON_ID].damage_drop_min_distance, -4.0f, 0.0f);
```

在同一测试中用 `weapon_id=2` 分别尝试 `NAN`、`INFINITY`、最小距离 `NAN`、`INFINITY` 和 `1e30f`；每次期望 INVALID 且 `kernel->weapons[2].weapon_id==0`。每次恢复 `desc.damage_drop_per_meter=-1.0f`、`desc.damage_drop_min_distance=-4.0f` 后再设置单个非法字段。测试结束使用现有 `destroy_kernel(kernel, world)`。

- [x] **Step 2: 取得编译 RED 与行为 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_kernel_weapons
./build-baseline/test_break_kernel_weapons
```

Expected: 缺字段先编译 RED。只追加字段但不校验后，负值合法用例 GREEN，NaN/Inf/平方溢出用例必须行为 RED。

- [x] **Step 3: 最小实现有限性和平方校验**

在 `break_kernel_weapons.c` 显式 include `<math.h>`。在复制描述前计算一次：

```c
f32 minimum_squared = desc->damage_drop_min_distance * desc->damage_drop_min_distance;
if (!isfinite(desc->damage_drop_per_meter) ||
    !isfinite(desc->damage_drop_min_distance) || !isfinite(minimum_squared)) {
    return BREAK_KERNEL_INVALID;
}
```

不改变既有 id/damage/capacity/reload 校验、owner、重复定义或物品存在性检查。只有全部旧检查和新检查成功后才执行 `kernel->weapons[desc->weapon_id] = *desc`。

在 `engine/CMakeLists.txt` 的 `_break_fp_exact_sources` 追加 `src/kernel/break_kernel_projectile.c` 和 `tests/test_break_kernel_projectile.c`，并更新该列表上方注释，使其同时说明弹丸阈值/长度计算，不仍只描述 physics/animation。

- [x] **Step 4: GREEN、旧矩阵与变异**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_kernel_weapons test_break_kernel_projectile test_public_api_cpp20
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_weapons|test_break_kernel_projectile|test_break_kernel_target_contract|test_public_api_cpp20)$'
```

临时删除 `isfinite(damage_drop_per_meter)`、删除最小距离平方检查，新增测试必须分别 RED；精确恢复后重跑。旧武器定义和 projectile 18 项不得改变。

- [x] **Step 5: 提交配置与校验**

```bash
git add engine/src/kernel/break_kernel.h engine/src/kernel/break_kernel_weapons.c \
  engine/tests/test_break_kernel_weapons.c engine/CMakeLists.txt \
  engine/tests/test_public_api_cpp20.cpp
git commit -m "feat(kernel): configure projectile damage drop"
```

---

### Task 2: 首次碰撞衰减、领域状态与 Session 一致性

**Files:**
- Modify: `engine/src/kernel/break_kernel_projectile.c:8-57,97-129,164-255`
- Modify: `engine/tests/test_break_kernel_projectile.c:72-169`
- Modify: `engine/tests/test_break_combat_session.c:165-246,819-878`

**Interfaces:**
- Consumes: Task 1 的 `BreakKernelWeaponDesc.damage_drop_per_meter` 和 `.damage_drop_min_distance`。
- Produces: 命中完成时 `BreakKernelCombatShot.fire.damage == BreakKernelDamage.damage` 的最终有效伤害；不改变公共函数签名或 wire 类型。

- [x] **Step 1: 扩展测试夹具但不改变旧默认**

把 projectile fixture 的现有初始化体迁入：

```c
static bool projectile_fixture_init_drop(ProjectileFixture *fixture, u32 capacity,
                                         u32 damage, f32 drop, f32 minimum);
```

其中武器描述使用 `{1u,1u,damage,32u,0u,1u}`，再追加 `weapon.damage_drop_per_meter=drop` 和 `weapon.damage_drop_min_distance=minimum`。旧 `projectile_fixture_init(fixture,capacity)` 只调用 `projectile_fixture_init_drop(fixture,capacity,7u,0.0f,0.0f)`。

Session 的 `Fixture` 增加 `f32 damage_drop_per_meter`、`f32 damage_drop_min_distance`。在 `fixture_init_with_reactor` 的武器定义前读取这两个 fixture 字段；新增包装：

```c
static bool fixture_init_projectile_with_drop(Fixture *fixture, u32 damage,
                                              f32 drop, f32 minimum);
```

该包装可用内部初始化函数的显式 drop/minimum 参数实现；若给内部函数加参数，必须更新所有调用方。旧 `fixture_init_projectile_with_damage` 和 `fixture_init_projectile` 继续传零，不改变原 24 项。

- [x] **Step 2: 写手算领域与 Session 行为 RED**

新增以下断言辅助函数；它先保存结果再销毁 fixture，避免 ASSERT 提前返回泄漏：

```c
static void assert_projectile_hit_damage(u32 damage, f32 drop, f32 minimum,
                                         Vec3 origin, Vec3 direction,
                                         Vec3 inherited, f32 speed, f32 dt,
                                         Vec3 hit_point, u32 expected_damage) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init_drop(&fixture, 1u, damage, drop, minimum)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.origin = origin;
    launch.direction = direction;
    launch.inherited_velocity = inherited;
    launch.speed = speed;
    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    BreakKernelError fired = break_kernel_projectile_fire(fixture.projectiles, &launch, &shot);
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.point = hit_point;
    fixture.provider.hit.distance = dt * speed;
    BreakKernelProjectileTickResult tick;
    memset(&tick, 0, sizeof(tick));
    BreakKernelError advanced = advance_fixture(&fixture, dt, 1u, 16666667u, &tick);
    i32 health = target_health(&fixture);
    u32 actual_damage = fixture.completions.last_shot.fire.damage;
    i32 previous_health = fixture.completions.last_shot.damage.previous_health;
    i32 result_health = fixture.completions.last_shot.damage.health;
    u32 completions = fixture.completions.count;
    BreakKernelProjectileCompletion kind = fixture.completions.last_kind;
    projectile_fixture_destroy(&fixture);
    ASSERT_EQ(fired, BREAK_KERNEL_OK);
    ASSERT_EQ(advanced, BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100 - (i32)expected_damage);
    ASSERT_EQ(actual_damage, expected_damage);
    ASSERT_EQ(previous_health, 100);
    ASSERT_EQ(result_health, 100 - (i32)expected_damage);
    ASSERT_EQ(completions, 1u);
    ASSERT_EQ(kind, BREAK_KERNEL_PROJECTILE_IMPACT);
}
```

默认调用使用 speed=10、dt=0.5；原始方向用例按表传 speed=20、dt=0.25。

覆盖以下精确用例，每个用例独立的 `TEST` 调用该辅助函数：

| 用例 | B/K/R，P0/D/inherited，H | 手算结果 |
|---|---|---|
| 阈值相等 | 20/0.5/4，零原点，D=(0,0,1)，零继承，H=(0,0,4) | 不进入衰减，damage=20，health=80 |
| 普通衰减 | 20/0.5/4，零原点，D=(0,0,1)，零继承，H=(0,0,10) | Pdrop.z=4，L=6，floor(3)=3，damage=17，health=83 |
| 原始方向与继承速度 | 20/2/2，P0=(1,2,3)，D=(0,0,2)，inherited=(4,0,0)，speed=20，dt=0.25，H=(2,2,8) | 实际段为(1,0,5)；Pdrop=(1,2,7)，L=sqrt(2)，floor(2.828...)=2，damage=18，health=82；归一化 D 会错误得到 14 |
| floor | 20/0.75/1，零原点，D=(0,0,1)，零继承，H=(0,0,4) | L=3，floor(2.25)=2，damage=18；四舍五入会错误得到 17 |
| 最小伤害 | 7/100/0，零原点，D=(0,0,1)，零继承，H=(0,0,5) | damage=5，health=95 |
| 小基础伤害 | B=1/K=1/R=4，分别 H.z=4 与 H.z=5 | 阈值内 damage=1/health=99；阈值外 damage=5/health=95 |

辅助函数默认 speed=10、dt=0.5；原始方向用例按表覆盖 speed/dt。hit.target 使用真实 fixture.target，hit.point 按表设置，不能依赖生产衰减函数计算期望。

另加禁用/错误测试：

- K=`0.0001f`、-1、0 时，即使 H.z=100 仍 damage=7、health=93。
- 启用衰减后，H.point 任一分量为 NAN 或 INFINITY：advance 返回 OK，`tick.errors=1`、`first_error=INVALID`、active=1、health=100、没有完成通知。
- 启用衰减后，普通 miss 仍推进且不扣血，blocked 仍只产生 BLOCKED；不伪造 IMPACT/DAMAGE。

Session 新增 `TEST(projectile_damage_drop_reaches_delayed_event)`：damage=20、drop=0.5、minimum=1，既有 `target_raycast` 的 H=(0,0,5)，所以 L=4、floor(2)=2、effective damage=18。合法 BRCF 经 `pump_at` 后只有 SHOT 且 health=100；`advance(0.5,tick=2,33333334)` 后 health=82，DAMAGE 的 health=82、event id 晚于 SHOT，再次 advance 不重复事件。既有 lethal projectile 继续证明唯一 DEATH。

- [x] **Step 3: 运行最小桩上的真实 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_kernel_projectile test_break_combat_session
./build-baseline/test_break_kernel_projectile
./build-baseline/test_break_combat_session
```

Expected: 新断言在旧“始终使用基础伤害”实现上 RED；普通衰减必须显示 health=80 而不是 83，原始方向用例和 Session health=82 也必须 RED。若测试因夹具错误失败，先修夹具并重新取得产品行为 RED。

- [x] **Step 4: 实现内部快照与原子有效伤害计算**

`ProjectileSlot` 增加：

```c
Vec3 initial_position;
Vec3 initial_direction;
f32 damage_drop_per_meter;
f32 damage_drop_min_distance_squared;
```

fire 成功后将 `launch->origin`、原始 `launch->direction` 和武器描述的两个字段写入槽；最小距离保存为平方。不得增加客户端输入。

新增只写局部输出的静态辅助：

```c
static BreakKernelError projectile_effective_damage(
    const ProjectileSlot *slot, Vec3 hit_point, u32 *out_damage);
```

实现顺序必须为：

```c
u32 base = slot->view.damage;
*out_damage = base;
if (!(slot->damage_drop_per_meter > 0.0001f)) return BREAK_KERNEL_OK;
Vec3 offset = vec3(hit_point.e[0] - slot->initial_position.e[0],
                   hit_point.e[1] - slot->initial_position.e[1],
                   hit_point.e[2] - slot->initial_position.e[2]);
f32 distance_squared = offset.e[0] * offset.e[0] +
                       offset.e[1] * offset.e[1] + offset.e[2] * offset.e[2];
if (!projectile_vector_finite(offset) || !isfinite(distance_squared)) {
    return BREAK_KERNEL_INVALID;
}
if (!(distance_squared > slot->damage_drop_min_distance_squared)) {
    return BREAK_KERNEL_OK;
}
```

随后用 `sqrtf(minimum_squared)`、原始方向的乘加、另一段显式长度平方与 `sqrtf` 得到 L；所有中间值和 `floorf(K*L)` 必须有限。若 floor 值大于等于 base，直接输出 5，避免超范围整数转换；否则 base≤10000 保证转换安全，执行 `u32 drop=(u32)floor_value`、`u32 adjusted=base-drop`，再按 `adjusted<5 ? 5 : adjusted` 输出。不能先写公共 shot 或槽再校验。

在 Actor 分支中先得到局部 `effective_damage`，把它同时写入 `shot.fire.damage` 和 `BreakKernelDamage.damage`。辅助返回非 OK 时走既有逐槽错误路径，保留位置与槽，不调用 `break_kernel_combat_apply_damage`、不清槽、不发通知。miss/blocked 分支不调用该辅助。

- [x] **Step 5: GREEN、兼容与六类变异**

Run:

```bash
./build-baseline/test_break_kernel_projectile
./build-baseline/test_break_combat_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_combat|test_break_kernel_weapons|test_break_combat_session|test_break_combat_wire|test_public_api_cpp20)$'
```

分别临时实施：严格 `>` 改 `>=`；删除 Pdrop 平移；使用归一化方向；`floorf` 改 `roundf`；删除最小值钳制；shot.fire 改回基础伤害而事务仍用有效伤害。每项必须 RED，精确恢复后重跑。另删除 `fire.damage` 与事务使用同一局部值中的一处，必须被对应断言捕获。

- [x] **Step 6: 提交领域与 Session**

```bash
git add engine/src/kernel/break_kernel_projectile.c \
  engine/tests/test_break_kernel_projectile.c \
  engine/tests/test_break_combat_session.c
git commit -m "feat(kernel): apply projectile distance damage drop"
```

---

### Task 3: core_app 生产配置与真实物理衰减

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.h:23-29`
- Modify: `engine/apps/core_app/core_app_combat.c:430-455,514-526,567-580`
- Modify: `engine/apps/core_app/core_app_net_transport.h:37-60`
- Modify: `engine/apps/core_app/core_app_net_transport.c:420-435,3960-3967,4528-4565`
- Test: `engine/tests/test_core_app_combat.c:322-383,644-720`
- Test: `engine/tests/test_core_app_net_transport.c:494-525`
- Modify: `engine/tests/test_core_app_target_contract.cmake`（只在现有源/头清单要求同步时）

**Interfaces:**
- Consumes: Task 1–2 的武器字段与最终命中 shot。
- Produces: `CoreAppCombatTransport` 和 `CoreAppNetTransportConfig` 中同名 `f32 projectile_damage_drop_per_meter`、`f32 projectile_damage_drop_min_distance`；默认零，非 projectile 模式下非零拒绝。

- [x] **Step 1: 写配置前提、非法输入和真实钳制 RED**

在 runtime fixture 中新增 `runtime_fixture_init_projectile_drop(fixture,drop,minimum)`。把 `runtime_fixture_init_mode` 改为内部接收两个浮点的实现，在 `core_app_combat_create` 前设置 transport 字段；旧 runtime/projectile 包装继续传零。

新增配置测试：已初始化 fixture 后，分别用“projectile=false 而 drop=1”、“projectile=true 而 drop=NAN”、“minimum=INFINITY”调用 `core_app_combat_create`，均必须返回 NULL；已有 runtime 的销毁仍走原 fixture，不能把失败创建指针交给 destroy。

新增真实场景测试：projectile=true、drop=1000、minimum=0，使用与 `runtime_projectile_delays_hit_and_preserves_pending_state` 相同的真实 binding/open/deliver。tick 1/2 health=100，tick 3 health=95，ammo=31、impacts=1、errors=0，tick 4 仍 95 且 impacts=1。不得替换 raycast provider 或关闭真实 capsule/墙。

net transport 新增 `TEST(combat_projectile_damage_drop_configuration)`：使用现有 `combat_projectile_configuration_requires_combat` 的 config 初始化。非 projectile 而 drop=1 拒绝；projectile=true 但缺 combat/aspect 继续拒绝；补全后 NaN/Inf/平方溢出拒绝；drop=1、minimum=-4 合法创建并释放。旧默认配置用例不修改。

- [x] **Step 2: 构建并确认 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_combat test_core_app_net_transport core_app
./build-baseline/test_core_app_combat
./build-baseline/test_core_app_net_transport
```

Expected: 缺字段先编译 RED；只加字段但不校验/不传武器时，非法配置仍创建成功或真实 tick 3 仍为旧 health=93，形成行为 RED。

- [x] **Step 3: 实现两层校验、复制和武器接线**

在两个生产文件中分别使用显式有限性检查，并在任一文件缺少数学声明时显式 include `<math.h>`：

```c
f32 minimum_squared = minimum * minimum;
bool valid = isfinite(drop) && isfinite(minimum) && isfinite(minimum_squared);
```

`core_app_combat_create` 和 `core_app_net_transport_create` 在任何状态提交前拒绝非法值；非 projectile 时 drop 或 minimum 任一非零也拒绝。net transport 将两个字段存入自身值字段，并在构造 `CoreAppCombatTransport` 时传入。`CoreAppCombatRuntime` 已按值保存整个 transport，不另造第二份配置。

把 runtime 的 weapon prepare 改为接收已保存的 transport，并在现有六字段初始化后追加：

```c
weapon.damage_drop_per_meter = transport->projectile_damage_drop_per_meter;
weapon.damage_drop_min_distance = transport->projectile_damage_drop_min_distance;
```

weapon define 失败继续走现有 preparation 回滚。没有 projectile 时字段必为零，旧 hits an 不变。更新所有位置初始化器和必要注释，不能只改结构导致字段错位。

- [x] **Step 4: GREEN、旧真实回路与变异**

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_combat|test_core_app_net_transport|test_core_app_runtime|test_core_app_target_contract|test_core_app_network_combat|test_core_app_network_combat_projectile|test_break_kernel_projectile|test_break_combat_session)$'
```

临时把 weapon 的两个字段恢复为零、省略非 projectile 非零拒绝、net transport 不传字段，必须分别 RED；恢复后重跑。旧 hits an health=93、默认 projectile health=93、真实 loopback 的原 accepted/damage/death/delayed_hits/protocol_errors 断言不得放宽。

- [x] **Step 5: 提交生产接线**

```bash
git add engine/apps/core_app/core_app_combat.h \
  engine/apps/core_app/core_app_combat.c \
  engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_combat.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_target_contract.cmake
git commit -m "feat(core_app): configure projectile damage drop"
```

若 target contract 无需修改，提交前从 index 排除它，不创建空变更。

---

### Task 4: 契约文档、独立评审、完整验证与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-projectile-damage-drop-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-projectile-damage-drop.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1–3 的已提交代码与真实 RED/GREEN/变异输出。
- Produces: `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` 的可审计有限收据，不产生全引擎 parity 声明。

- [x] **Step 1: 同步当前事实与证据边界**

parity 行引用 `Single.cpp:1499-1503`、`Projectile.cpp:405-488,582-590,625-653`、`Projectile.h:31`、`Bullet.cpp:35-81`、`Cry_Math.h:370-375,399-403,425,462,477`。记录 source-derived、实际 domain/Session/physics 数字；明确衰减专用 loopback、CLI、MSVC fast-sqrt 和动态参考差分 NOT RUN。

`missing_capabilities.md` 只收窄“距离衰减未交付”，保留所有其它缺口。设计状态从“尚未实施”改为实际完成阶段；计划复选框只在对应步骤执行后勾选。

- [x] **Step 2: 独立评审并先 RED 修复阻断问题**

调用 `superpowers:requesting-code-review`，提供规格、计划与 `d4e98b87330e81770e32f311c23f4e1e8df0a224..HEAD` 的实际差异。至少检查：严格阈值、原始方向、floor、最小值、小基础伤害、有限性、整数转换、伤害/通知一致性、默认兼容、结构字段错位、非 projectile 配置、换代和失败原子性。

Critical/Important 必须先增加能捕获原缺陷的 RED，再修复并由主实现运行测试。评审未运行动态参考引擎时不得声称动态 parity。

- [x] **Step 3: focused、fuzz、no-tests 与 sanitizer**

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_weapons|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat|test_core_app_network_combat_projectile|test_public_api_cpp20)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  test_break_kernel_projectile test_break_kernel_weapons test_break_kernel_combat \
  test_break_combat_session test_core_app_combat test_core_app_net_transport \
  test_public_api_cpp20 core_app test_core_app_net_client
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_weapons|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat|test_core_app_network_combat_projectile|test_public_api_cpp20)$'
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

若目标因源码变化过期，先按原配置构建对应 target；不能用过滤排除失败。记录实际数量和 sanitizer 诊断。库级 TSan 不外推为真实 core_app/Lua 进程 TSan。

- [x] **Step 4: 显式构建 fuzzer 并完整普通回归**

Run:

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

本切片不注册新 CTest，若基线没有其它变化总数仍为 649；以 `ctest -N` 和真实汇总为准。逐项记录四个既有条件 skip，不把它们计入 PASS。任何失败先定位，不能用过滤表达式隐藏。

- [x] **Step 5: 提交实际验证记录**

```bash
git add docs/superpowers/specs/2026-12-10-projectile-damage-drop-design.md \
  docs/superpowers/plans/2026-12-10-projectile-damage-drop.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(combat): record projectile damage drop verification"
```

- [x] **Step 6: 对验证提交重跑最终 HEAD 合同**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；不使用父提交结果。

- [x] **Step 7: fast-forward 推送并核对真实远端**

先 `git ls-remote origin refs/heads/cryengine-behavior-parity`，确认远端仍等于本次本地祖先；不覆盖新远端提交。再执行：

```bash
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

- [x] **Step 8: 写入实际远端状态并验证最终文档 HEAD**

只在真实推送后记录 SHA、run/job/PR。空 Actions 不是 CI 通过；主 CI 的分支触发条件未满足就是 NOT RUN。提交最终状态文档后，再运行 Step 6 的同一三项合同，fast-forward 推送并重新核对完整 SHA。文档提交不能自引用自身 SHA，最终 SHA 由 `ls-remote` 与交付回复记录。

保留两个 worktree，不合入 master；长期 CryENGINE parity 继续 active。

实际交付记录：最终 reviewer 确认两项发现均 ADDRESSED，复审无新增 Critical/Important 或 deferred/parked。修复提交 `9e87b5f0744bd8385bfa058e62ff1e4f87f73ecc` 已从已核对的远端祖先 `d4e98b87330e81770e32f311c23f4e1e8df0a224` fast-forward 推送，首次 `ls-remote` 核对为同一完整 SHA。首轮 `gh run list` 为空、PR 查询为 `[]`，所以 CI **NOT RUN**、无 PR。Step 8 的勾选以本状态文档自身三项 HEAD 合同通过并随后 fast-forward 推送为事务条件；最终 SHA 不自引用，由最终 `ls-remote` 与交付回复给出。

## 计划自审记录

- 规格 §1–3 的现状、参考、配置归属与方案由 Global Constraints 和 Task 1 落实；不重复实现既有弹丸/战斗，不复制 Snowflake。
- 规格 §4 的快照、严格阈值、原始方向、floor、最小伤害、有限性和失败原子性由 Task 2 的手算用例、实现和六类变异覆盖。
- 规格 §5 的 Session/Aspect 一致性与生产配置由 Task 2–3 覆盖；没有新增 wire 字段或客户端控制面。
- 规格 §6 的 RED/GREEN、变异、真实物理、旧回路、独立评审、sanitizer、完整回归、最终 HEAD 和远端核对由 Task 1–4 覆盖。
- 类型一致：武器和两层 transport 使用两个 f32；槽保存最小距离的 f32 平方；有效伤害保持 u32，只有 floor 值小于 base≤10000 时才转换，避免未定义整数转换。
- 测试数量以实际二进制与 CTest 输出为准，不用预写数字替代执行；本切片不新增 CTest 注册。
