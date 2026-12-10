# 权威匀速点弹丸 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在既有权威即时命中战斗之外，交付可经真实 Snowflake 回路验收的匀速点弹丸发射、后续运动、扫掠命中和生命/死亡事务。

**Architecture:** `break_kernel_projectile` 只拥有固定弹丸槽和领域行为，provider 在每次 advance 传入，避免旧场景指针。`BreakCombatSession` 保留原认证/去重/事件机制，显式 projectile 配置才切换发射模式；core_app 每 owner tick 先 advance 旧弹丸，再 pump 新请求。

**Tech Stack:** C11、既有 `break_kernel`、PhysicsWorld、Snowflake 固定 pin、CTest、项目 test framework、Clang ASan+UBSan/LSan、适用 GCC TSan。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-combat-uniform-projectile-design.md`；参考固定为 CryENGINE v3.1.2 Build 1742，当前证据是 source-derived，不是动态 differential。
- 原工作区固定为 `.worktrees/cryengine-behavior-parity`，分支 `cryengine-behavior-parity`；远端新增 `00827d53` 后，在 `.worktrees/cryengine-projectile-remote` 的 detached HEAD 保留该远端提交并重新应用本切片，实际推送使用 `HEAD:refs/heads/cryengine-behavior-parity`。不直接推 master、不自动合并、不强推。
- Snowflake 只使用 `/home/timeshift/opensource/snowflake` 的 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不修改或复制其源码。
- 旧 `break_kernel_combat_fire`、BRCF/BRCE v1、默认 hits an、武器装填与伤害事务不改变。客户端不能提供 damage、speed、speed_scale、lifetime 或 inherited velocity。
- 弹丸采用匀速点、首次碰撞销毁、帧开始到期静默销毁；不做重力、阻力、穿透、水面、反弹、爆炸、弹丸实体复制或客户端弹道预测。
- 每个生产行为先取得实际 RED。缺 API 的编译/链接 RED 只证明能力不存在；桩之后必须另取行为 RED。
- 不改变断言或提高超时来掩盖失败；所有变异实际 RED 后精确恢复并重跑。
- 所有文档只记录实际执行结果。完整 CryENGINE parity、真实 GPU、实体平台、跨机及全进程 Lua/core_app TSan 保持未完成。

---

### Task 1: 固定弹丸域、可信初速度与原子发射

**Files:**
- Create: `engine/src/kernel/break_kernel_projectile.h`
- Create: `engine/src/kernel/break_kernel_projectile.c`
- Create: `engine/tests/test_break_kernel_projectile.c`
- Modify: `engine/CMakeLists.txt:880-891,5770-5783`
- Modify: `engine/tests/test_break_kernel_target_contract.cmake:27-41`
- Modify: `engine/tests/test_public_api_cpp20.cpp:23`

**Interfaces:**
- Consumes: `break_kernel_weapon_fire`、`break_kernel_is_owner`、`BreakKernelCombatShot`。
- Produces: Task 2–4 使用的下列稳定类型和入口；`projectile_id == shot.fire.sequence`。

测试 fixture 的字段也固定如下，Task 2 不再另造同名类型：

```c
typedef enum { FAKE_HIT, FAKE_MISS, FAKE_FAIL } FakeHitMode;
typedef struct {
    FakeHitMode mode;
    Entity target;
    u32 calls;
    u64 last_view_tick;
    Vec3 last_origin;
    Vec3 last_direction;
    f32 last_distance;
    BreakKernelCombatHit hit;
} ProjectileProvider;
typedef struct {
    u32 count;
    u64 last_id;
    BreakKernelProjectileCompletion last_kind;
    BreakKernelCombatShot last_shot;
} ProjectileCompletions;
typedef struct {
    World *world;
    BreakKernel *kernel;
    Entity shooter;
    Entity target;
    BreakKernelProjectileSystem *projectiles;
    ProjectileProvider provider;
    BreakKernelCombatHitProvider provider_interface;
    ProjectileCompletions completions;
} ProjectileFixture;
```

```c
#define BREAK_KERNEL_PROJECTILE_MAX_CAPACITY 4096u

typedef struct BreakKernelProjectileSystem BreakKernelProjectileSystem;
typedef struct {
    BreakKernel *kernel;
    u32 capacity;
} BreakKernelProjectileConfig;
typedef struct {
    Entity shooter;
    Vec3 origin;
    Vec3 direction;
    Vec3 inherited_velocity;
    f32 speed;
    f32 speed_scale;
    f32 lifetime;
    u64 frame_start_ns;
} BreakKernelProjectileLaunch;
typedef struct {
    u64 projectile_id;
    Entity shooter;
    Vec3 position;
    Vec3 velocity;
    u32 weapon_id;
    u32 damage;
    u64 deadline_ns;
} BreakKernelProjectileView;
typedef enum {
    BREAK_KERNEL_PROJECTILE_IMPACT = 1,
    BREAK_KERNEL_PROJECTILE_BLOCKED,
    BREAK_KERNEL_PROJECTILE_EXPIRED
} BreakKernelProjectileCompletion;
typedef void (*BreakKernelProjectileCompletionFn)(
    void *user, u64 projectile_id, BreakKernelProjectileCompletion completion,
    const BreakKernelCombatShot *shot);
typedef struct {
    u32 advanced;
    u32 impacts;
    u32 blocked;
    u32 expired;
    u32 errors;
    BreakKernelError first_error;
} BreakKernelProjectileTickResult;

BreakKernelError break_kernel_projectile_create(
    const BreakKernelProjectileConfig *config, BreakKernelProjectileSystem **out);
void break_kernel_projectile_destroy(BreakKernelProjectileSystem *system);
BreakKernelError break_kernel_projectile_clear(BreakKernelProjectileSystem *system);
BreakKernelError break_kernel_projectile_fire(
    BreakKernelProjectileSystem *system, const BreakKernelProjectileLaunch *launch,
    BreakKernelCombatShot *out);
BreakKernelError break_kernel_projectile_get(
    const BreakKernelProjectileSystem *system, u64 projectile_id,
    BreakKernelProjectileView *out);
BreakKernelError break_kernel_projectile_active_count(
    const BreakKernelProjectileSystem *system, u32 *out);
u32 break_kernel_projectile_capacity(const BreakKernelProjectileSystem *system);
BreakKernel *break_kernel_projectile_kernel(const BreakKernelProjectileSystem *system);
```

- [x] **Step 1: 添加公共 API、目标与发射失败测试**

新测试沿用 `test_break_kernel_combat.c` 的 World/Actor/武器 fixture，复制所需小助手而不把测试专用入口加入生产库。注册 `kernel_test` 项 `projectile`，在 target contract 的源列表加入 `src/kernel/break_kernel_projectile.c`，C++20 公共头测试 include 新头。

首先加入两个真实行为测试，断言初速度、位置、deadline 和不立即命中：

```c
TEST(launch_uses_reference_velocity_without_immediate_damage) {
    ProjectileFixture fixture;
    ASSERT_TRUE(projectile_fixture_init(&fixture, 1u));
    BreakKernelProjectileLaunch launch = {
        fixture.shooter, vec3(1, 2, 3), vec3(0, 0, 2), vec3(4, 0, 0),
        10.0f, 2.0f, 0.25f, 1000000u
    };
    BreakKernelCombatShot shot;
    memset(&shot, 0xa5, sizeof(shot));
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    ASSERT_EQ(shot.fire.damage, 7u);
    ASSERT_EQ(shot.fire.sequence, 1u);
    ASSERT_FALSE(shot.has_hit);
    ASSERT_EQ(fixture.provider.calls, 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 3.0f, 0.0f);
    ASSERT_FLOAT_EQ(view.velocity.e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(view.velocity.e[2], 20.0f, 1e-6f);
    ASSERT_EQ(view.deadline_ns, 251000000u);
    projectile_fixture_destroy(&fixture);
}

TEST(capacity_and_invalid_launch_leave_weapon_and_output_unchanged) {
    ProjectileFixture fixture;
    ASSERT_TRUE(projectile_fixture_init(&fixture, 1u));
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    memset(&shot, 0xa5, sizeof(shot));
    BreakKernelCombatShot before = shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    before = shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OVERLOAD);
    ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    launch.direction = vec3(0, 0, 0);
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
    projectile_fixture_destroy(&fixture);
}
```

`projectile_fixture_init` 必须创建真实武器、32 发弹匣、假 raycast provider 及独立域对象；destroy 先销毁 projectile，再销毁 kernel/World。测试共同辅助函数使用以下实际定义：

```c
static BreakKernelProjectileLaunch valid_launch(ProjectileFixture *fixture) {
    BreakKernelProjectileLaunch launch = {
        fixture->shooter, vec3(0, 0, 0), vec3(0, 0, 1), vec3(0, 0, 0),
        10.0f, 1.0f, 1.0f, 0u
    };
    return launch;
}

static i32 target_health(const ProjectileFixture *fixture) {
    i32 health = -1;
    return break_kernel_combat_health(fixture->kernel, fixture->target, &health) ==
           BREAK_KERNEL_OK ? health : -1;
}

static u32 shooter_ammo(const ProjectileFixture *fixture) {
    u32 ammo = 0u;
    return break_kernel_weapon_ammo(fixture->kernel, fixture->shooter, &ammo) ==
           BREAK_KERNEL_OK ? ammo : 0u;
}
```

每个测试在初始化失败时先 `projectile_fixture_destroy` 再断言失败，不能因 ASSERT 提前返回泄漏已分配 fixture。

- [x] **Step 2: 构建并确认真实 RED**

Run:

```bash
cmake -S engine -B build-baseline -DENGINE_BUILD_TESTS=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-baseline --parallel 3 --target test_break_kernel_projectile
```

Expected: 缺头/缺符号 RED；随后加声明、target 和不提交状态的最小桩，测试必须在有效 fire 的 OK/位置/速度断言处 RED，而不是只因链接失败永远失败。

- [x] **Step 3: 实现创建、校验与最小原子发射**

创建只在 `capacity=1..4096`、kernel/out 有效且 owner 正确时成功，先分配再写 out。fire 先找空槽并验证全部输入，归一化 direction，计算：

```c
velocity = vec3(
    direction.e[0] * launch->speed * launch->speed_scale + launch->inherited_velocity.e[0],
    direction.e[1] * launch->speed * launch->speed_scale + launch->inherited_velocity.e[1],
    direction.e[2] * launch->speed * launch->speed_scale + launch->inherited_velocity.e[2]);
```

所有中间值必须有限且合成速度非零。以 `f64` 计算 lifetime 毫秒转换的边界，再显式执行与参考一致的向零截断；毫秒为 0、超过 `UINT64_MAX/1000000` 或 `frame_start_ns + lifetime_ns` 溢出均 INVALID。调用旧 `break_kernel_weapon_fire` 到局部 shot，成功后才把 position、velocity、weapon/damage、deadline 和 active 写入槽；`shot.fire.sequence` 就是 id。失败不写 out 或槽。清空用完整槽置零；查询与计数同样检查 NULL/owner。

- [x] **Step 4: GREEN、完整非法矩阵与变异**

  实际记录：最小桩下 7 项均 RED。实现初期容量用例的快照早于合法发射，产生 6/7 的测试夹具错误；已把快照移到合法发射之后，保留输出/弹药/序号不变断言。三个变异分别为 5/7、6/7、6/7；恢复后 7/7，focused CTest 5/5。

Run:

```bash
./build-baseline/test_break_kernel_projectile
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_combat|test_break_kernel_weapons|test_break_kernel_target_contract|test_public_api_cpp20)$'
```

补充表驱动断言覆盖 NULL、capacity 0/4097、零/非有限方向、非法 speed/scale/lifetime、零合成速度、非有限继承速度、deadline 溢出、非 owner、stale shooter、未装备与重复调用。每种失败都比较完整 shot、弹匣、`fire_sequence` 和 active_count。临时删除继承速度、删除归一化或满容量仍调用武器，相关测试必须 RED；恢复后重跑。

Expected: 全部实际 PASS，源码 contract 与公共 C++20 同时通过。

- [x] **Step 5: 提交域发射切片**

```bash
git add engine/src/kernel/break_kernel_projectile.h \
  engine/src/kernel/break_kernel_projectile.c \
  engine/tests/test_break_kernel_projectile.c engine/CMakeLists.txt \
  engine/tests/test_break_kernel_target_contract.cmake \
  engine/tests/test_public_api_cpp20.cpp \
  docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md
git commit -m "feat(kernel): add atomic uniform projectile launch"
```

---

### Task 2: 后续扫掠、首次碰撞、寿命与重入边界

**Files:**
- Modify: `engine/src/kernel/break_kernel_projectile.h`
- Modify: `engine/src/kernel/break_kernel_projectile.c`
- Modify: `engine/src/kernel/break_kernel_combat.h`
- Modify: `engine/apps/core_app/core_app_combat.c`
- Modify: `engine/tests/test_break_kernel_projectile.c`
- Modify: `engine/tests/test_core_app_combat.c`

**Interfaces:**
- Consumes: Task 1 的 fire/get/clear、现有 `BreakKernelCombatHitProvider` 和 `break_kernel_combat_apply_damage`。
- Produces: Session Task 3 的推进入口及完成通知。

```c
BreakKernelError break_kernel_projectile_advance(
    BreakKernelProjectileSystem *system, f32 dt, u64 current_tick,
    u64 frame_start_ns, const BreakKernelCombatHitProvider *provider,
    BreakKernelProjectileCompletionFn completion, void *completion_user,
    BreakKernelProjectileTickResult *out);
```

- [x] **Step 1: 写延迟运动、真实手算扫掠与寿命 RED**

新增至少以下独立测试，期望不依赖生产代码反推：

```c
TEST(advance_moves_and_sweeps_the_whole_segment) {
    ProjectileFixture fixture;
    ASSERT_TRUE(projectile_fixture_init(&fixture, 2u));
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.speed = 10.0f;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    fixture.provider.mode = FAKE_MISS;
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 0.5f, 1u, 16666667u,
                  &fixture.provider_interface, record_completion, &fixture.completions, &tick),
              BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(fixture.provider.calls, 1u);
    ASSERT_FLOAT_EQ(fixture.provider.last_origin.e[2], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(fixture.provider.last_direction.e[2], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 5.0f, 1e-6f);
    ASSERT_EQ(fixture.provider.last_view_tick, 1u);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 5.0f, 1e-6f);
    ASSERT_EQ(target_health(&fixture), 100);
    projectile_fixture_destroy(&fixture);
}

TEST(actor_impact_damages_once_and_releases_the_slot) {
    ProjectileFixture fixture;
    ASSERT_TRUE(projectile_fixture_init(&fixture, 1u));
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.distance = 2.5f;
    fixture.provider.hit.point = vec3(0, 0, 2.5f);
    fixture.provider.hit.target = fixture.target;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 0.5f, 1u, 16666667u,
                  &fixture.provider_interface, record_completion, &fixture.completions, &tick),
              BREAK_KERNEL_OK);
    ASSERT_EQ(tick.impacts, 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_id, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_IMPACT);
    ASSERT_EQ(fixture.completions.last_shot.damage.health, 93);
    ASSERT_EQ(fixture.completions.last_shot.damage.previous_health, 100);
    BreakKernelProjectileView view;
    memset(&view, 0xa5, sizeof(view));
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_STALE);
    ASSERT_EQ(view.projectile_id, 0xa5a5a5a5a5a5a5a5ULL);
    projectile_fixture_destroy(&fixture);
}
```

完成记录与假 provider 使用以下逻辑，复制 shot 而不是保存临时指针：

```c
static void record_completion(void *user, u64 id,
                              BreakKernelProjectileCompletion completion,
                              const BreakKernelCombatShot *shot) {
    ProjectileCompletions *out = (ProjectileCompletions *)user;
    out->count++;
    out->last_id = id;
    out->last_kind = completion;
    if (shot) out->last_shot = *shot;
}

static BreakKernelError projectile_raycast(
    void *user, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick, BreakKernelCombatHit *out_hit) {
    ProjectileProvider *provider = (ProjectileProvider *)user;
    (void)shooter;
    provider->calls++;
    provider->last_origin = origin;
    provider->last_direction = direction;
    provider->last_distance = max_distance;
    provider->last_view_tick = view_tick;
    if (provider->mode == FAKE_FAIL) return BREAK_KERNEL_FAILED;
    memset(out_hit, 0, sizeof(*out_hit));
    if (provider->mode == FAKE_HIT) *out_hit = provider->hit;
    return BREAK_KERNEL_OK;
}
```

初始化时 `provider_interface.user=&fixture.provider`、`provider_interface.raycast=projectile_raycast`。假 provider 必须记录整段 origin/direction/distance/tick；额外测试让目标只在 segment 中间，证明仅终点查询不足以通过。

- [x] **Step 2: 运行桩上的行为 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_kernel_projectile
./build-baseline/test_break_kernel_projectile
```

Expected: 缺 advance 先编译 RED；最小桩后不运动/不扣血/没有 completion 的断言 RED。

- [x] **Step 3: 实现逐槽扫掠和完成通知**

推进入口先检查 system/provider/out、owner、`dt>0 && isfinite(dt)`、`current_tick!=0`、非 busy。用局部 `BreakKernelProjectileTickResult` 初始化 `first_error=BREAK_KERNEL_OK`，最后一次性写 out。busy 同时阻止 advance/fire/clear 重入；get/count 不写状态。

每槽算法必须包含：

```c
if (frame_start_ns >= slot->deadline_ns) {
    memset(slot, 0, sizeof(*slot));
    result.expired++;
    notify(BREAK_KERNEL_PROJECTILE_EXPIRED, NULL);
    continue;
}
Vec3 delta = vec3(slot->velocity.e[0] * dt,
                  slot->velocity.e[1] * dt,
                  slot->velocity.e[2] * dt);
Vec3 candidate = vec3(slot->position.e[0] + delta.e[0],
                      slot->position.e[1] + delta.e[1],
                      slot->position.e[2] + delta.e[2]);
```

所有中间值有限才可查询。对 delta 长度、归一化方向、当前 tick 调 provider。miss 提交 candidate；无有效 target 的首次碰撞清槽并通知 BLOCKED；有效 target 通过局部 `BreakKernelCombatShot` 执行伤害，成功后清槽并通知 IMPACT。provider/damage 错误保留 position 和槽，增加 errors、设置 first_error，不产生完成通知。全局参数失败不改任何槽；逐槽错误不撤销其他已提交槽，out 明确报告。completion 回调在槽已退出后调用；重入 advance 返回 REJECTED，不重复积分。

- [x] **Step 4: 补齐错误、寿命与变异 GREEN**

  实际记录：advance 桩下旧 7 项通过、新 11 项 RED。实现中为区分 miss/墙体，先以场景测试取得缺 `blocked` 的 RED，再补领域标志；history 子例最初误把墙前命中当 miss，改为远离目标，未放宽遮挡断言。六个变异分别为 17/18、17/18、15/18、15/18、17/18、15/18。恢复后 projectile 18/18、scene 14/14、kernel 标签 13/13、含旧真实战斗回路联合 5/5。

直接测试：deadline 前正常运动；恰好 deadline 不 raycast/不扣血；跨 deadline 的本步完成运动、下一帧才 EXPIRED；普通遮挡 BLOCKED；过期后 id STALE；provider 失败位置不变；stale/dead shooter 的伤害失败不提交；dead target 不重复 DEATH；`dt=0/NaN/Inf`、非 owner、NULL、重复完成回调和重入；clear 后旧弹丸不再推进。

Run:

```bash
./build-baseline/test_break_kernel_projectile
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L break_kernel
```

临时把查询距离改成 0、命中后跳过伤害、命中后不清槽、把到期检查放在运动后、忽略 first_error，均必须 RED；每次恢复后重跑。

- [x] **Step 5: 提交运动切片**

```bash
git add engine/src/kernel/break_kernel_projectile.h \
  engine/src/kernel/break_kernel_projectile.c \
  engine/src/kernel/break_kernel_combat.h \
  engine/apps/core_app/core_app_combat.c \
  engine/tests/test_break_kernel_projectile.c engine/tests/test_core_app_combat.c \
  docs/superpowers/specs/2026-12-10-combat-uniform-projectile-design.md \
  docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md
git commit -m "feat(kernel): advance and resolve point projectiles"
```

---

### Task 3: Session 的延迟事件、容量预留与换代

**Files:**
- Modify: `engine/src/network/break_combat_session.h`
- Modify: `engine/src/network/break_combat_session.c`
- Modify: `engine/tests/test_break_combat_session.c`

**Interfaces:**
- Consumes: Task 1–2 全部公共入口、现有 `BreakCombatSessionConfig` 和 `emit_event`。
- Produces: 以下配置与时间接口；旧 `break_combat_session_pump` 保留为 hits an 包装。

```c
typedef BreakKernelError (*BreakCombatSessionVelocityFn)(
    void *user, Entity shooter, Vec3 *out_velocity);
typedef struct {
    BreakKernelProjectileSystem *system;
    f32 speed;
    f32 speed_scale;
    f32 lifetime;
    BreakCombatSessionVelocityFn inherited_velocity;
    void *velocity_user;
} BreakCombatProjectileConfig;

/* BreakCombatSessionConfig 新增：const BreakCombatProjectileConfig *projectile; */
u32 break_combat_session_pump_at(BreakCombatSession *session, u32 budget,
                                 u64 current_tick, u64 frame_start_ns);
BreakKernelError break_combat_session_advance(
    BreakCombatSession *session, f32 dt, u64 current_tick, u64 frame_start_ns);
bool break_combat_session_rebaseline_projectile(
    BreakCombatSession *session, BreakKernel *kernel, u64 level_generation,
    const BreakCombatProjectileConfig *projectile);
```

旧 `break_combat_session_rebaseline` 调用新函数时 projectile=NULL。Session stats 在旧字段后追加 `projectiles_launched`、`projectile_impacts`、`projectile_blocked`、`projectile_expired`、`projectile_errors`，旧计数含义不变。

- [x] **Step 1: 写发射/推进事件顺序 RED**

扩展现有 Fixture 持有独立 projectile 对象和零速度 provider；原 `fixture_init` 不设置 `config.projectile`，确保既有测试不走新路径。新增：

```c
TEST(projectile_fire_emits_shot_then_delayed_damage_and_death) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[0].transaction, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[1].source, fixture.shooter_id);
    ASSERT_EQ(fixture.emitted.values[1].target, fixture.target_id);
    ASSERT_EQ(fixture.emitted.values[1].health, 93);
    ASSERT_EQ(fixture.emitted.values[1].prediction_handle, 23u);
    ASSERT_EQ(fixture.emitted.values[1].hit_distance, 5.0f);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 2u);
    fixture_destroy(&fixture);
}
```

致命变体把武器 damage 配成 100，期望 SHOT、DAMAGE、DEATH 顺序及 damage/death 相同 transaction。再验证旧 `pump` 在 projectile 模式返回 0、不消费队列；旧 hits an 的 `pump` 输出不变。

- [x] **Step 2: 运行 Session RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
./build-baseline/test_break_combat_session
```

Expected: 缺配置/API 先编译 RED；最小兼容桩后 projectile 发射仍直接 DAMAGE 或没有延迟事件，行为 RED。

- [x] **Step 3: 实现显式配置、预留上下文与异步事件**

创建时 projectile 非 NULL 必须同时满足 system/kernel 相同、容量 1..4096、speed/scale/lifetime 合法。按域 capacity 分配：

```c
typedef struct {
    bool used;
    u64 projectile_id;
    BreakNetEntityId source_id;
    BreakCombatFireRequest request;
} PendingProjectile;
```

pump 在武器提交前同时确认域有空槽和 PendingProjectile 空槽，可信 velocity provider 失败不扣弹。成功后保存原 request/source id，再标记 replay、accepted 和 SHOT。旧 `emit_event` 提取为接受 `source_id`、原 request 与 shot 的共同函数；立即命中传 slot 值，延迟命中传 pending 值，不复用 close 后的 slot 指针。

completion 回调先按 id 找 pending，再用 `session->hit_target_id` 和 shot 发 DAMAGE/DEATH；所有 IMPACT/BLOCKED/EXPIRED 都释放 pending，provider/damage 错误不产生完成通知。`in_pump` 与 `in_advance` 同时阻断重入 pump/advance。advance 把 Session 的 identity-wrapping provider 传给域，返回 `TickResult.first_error`，累计 errors 和完成计数。

rebaseline_projectile 在任何状态写入前验证新配置并分配可能变化的新 pending 数组；成功才清旧域、新域、slots/pending，更新 kernel/level/config。旧包装保持 hits an。destroy 只释放 Session 拥有的 slots/pending，不销毁借用的 projectile 对象。

- [x] **Step 4: 对抗、兼容、变异与 GREEN**

  实际记录：兼容桩下旧 14 项通过、新 7 项均 RED。实现初期两处 rejected/NULL 测试期望已按原语义修正；另补配置拒绝和 BLOCKED/EXPIRED 容量复用，缺释放时 22/24。pending 覆盖、错误 source、命中后未释放、忽略 projectile 配置、跳过无效配置拒绝分别产生 23/24、23/24、21/24、15/24、14/24。仅删除 Session 的 in_advance 检查仍为 24/24，因为域 busy 已拒绝嵌套，记录为等价变异。一次错误的 ==NULL 变异发生空解引用，经 gdb 定位后改成安全 no-op，未进入最终代码。恢复后 Session 24/24，联合 CTest 6/6。

新增真实 manager/reactor 路径测试：未认证 BRCF 不发射；重复/乱序/过老序号不重复创建；域满与 pending 满均不扣弹；velocity provider 失败原子；close/reopen 后延迟事件仍使用原 source/prediction handle；BLOCKED/EXPIRED 释放 pending；rebaseline 后旧请求/旧弹丸无效果，新 level 正常发射；嵌套 pump/advance 返回 0/REJECTED。

Run:

```bash
./build-baseline/test_break_combat_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_session|test_break_combat_wire|test_break_session|test_break_net_registry|test_public_api_cpp20)$'
```

删除 pending 容量预留、延迟事件改从当前 slot 取 source、advance 不清 pending、旧配置默认启用 projectile，均必须 RED；恢复后重跑。

- [x] **Step 5: 提交 Session 切片**

```bash
git add engine/src/network/break_combat_session.h \
  engine/src/network/break_combat_session.c \
  engine/tests/test_break_combat_session.c \
  docs/superpowers/specs/2026-12-10-combat-uniform-projectile-design.md \
  docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md
git commit -m "feat(network): schedule authoritative projectile impacts"
```

---

### Task 4: 真实物理、生产配置与一次 owner 推进

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.h`
- Modify: `engine/apps/core_app/core_app_combat.c`
- Modify: `engine/apps/core_app/core_app_net_transport.h:49-61`
- Modify: `engine/apps/core_app/core_app_net_transport.c` 的 combat create/bind/tick/stats
- Modify: `engine/apps/core_app/main.c:76,629-635,843-848`
- Modify: `engine/tests/test_core_app_combat.c`
- Test: `engine/tests/test_core_app_net_transport.c`
- Test: `engine/tests/test_core_app_runtime.c`
- Modify: `engine/tests/test_core_app_target_contract.cmake`

**Interfaces:**
- Consumes: `CoreAppCombatScene`、`physics_raycast_filtered_ignore`、Task 3 的 `pump_at/advance/rebaseline_projectile`。
- Produces: `CoreAppCombatTransport.projectile` 与 `CoreAppNetTransportConfig.combat_projectile` 两个默认 false 的布尔配置；生产场景 capacity=64、speed=120、speed_scale=1、lifetime=1 秒，仅用于本切片验收。

- [x] **Step 1: 写真实 capsule/墙与默认关闭 RED**

在 `test_core_app_combat` 的 RuntimeFixture 上使用 `fixture.transport.projectile=true` 显式启用。新增测试先 bind/open、发 BRCF，第一 tick 生命仍 100，后续 tick 93；同一发只产生一次命中。墙位于 shooter/target 之间时弹药扣一、health=100、弹丸 BLOCKED 后 active_count=0。目标远离出生位置，不能用原点覆盖目标的假 provider 代替真实物理。

核心断言：

```c
ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
ASSERT_EQ(runtime_health(&fixture, 1u), 100);
ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
ASSERT_EQ(runtime_health(&fixture, 1u), 100);
ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
ASSERT_EQ(runtime_health(&fixture, 1u), 93);
CoreAppCombatStats stats;
ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
ASSERT_EQ(stats.session.projectiles_launched, 1u);
ASSERT_EQ(stats.session.projectile_impacts, 1u);
```

新增测试只使用公共统计，不新增测试专用生产字段。既有默认 RuntimeFixture 测试仍断言首 tick 93，证明默认 hits an 不变。

- [x] **Step 2: 构建并运行真实 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_combat test_core_app_net_transport test_core_app_runtime core_app
./build-baseline/test_core_app_combat
```

Expected: 缺配置先编译 RED；桩后仍即时扣血或不推进，新增第一/第二 tick 断言 RED。

- [x] **Step 3: 实现 runtime 生命周期、可信速度与固定时间**

`CoreAppCombatRuntime` 持有可选 projectile 对象、上一真实 user position 和有效位。bind 创建域对象，并将 projectile config 交给 Session create/rebaseline_projectile；失败沿现有 WeaponPreparation 回滚路径清理。unbind 先清 Session/域，再销毁域和 scene，不能留下旧 provider。

每次 tick 先从真实位置同步 proxies/history；首次速度为 0，后续速度为 `(current_user_position-last_user_position)/CORE_APP_FIXED_DT`，有限性失败使 tick 失败。计算：

```c
if (tick > UINT64_MAX / CORE_APP_FIXED_DT_NS) return false;
u64 frame_start_ns = tick * CORE_APP_FIXED_DT_NS;
```

顺序严格为：

```c
if (runtime->projectiles) {
    if (break_combat_session_advance(runtime->session, CORE_APP_FIXED_DT,
                                     tick, frame_start_ns) != BREAK_KERNEL_OK) {
        runtime->tick_ok = false;
    }
}
if (runtime->tick_ok &&
    break_combat_session_pump_at(runtime->session, 8u, tick, frame_start_ns) == 0u) {
    /* 无请求是正常，不把 0 当错误；既有 pump 的 stats 判错误路径。 */
}
```

不要把 pump 返回 0 当 tick 失败；保留原 `break_combat_session_pump` 调用的地方统一使用 `pump_at`，hitscan 的时间参数被忽略。实际实现应显式调用一次 pump_at，不用上述空条件增加无意义分支。runtime_emit 继续复用原 Aspect 写回和 publish_all。

CLI 增加 `--combat-projectile`，要求已有 `--combat`，再检查 `--combat` 自身 network/aspect 前提；不传时两个新配置均为 false。stats trace 在旧字段之后追加 projectile 计数，旧解析仍匹配原前缀。

- [x] **Step 4: GREEN、生命周期和变异**

  实际记录：缺配置字段时编译 RED，真实 CLI 因缺选项/错误文本 RED。仅接配置且保留旧 hits an 时为 14/18。实现初期普通弹丸碰撞时刻少算一步；根据现有 capsule 近端 z=2.5 修正为第二运动 tick 命中，继承速度用例证明首步 3 可命中。换代用例最初同 tick 重复记录 history，已去掉多余空 tick。恢复后 runtime 18/18、Session 24/24、生产相关 8/8。advance/pump 顺序、重复 advance、清零继承速度、换代不清域分别产生 14/18、15/18、17/18、23/24，全部恢复。

新增 transport/runtime/CLI 测试覆盖默认 false、显式 true、缺 combat 拒绝、同代重复 bind 不重置弹丸/弹药、换 level 清旧弹丸、pending 发射后 close/reopen 不误归、新位置驱动继承速度、tick 乘法溢出。测试实际物理 step 顺序中弹丸必须每 tick 只 advance 一次；增加第二个 pump 不得让同一弹丸多走。

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_combat|test_core_app_net_transport|test_core_app_runtime|test_core_app_target_contract|test_core_app_lifecycle_load_unload|test_break_kernel_projectile|test_break_combat_session)$'
```

临时把 advance 放在 pump 后、重复调用 advance、unbind 不清域、跳过速度继承，必须分别 RED；恢复后重跑。

- [x] **Step 5: 提交生产接线**

```bash
git add engine/apps/core_app/core_app_combat.h \
  engine/apps/core_app/core_app_combat.c \
  engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c engine/apps/core_app/main.c \
  engine/tests/test_core_app_combat.c \
  engine/tests/test_core_app_target_contract.cmake \
  docs/design/core_app_integration.md \
  docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md
git commit -m "feat(core_app): drive projectiles on the authoritative tick"
```

---

### Task 5: 生产服务端与独立客户端的真实延迟弹道

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c:1-20,1683-1760,5221-5334`
- Modify: `engine/CMakeLists.txt:6617-6629`
- Modify: `engine/tests/test_core_app_network.cmake:413-480,1209-1228`
- Modify: `engine/tests/test_ci_execution_semantics.cmake:364-389`
- Modify: `.github/workflows/ci.yml:1512-1520`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`

**Interfaces:**
- Consumes: 生产 `--combat --combat-projectile`、独立客户端已有 TLS/AUTH-v2、BRCF/BRCE/Aspect 辅助函数。
- Produces: 新 `combat-projectile` 客户端模式和 `test_core_app_network_combat_projectile` CTest。

- [x] **Step 1: 写真实进程场景与执行合同 RED**

新增 `scenario_combat_projectile`，复用 `CombatClient`、`client_open/client_auth/check_welcome`、`combat_wait_fixture_frames`、真实 snapshot 位置和 `combat_send` 的请求构造，不硬编码关卡坐标。客户端必须：

1. 等到真实场景与目标位置可用，发 sequence 1，并保存当前已收 DAMAGE 数。
2. 先收到 SHOT；在至少一个后续服务端 tick 边界内确认 DAMAGE 尚未到达、Aspect health 仍 100，再等待真实延迟命中 93。
3. 重发 sequence 1，不能再发射、扣弹或扣血。
4. 连续创建足够弹丸完成一次死亡，逐一等待，不依赖同时瞬时伤害；dead=1、唯一 DEATH，死亡后新请求不产生新伤害。
5. 墙体位置不在当前网络观察面中，不猜坐标；真实墙的 miss/blocked/槽位复用由 Task 4 的真实 runtime 用例验收，本客户端不虚构该证据。
6. 输出 `accepted`、`duplicates`、`damage_events`、`death_events`、`health`、`dead`、`protocol_errors`、`delayed_hits`、`quiet_frames`，驱动逐项精确断言。

驱动 `MODE=combat_projectile` 映射客户端 `combat-projectile`，服务端参数精确为 `--aspect-replication --combat --combat-projectile`。断言 SHOT 的 event id 早于相应 DAMAGE，且报告 `delayed_hits>=1`、`protocol_errors=0`。离线/联网的非 network trace 仍逐行相同。

在既有 combat 注册后新增，不复用其工作目录：

```cmake
add_test(NAME test_core_app_network_combat_projectile
    COMMAND ${CMAKE_COMMAND}
        -DMODE=combat_projectile
        -DCORE_APP=$<TARGET_FILE:core_app>
        -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
        -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile
        -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
        -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
        -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
set_tests_properties(test_core_app_network_combat_projectile PROPERTIES
    LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
```

先修改 CI 合同让 macOS Snowflake 选择式包含新测试且注册/执行数为 30，workflow 同步修改。在 workflow 未改时该合同必须 RED；不要只改数字。

- [x] **Step 2: 运行旧服务端取得真实行为 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_combat_projectile|test_ci_execution_semantics)$'
```

Expected: 缺注册/模式先合同 RED。Task 4 已在生产实现前取得 14/18 的真实 RED；本步另用即时命中变体确认真实客户端得到 quiet_frames=0，不把测试驱动或旧二进制错误当作产品行为 RED。

- [x] **Step 3: 完成闭环并验证协议未改**

  实际记录：CI 合同先在旧 workflow 上 RED，修改后 GREEN。真实回路客户端 accepted=16、damage=15、death=1、delayed_hits=15、quiet_frames=1、protocol_errors=0；服务端 impacts=16 包含死亡目标上的无新增伤害碰撞。驱动依次修正连字符 welcome、显式新模式分类及 impacts 期望，均保留战斗断言。即时命中、重复去重、Aspect 写回、真实 blocked 变异均 RED，恢复后联合 6/6、fuzz 35/35。真实墙由 runtime 覆盖，网络不虚构墙体观察面。

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_combat|test_break_combat_wire|test_break_net_registry|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
```

Expected: 新旧真实回路均 PASS，35 项既有 wire fuzz 全部 PASS。没有新增消息，不能借改 BRCF/BRCE golden 使测试通过。

临时删除去重、把 projectile 发射改回即时伤害、跳过 Aspect 写回、忽略真实墙，各自必须使相应场景 RED；恢复后重跑。

- [x] **Step 4: 只记录实际证据并提交**

三份设计文档分别追加当前域行为、真实网络证据和生产调用顺序。明确这是生产服务端 + 独立测试客户端，不是完整生产客户端；弹丸位置/实体复制、动态参考差分、跨机与其他平台仍 NOT RUN。尚未运行的完整回归/远端不得预写。

```bash
git add engine/tests/test_core_app_net_client.c engine/CMakeLists.txt \
  engine/tests/test_core_app_network.cmake \
  engine/tests/test_ci_execution_semantics.cmake .github/workflows/ci.yml \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md \
  docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md
git commit -m "test(core_app): verify delayed projectile combat loopback"
```

---

### Task 6: 文档、独立评审、sanitizer、完整回归与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-combat-uniform-projectile-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1–5 的已提交代码、实际 RED/GREEN、变异与真实 loopback 输出。
- Produces: 可审计的有限切片收据；不产生全引擎 parity 声明。

- [x] **Step 1: 同步规格、契约矩阵与当前状态**

`cryengine_parity.md` 新增稳定 id `CRY-ACTION-UNIFORM-PROJECTILE-001`，逐项链接参考 `Single.cpp:1491-1512`、`Projectile.cpp:557-579,625-653`、`EntitySystem.cpp:730-732,1206-1242`、`Bullet.cpp:43-68,147-176`。记录 source-derived 与实际 unit/physics/loopback，不声称已覆盖其它 ammo。

`missing_capabilities.md` 只把“projectile 完全未交付”收窄到本切片，保留全部明确边界。`Implementation_Status.md` 写真实 RED、修复、测试数、变异和评审，不预写远端。计划复选框只在对应命令实际完成后勾选。

- [x] **Step 2: 独立评审并关闭 Critical/Important**

  实际评审发现 destroy 的非 owner/忙时 UAF 风险，另有 accessor owner 与直接 transport 配置前提问题。新增 RED 后，destroy 改为可报告错误并在非 owner/busy 时保留对象；accessor 非 owner 返回 0/NULL，直接 transport 拒绝 projectile 而无 combat。弹丸/场景各 18/18，transport 通过；原 reviewer 复审 Ready to merge: Yes，无剩余 Critical/Important。

调用 `superpowers:requesting-code-review`，提交规格、计划与 `origin/master..HEAD` 的实际差异。至少检查：满容量/通知容量原子性、owner 与重入、fire.sequence 身份、非有限计算、到期边界、旧 hits an 兼容、旧 scene 指针、close/key 复用、换 level、网络失败不回滚、测试是否可能靠即时命中假通过。

Critical/Important 必须先增加能捕获原缺陷的 RED，再修复并重跑；reviewer 不运行测试时主实现者必须另行执行。Minor 与超出切片的完整 projectile 功能分别记录，不能冒充当前阻断问题或悄悄扩大范围。

- [x] **Step 3: focused、fuzz、no-tests 与 sanitizer**

  实际结果：focused 8/8、全部 fuzz 35/35；ASan+UBSan/LSan 下库、公共头、新旧真实进程和 wire fuzz 共 8/8，无诊断。库级 TSan 的 projectile/combat/Session/core_app combat 分别 18/18、11/11、24/24、18/18，共 71/71。no-tests core_app 构建成功。全进程 Lua/core_app TSan 未运行。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_kernel_projectile test_break_kernel_combat test_break_combat_session \
  test_core_app_combat test_public_api_cpp20 core_app test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat|test_core_app_network_combat_projectile|test_public_api_cpp20)$'
cmake --build build-combat-asan --parallel 3 --target \
  test_break_kernel_projectile test_break_kernel_combat test_break_combat_session \
  test_core_app_combat test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_kernel_projectile|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_public_api_cpp20)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_kernel_projectile test_break_kernel_combat test_break_combat_session test_core_app_combat
./build-combat-tsan/test_break_kernel_projectile
./build-combat-tsan/test_break_kernel_combat
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_core_app_combat
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

Expected: 所有命令实际退出 0，无 sanitizer/leak 报告。库级 TSan 不外推为真实 core_app/Lua 进程 TSan；若 ASan 真实进程回路纳入执行，必须记录实际结果而不是省略后宣称已覆盖。

- [x] **Step 4: 完整普通回归与最终 HEAD archive**

  实际结果：原工作区修复后的完整普通构建成功；649 项 CTest 为 645 PASS + 4 个既有条件 SKIP、0 失败，耗时 362.17 秒。包含远端编译器修复的组合树首次回归为 611 PASS + 4 SKIP + 34 个 fuzz 失败/Not Run，耗时 362.62 秒；根因是 `ENGINE_BUILD_FUZZ_SMOKE=ON` 只注册测试，而 fuzzer 均为 `EXCLUDE_FROM_ALL`，默认构建没有生成可执行文件。按 CI 显式构建 28 个 fuzz target 后，完整未过滤重跑为 **645 PASS + 4 SKIP + 0 失败**，耗时 **363.56 秒**。四个 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计入 PASS。组合树 no-tests core_app 构建成功；最后 CLI 修复后的 ASan+UBSan/LSan 新旧真实回路与 CLI 合同为 3/3。验证记录提交 `24a95e46c1b8bb6864b0d3f11d0afa6aa206fd9e` 的三项最终 HEAD 合同为 **3/3 PASS、0 失败**，耗时 **186.06 秒**。最终状态文档提交自身仍按同一命令重跑，不沿用父提交结果。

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

本计划在原 647 项上增加 `test_break_kernel_projectile` 和 `test_core_app_network_combat_projectile`，若无其它变更 `ctest -N` 应为 649。以真实总数为准，逐项记录四个既有条件 skip，不把它们计入 PASS。任何失败先定位，不能用过滤表达式隐藏。

提交剩余修复/文档后必须对最终 HEAD 重跑：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再改变 HEAD 时重新执行，不使用父提交结果。

- [x] **Step 5: 提交、推送并核对真实远端状态**

```bash
git add docs/superpowers/specs/2026-12-10-combat-uniform-projectile-design.md \
  docs/superpowers/plans/2026-12-10-combat-uniform-projectile.md \
  docs/design/cryengine_parity.md docs/cross_engine/missing_capabilities.md \
  docs/Implementation_Status.md
git commit -m "docs(combat): record uniform projectile delivery"
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

实际交付：验证记录提交 `24a95e46c1b8bb6864b0d3f11d0afa6aa206fd9e` 已从 `00827d53` fast-forward 推送到 `origin/cryengine-behavior-parity`，`git ls-remote` 返回同一完整 SHA。`gh run list` 为空、`gh pr list` 为 `[]`；主 CI 只对 master push/PR、周计划和手动 dispatch 触发，所以本分支 CI 是 NOT RUN，不是 PASS。最终状态文档提交必须在自身 HEAD 重跑三项合同并再次 fast-forward 推送；其自身完整 SHA 不在文件内自引用，由最终 `ls-remote` 和交付回复记录。

记录真实 run/job/PR。空 Actions 列表不是 CI 通过，私有依赖 lane 未执行是 UNAVAILABLE；不绕过权限，不合入 master，保留原 worktree 和外部管理的临时 worktree，除非另有明确要求不删除。长期 CryENGINE parity 目标继续 active。

## 计划自审记录

- 规格 §1–3 的当前事实、参考和方案由 Global Constraints 与 Task 1 的可执行 fixture 落实；不重做即时命中，不复制 Snowflake 或 Cry 类层次。
- 规格 §4 的固定存储、初速度、原子发射、扫掠、首次碰撞、timer 边界、查询和清理由 Task 1–2 覆盖，所有输入均有实际断言。
- 规格 §5 的显式配置、通知上下文、延迟事件、owner advance、close/rebaseline 和旧包装由 Task 3 覆盖；`PendingProjectile` 保存值而非悬垂 slot 指针。
- 规格 §6 的真实物理、可信速度、帧开始时间、先 advance 后 pump、显式生产开关和独立客户端由 Task 4–5 覆盖；没有弹丸实体复制或完整生产客户端声明。
- 规格 §7–9 的 TDD、变异、独立评审、sanitizer、完整回归、最终 HEAD、文档与远端状态由 Task 5–6 覆盖。
- 类型一致：`projectile_id` 始终为 `u64` 且等于 fire sequence；`BreakKernelProjectileTickResult.first_error` 是逐槽错误汇总，域全局参数错误仍由 advance 返回。Session advance 把该汇总返回给 owner，不把部分错误隐藏为成功。
- Task 4 直接读取公共 `CoreAppCombatStats.session` 的 projectile 计数，不新增测试专用生产字段。生产 tick 不得把 pump 返回 0 当错误。
