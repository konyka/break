# 角色回放碰撞上下文 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在不启用角色预测的前提下，先交付 canonical、按输入 tick 可回放的真实物理碰撞上下文同步，并经过 Snowflake 真实进程验证。

**Architecture:** `physics_replay_context` 负责协议、历史和本地 `PhysicsWorld` 原子应用，独立于网络。`core_app_prediction_context` 负责按连接计算 effective tick、revision 和不可变重试；CoreAppThread 只通过回调发布真实 `PhysicsWorld`。独立测试客户端保存并显式应用上下文，不在收包时修改预测状态。

**Tech Stack:** C11、现有 physics/BVH、Break Net registry/Session/reactor、固定 Snowflake、CTest、Clang ASan+UBSan、GCC TSan。

## Global Constraints

- 规格为 `docs/superpowers/specs/2026-12-09-prediction-replay-context-design.md`；本计划不实现角色预测或提前添加 tick-aware 回调。
- Snowflake 使用 `/home/timeshift/opensource/snowflake`，pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不得修改其工作树。
- 新消息为 `0x4022u`；BRCC/v1 固定头 48 字节、body 记录 181 字节、最多 32 个 body、payload 上限 5840 字节。registry 在 crypto 开/关时从 38/35 变为 39/36。
- 所有浮点、整数、bool、shape 和保留字段逐字节编码；不发送结构体 padding、指针或 `physics_snapshot_save()` 的 ABI 内容。
- 只服务角色的直接碰撞查询/步进；不拿不完整上下文运行全场景 `physics_step()` 并宣称约束或布娃娃已同步。
- 普通 prediction、World、level-users、combat 和默认关闭路径不得改变行为或删除既有断言。
- 每项功能先写会失败的真实测试并保存 RED，再写最小实现。不得通过禁用墙/载具、只比较指纹或扩大排除表达式取得 GREEN。
- 默认最多 64 个历史项，满载约为 365 KiB；不得无界增长或覆盖尚未确认的历史。
- 每连接独立计算 effective tick；reactor 接受前保留原 payload，不因另一连接的输入进度改写它。
- 文档同步记录真实执行结果。真实 GPU、实体 Windows/macOS、跨机/公网及远端 CI 未运行时均为 NOT RUN；本切片不关闭完整 CryENGINE parity 目标。

## 文件结构

- `engine/src/physics/physics_replay_context.{h,c}`：canonical codec、历史、活动/spare 物理上下文。
- `engine/apps/core_app/core_app_prediction_context.{h,c}`：按连接发布、tick/revision 与重试驱动。
- `engine/tests/test_physics_replay_context.c`：真实编码、历史、物理应用测试。
- `engine/tests/test_core_app_prediction_context.c`：每连接发布和故障测试。
- `engine/tests/fuzz_physics_replay_context.c`：确定性变异与 canonical 不变量。
- `core_app.{h,c}`、`core_app_net_transport.c`、`test_core_app_net_client.c`、`test_core_app_network.cmake`：生产回调和真实进程回路。
- `CMakeLists.txt`、registry、公共 C++20 头、CI 合同与现有文档：注册、构建、执行和证据。

---

### Task 1: canonical BRCC codec 与 registry

**Files:**
- Create: `engine/src/physics/physics_replay_context.h`
- Create: `engine/src/physics/physics_replay_context.c`
- Create: `engine/tests/test_physics_replay_context.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/src/network/break_net_message_registry.h`
- Modify: `engine/src/network/break_net_message_registry.c`
- Modify: `engine/tests/test_break_net_registry.c`
- Modify: `engine/tests/test_break_session.c` 的既有 registry 数量断言
- Modify: `engine/tests/test_public_api_cpp20.cpp`

**Interfaces:**
- Consumes: 现有 `PhysicsWorld`、`RigidBody`、`physics_body_create[_sphere|_capsule]()` 和测试宏。
- Produces: 下列固定尺寸、类型和严格 codec；历史/API 不得另起同义类型。

```c
#define PHYSICS_REPLAY_CONTEXT_VERSION 1u
#define PHYSICS_REPLAY_CONTEXT_HEADER_BYTES 48u
#define PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES 181u
#define PHYSICS_REPLAY_CONTEXT_MAX_BODIES 32u
#define PHYSICS_REPLAY_CONTEXT_MAX_BYTES 5840u

typedef struct PhysicsReplayContextHeader {
    u64 level_generation;
    u64 effective_input_tick;
    u64 revision;
    u64 content_fingerprint;
    u32 body_count;
} PhysicsReplayContextHeader;

typedef struct PhysicsReplayContextFrame {
    PhysicsReplayContextHeader header;
    RigidBody bodies[PHYSICS_REPLAY_CONTEXT_MAX_BODIES];
} PhysicsReplayContextFrame;

bool physics_replay_context_fingerprint(const PhysicsWorld *world, u64 *out);
usize physics_replay_context_encode(const PhysicsWorld *world, u64 level_generation,
                                    u64 effective_input_tick, u64 revision,
                                    u8 *out, usize capacity);
bool physics_replay_context_decode(const u8 *data, usize size,
                                   PhysicsReplayContextFrame *out);
```

- [x] **Step 1: 写固定 golden、逐字段和严格失败测试**

在 `test_physics_replay_context.c` 使用 `test_framework.h`。创建含 ground、box、sphere、capsule 的真实 `PhysicsWorld`，给每个 `RigidBody` 字段赋不同且可识别的值。用一份独立手写的 181 字节预期记录覆盖规格表每个偏移，不能用生产 encode 帮助函数生成预期。

核心测试骨架必须实际调用生产入口：

```c
TEST(canonical_frame_roundtrip_uses_every_body_field) {
    PhysicsWorld *world = physics_world_create(4u);
    ASSERT_NOT_NULL(world);
    PhysicsBodyHandle ground = physics_body_create(world, vec3(0,-1,0),
                                                    vec3(16,1,16), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(ground));
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = physics_replay_context_encode(world, 3u, 1u, 1u,
                                               encoded, sizeof(encoded));
    ASSERT_EQ(size, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                    PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES);
    ASSERT_EQ(encoded[0], 'B');
    ASSERT_EQ(encoded[1], 'R');
    ASSERT_EQ(encoded[2], 'C');
    ASSERT_EQ(encoded[3], 'C');
    PhysicsReplayContextFrame decoded;
    ASSERT_TRUE(physics_replay_context_decode(encoded, size, &decoded));
    ASSERT_EQ(decoded.header.level_generation, 3u);
    ASSERT_EQ(decoded.header.effective_input_tick, 1u);
    ASSERT_EQ(decoded.header.revision, 1u);
    ASSERT_EQ(decoded.header.body_count, 1u);
    ASSERT_FLOAT_EQ(decoded.bodies[0].position.e[1], -1.0f, 0.0f);
    ASSERT_EQ(decoded.bodies[0].collision_layer, 1u);
    ASSERT_EQ(decoded.bodies[0].collision_mask, UINT32_MAX);
    physics_world_destroy(world);
}
```

另写 `canonical_distinctive_record_matches_handwritten_bytes`，用独立字节数组比对全部 181 字节，而非只抽查 magic。覆盖所有 shape、非零四元数、不同 generation/layer/mask、retired 和 parked。

负例覆盖：每个截断点各使用独立精确堆区域；尾随一字节；非法 magic/version/count/record_bytes；非零保留位；bool 非 0/1；未知 shape；非有限浮点；负几何尺寸；错误指纹；空 level；revision 0。decode 失败将 `out` 全清零，encode 失败保持调用方输入缓冲逐字节不变。

在 `test_break_net_registry.c` 断言 `0x4022u` 的版本 1、AUTHENTICATED、IDEMPOTENT、上限 5840，以及 crypto 开/关数量 39/36。公共 C++20 测试包含新物理头并使用尺寸常量。首次实现经 GDB 发现规格曾在 40..47 的指纹内重复声明 44 的保留 u32；已删除该重叠字段，48 字节头与指纹校验不变。

- [x] **Step 2: 构建并取得真实 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_physics_replay_context
```

Expected: 首次因缺少 `physics_replay_context.h` 或目标编译失败；加入声明和空实现后，golden/非法输入测试必须行为失败。保存两种输出，不把“未找到目标”当作完成。

- [x] **Step 3: 实现最小 codec、registry 和构建目标**

实现显式 little-endian `get_u32/get_u64/put_u32/put_u64`、f32 位复制、bool/shape 校验。按规格偏移写全 48 字节头和 181 字节记录；先写固定 scratch，全部成功后才能复制到调用方输出。指纹为 body canonical 字节的 FNV-1a 64，初值 `14695981039346656037ull`，乘数 `1099511628211ull`。

在 `engine` 的物理源码清单加入实现，添加：

```cmake
add_executable(test_physics_replay_context
    tests/test_physics_replay_context.c
    src/physics/physics_replay_context.c src/physics/physics.c
    src/physics/bvh.c src/math/math.c src/core/log.c)
target_include_directories(test_physics_replay_context PRIVATE ${TEST_INCLUDE_DIRS})
target_link_libraries(test_physics_replay_context PRIVATE m)
add_test(NAME test_physics_replay_context COMMAND test_physics_replay_context)
set_tests_properties(test_physics_replay_context PROPERTIES LABELS "headless;physics")
```

registry 只增加一个定义和常量，不给 `break_net` 增加 engine 链接依赖。

- [x] **Step 4: 验证 GREEN、负向变异与既有回归**

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_physics_replay_context|test_break_net_registry|test_public_api_cpp20)$'
```

Expected: 3/3 PASS。分别恢复一次“接受尾随”和“不校验指纹”的临时变异，必须判红；恢复实现后再次通过。运行 `test_physics` 和 `test_break_net_registry`，不得有既有回归。

- [x] **Step 5: 提交**

```bash
git add engine/src/physics/physics_replay_context.{h,c} \
  engine/tests/test_physics_replay_context.c engine/CMakeLists.txt \
  engine/src/network/break_net_message_registry.{h,c} \
  engine/tests/test_break_net_registry.c engine/tests/test_break_session.c \
  engine/tests/test_public_api_cpp20.cpp
git commit -m "physics: add canonical replay collision context codec"
```

---

### Task 2: 有界历史与本地物理上下文原子应用

**Files:**
- Modify: `engine/src/physics/physics_replay_context.h`
- Modify: `engine/src/physics/physics_replay_context.c`
- Modify: `engine/tests/test_physics_replay_context.c`
- Modify: `engine/tests/test_public_api_cpp20.cpp`
- Modify: `docs/design/client_prediction.md`

**Interfaces:**
- Consumes: Task 1 的 encode/decode/header/frame。
- Produces: 有界历史、只读 view 与活动物理 world；后续角色切片只消费这些接口。

```c
typedef enum PhysicsReplayContextResult {
    PHYSICS_REPLAY_CONTEXT_OK = 0,
    PHYSICS_REPLAY_CONTEXT_INVALID,
    PHYSICS_REPLAY_CONTEXT_STALE,
    PHYSICS_REPLAY_CONTEXT_FULL,
    PHYSICS_REPLAY_CONTEXT_OOM
} PhysicsReplayContextResult;

typedef struct PhysicsReplayContextView {
    PhysicsReplayContextHeader header;
    const u8 *encoded;
    usize encoded_size;
} PhysicsReplayContextView;

typedef struct PhysicsReplayContextHistory PhysicsReplayContextHistory;
typedef struct PhysicsReplayContextWorld PhysicsReplayContextWorld;

PhysicsReplayContextHistory *physics_replay_context_history_create(u32 capacity);
void physics_replay_context_history_destroy(PhysicsReplayContextHistory *history);
PhysicsReplayContextResult physics_replay_context_history_append(
    PhysicsReplayContextHistory *history, const u8 *data, usize size);
PhysicsReplayContextResult physics_replay_context_history_select(
    const PhysicsReplayContextHistory *history, u64 level_generation, u64 input_tick,
    PhysicsReplayContextView *out);
PhysicsReplayContextResult physics_replay_context_history_discard_before(
    PhysicsReplayContextHistory *history, u64 level_generation, u64 confirmed_tick);
void physics_replay_context_history_reset(PhysicsReplayContextHistory *history,
                                          u64 level_generation);
u32 physics_replay_context_history_count(const PhysicsReplayContextHistory *history);

PhysicsReplayContextWorld *physics_replay_context_world_create(u32 max_bodies);
void physics_replay_context_world_destroy(PhysicsReplayContextWorld *context);
PhysicsReplayContextResult physics_replay_context_world_reset(
    PhysicsReplayContextWorld *context, u64 level_generation);
PhysicsReplayContextResult physics_replay_context_world_apply(
    PhysicsReplayContextWorld *context, const PhysicsReplayContextView *view);
PhysicsWorld *physics_replay_context_world_active(PhysicsReplayContextWorld *context);
u64 physics_replay_context_world_revision(const PhysicsReplayContextWorld *context);
```

- [x] **Step 1: 先写历史选择、容量和原子性 RED**

测试使用 Task 1 的真实 `physics_replay_context_encode()`，不手写只含指纹的假历史项。覆盖：

```c
TEST(history_selects_the_context_for_each_input_tick) {
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    ASSERT_NOT_NULL(history);
    u8 initial[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    u8 changed[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    PhysicsWorld *world = physics_world_create(2u);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    usize initial_size = physics_replay_context_encode(world, 1u, 1u, 1u,
                                                       initial, sizeof(initial));
    ASSERT_EQ(physics_replay_context_history_append(history, initial, initial_size),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f),
                            0.0f, true, 0u)));
    usize changed_size = physics_replay_context_encode(world, 1u, 2u, 2u,
                                                       changed, sizeof(changed));
    ASSERT_EQ(physics_replay_context_history_append(history, changed, changed_size),
              PHYSICS_REPLAY_CONTEXT_OK);
    PhysicsReplayContextView view;
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 1u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(view.header.revision, 1u);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(view.header.revision, 2u);
    ASSERT_EQ(physics_replay_context_history_select(history, 2u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_STALE);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(world);
}
```

另测：完全重复不增加历史；同 tick 高 revision 替换；较低 tick/revision 拒绝；同 revision 不同内容拒绝；容量满返回 FULL 且不覆盖；`discard_before()` 保留确认 tick 所需的最新前驱；reset 后旧 level 不命中。

`world_apply` 先在含地面的上下文上调用真实 `character_update()`，再加入/移除墙并选择对应历史，分别验证碰撞结果。非法 frame、超容量、旧 level 和错误 revision 不改变活动 world 或 revision。收包测试只 append，断言在 select/apply 前活动 world 不变。

- [x] **Step 2: 运行并确认缺失接口 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_physics_replay_context
ctest --test-dir build-baseline --output-on-failure -R '^test_physics_replay_context$'
```

Expected: 先链接失败；只有声明和返回错误的桩后，历史选择/有效应用行为失败。

- [x] **Step 3: 实现固定历史与活动/spare world**

History 在 create 时一次分配 `capacity * PHYSICS_REPLAY_CONTEXT_MAX_BYTES` 和固定 entry 数组。append 必须先完整 decode，再比较 level、tick、revision、指纹和完整 canonical 字节；不能只看指纹。相同 revision 的精确重复幂等；同 tick 高 revision 替换；FULL 不改变任何现有项。

`discard_before(level, confirmed_tick)` 找该 tick 的最新有效前驱，保留它和所有更新项；不能把所有比确认 tick 小的项一概删掉。reset 清空历史并设置新 level。

World create 建立活动与 spare 两个固定容量 world。apply 在 spare 上重置 body/constraint 数量并逐个创建、覆盖完整 `RigidBody`，设置 `bvh_dirty`；通过公共 `physics_raycast()` 触发缓存重建，避免复用旧 BVH。只有全部 body 成功后才交换 active/spare 并更新 level/revision。失败可以留下待重建的 spare，但不能改活动 world。reset 失败同样保持旧活动 world。

```c
if (frame.header.body_count > context->capacity) return PHYSICS_REPLAY_CONTEXT_FULL;
context->spare->count = 0u;
context->spare->constraint_count = 0u;
context->spare->bvh_dirty = true;
/* 每个 body 经真实 create 后，覆盖完整 canonical 字段；全部成功才交换。 */
```

不得加入后台线程、网络锁或约束/全场景步进声明。

- [x] **Step 4: 验证并做定向变异**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_physics_replay_context|test_physics|test_character|test_public_api_cpp20)$'
```

Expected: 4/4 PASS。让“收到即应用”、历史满覆盖、错误 revision 被接受分别判红，恢复后通过。更新 `client_prediction.md`，明确该基础不等于角色预测已启用。

- [x] **Step 5: 提交**

```bash
git add engine/src/physics/physics_replay_context.{h,c} \
  engine/tests/test_physics_replay_context.c engine/tests/test_public_api_cpp20.cpp \
  docs/design/client_prediction.md
git commit -m "physics: retain and apply replay collision history"
```

---

### Task 3: 每连接发布驱动与 core_app 生产回调

**Files:**
- Create: `engine/apps/core_app/core_app_prediction_context.h`
- Create: `engine/apps/core_app/core_app_prediction_context.c`
- Create: `engine/tests/test_core_app_prediction_context.c`
- Modify: `engine/apps/core_app/core_app.h`
- Modify: `engine/apps/core_app/core_app.c`
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_runtime.c`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/client_prediction.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1/2 的真实编码、当前 `CoreLevel.physics`、认证连接和 reactor。
- Produces: 每连接发布驱动及 CoreAppThread 回调，不改变现有 `level_user_states` 格式。

```c
typedef enum CoreAppPredictionContextSendResult {
    CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED = 0,
    CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD,
    CORE_APP_PREDICTION_CONTEXT_SEND_CLOSED,
    CORE_APP_PREDICTION_CONTEXT_SEND_INVALID
} CoreAppPredictionContextSendResult;

typedef CoreAppPredictionContextSendResult (*CoreAppPredictionContextSendFn)(
    void *user, u64 connection, const u8 *data, usize size);
typedef bool (*CoreAppPredictionContextTickFn)(void *user, u64 connection,
                                               u64 *out_next_input_tick);
typedef bool (*CoreAppPredictionContextReadyFn)(void *user, u64 connection);

typedef struct CoreAppPredictionContextDriverConfig {
    u32 max_connections;
    void *user;
    CoreAppPredictionContextSendFn send;
    CoreAppPredictionContextTickFn next_input_tick;
    CoreAppPredictionContextReadyFn ready;
} CoreAppPredictionContextDriverConfig;

typedef struct CoreAppPredictionContextDriver CoreAppPredictionContextDriver;
typedef struct CoreAppPredictionContextDriverStats {
    u64 published;
    u64 sent;
    u64 send_failed;
    u64 rejected;
    u64 pending;
} CoreAppPredictionContextDriverStats;

CoreAppPredictionContextDriver *core_app_prediction_context_driver_create(
    const CoreAppPredictionContextDriverConfig *config);
void core_app_prediction_context_driver_destroy(CoreAppPredictionContextDriver *driver);
bool core_app_prediction_context_driver_open(CoreAppPredictionContextDriver *driver,
                                             u64 connection);
bool core_app_prediction_context_driver_publish(
    CoreAppPredictionContextDriver *driver, const PhysicsWorld *physics, u64 level_generation);
void core_app_prediction_context_driver_close(CoreAppPredictionContextDriver *driver,
                                              u64 connection);
void core_app_prediction_context_driver_reset(CoreAppPredictionContextDriver *driver,
                                              u64 level_generation);
void core_app_prediction_context_driver_stats(
    const CoreAppPredictionContextDriver *driver,
    CoreAppPredictionContextDriverStats *out);
```

`CoreAppNetworkHooks` 追加：

```c
void (*prediction_context)(void *user, u32 tick, u64 level_generation,
                           const PhysicsWorld *physics);
void (*prediction_context_unbind)(void *user, u64 level_generation);
```

- [x] **Step 1: 写每连接 tick、revision 和重试 RED**

测试驱动使用真实 `PhysicsWorld` 和记录回调，不用伪造网络成功。建立两个连接，A 的下一输入 tick 为 4，B 为 9；同一物理内容必须共享 revision，但两个 BRCC 的 effective tick 分别为 4/9。

覆盖：未认证/未就绪不发送；初始 revision 1；相同内容不重复；真实墙变化递增 revision；A OVERLOAD 不阻断 B；A 的 pending 字节在成功前逐字节不变；另一连接推进输入 tick 不改写 A；close 清理；level 改变清旧 pending；revision 溢出停止并计错。

`core_app_net_transport` 新增真实回调测试，确认 transport 使用当前 `PhysicsWorld`，而不是独立 fixture 中的另一份状态。`test_core_app_runtime` 验证 hooks 缺省时不产生调用，配对 level-user hooks 不变；新 publish/unbind 半对配置必须在创建 trace 前按既有非法配置路径拒绝（`BREAK_RUNTIME_FAILED`、进程退出 2）。

- [x] **Step 2: 运行 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_core_app_prediction_context
ctest --test-dir build-baseline --output-on-failure -R '^test_core_app_prediction_context$'
```

Expected: 首次缺头/目标；桩实现下两连接 tick 与 OVERLOAD 原字节断言失败。

- [x] **Step 3: 实现驱动并接生产生命周期**

驱动为每连接保存 pending 标志、固定 `PHYSICS_REPLAY_CONTEXT_MAX_BYTES` 缓冲、实际尺寸、sent revision 和有效状态。先发 pending；OVERLOAD 保留原字节，OK 后才清 pending/记账。只有新 revision 才创建首发；首发保存该连接自己的 next_input_tick。未发送 pending 不得被新 tick 改写，close 才能取消。

每次 publish 用 Task 1 的真实 fingerprint 检查内容变化；revision 初始为 1、变化时递增，加法溢出拒绝。level 变化清所有 pending/sent 状态，从新 revision 开始。驱动统计只计真实发送和错误，不把 pending 当 sent。

`app_network_publish()` 在 level-users 组合且回调非 NULL 时，以当前 `level->physics` 调用 `prediction_context`。transport 创建/销毁驱动，回调用真实 reactor send 和 prediction inbox 的下一 tick；只在 transport 适配器把 `BreakNetSendResult` 映射为驱动自己的 send result，驱动库不依赖网络类型。关闭时按 connection 清理。`app_destroy_level()` 在旧对象销毁前调用 `prediction_context_unbind`，执行 `core_app_prediction_context_driver_reset()`；publish/unbind 半对配置在 runtime 校验中拒绝。无 level-users 不创建驱动、不输出新 trace。

CMake 在 `ENGINE_BUILD_TESTS` 之外创建正式 `core_app_prediction_context` 静态库，只链接 `m`，不把 engine 或 Snowflake 变成其公共依赖；测试可执行目标仍只在测试作用域注册。`core_app` 经既有 engine 获得 Task 1 的 codec；`test_core_app_net_transport` 和驱动测试的现有直接源码清单补 `src/physics/physics_replay_context.c`，与新库一起解析引用。驱动测试同时直接使用现有 `physics.c`、`bvh.c`、`math.c` 和 `log.c`。新增测试 target 不需要 Snowflake，但使用真实物理与回调驱动。

- [x] **Step 4: 验证生产回调与默认回归**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_prediction_context|test_core_app_runtime|test_core_app_net_transport|test_core_app_network|test_physics_replay_context)$'
```

Expected: 5/5 PASS。临时改写 pending tick、让未认证连接发布或忽略 revision 溢出均须判红。更新 `core_app_integration.md` 的所有权与回调顺序。

- [x] **Step 5: 提交**

```bash
git add engine/apps/core_app/core_app_prediction_context.{h,c} \
  engine/tests/test_core_app_prediction_context.c \
  engine/apps/core_app/core_app.{h,c} \
  engine/apps/core_app/core_app_net_transport.{c,h} engine/CMakeLists.txt \
  engine/tests/test_core_app_net_transport.c engine/tests/test_core_app_runtime.c \
  docs/design/core_app_integration.md docs/design/client_prediction.md \
  docs/Implementation_Status.md docs/superpowers/plans/2026-12-09-prediction-replay-context.md
git commit -m "core_app: publish collision contexts per authenticated connection"
```

---

### Task 4: 真实 Snowflake 上下文闭环

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_network.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`
- Create: `engine/tests/data/core_app_prediction_context.scenario`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/client_prediction.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 2 的 history/world 和 Task 3 的生产发布。
- Produces: `test_core_app_network_prediction_context`；不改变旧场景语义。

- [x] **Step 1: 注册真实场景并写进程 RED**

新增客户端模式 `prediction-context`，服务器沿用真实 `--network --world-replication --prediction --level-users` 参数、既有证书/PSK 和 scenario，不增加测试专用服务器状态修改选项。

客户端必须：

1. 经 TLS/AUTH-v2、welcome 和真实 snapshot 建立当前 level/session。
2. 处理 `0x4022`，严格 decode 后 append 到 Task 2 历史；收到包时不得应用。
3. 等真实动态墙或载具状态变化，取得至少两个 revision。
4. 仅在显式选择对应输入 tick 后调用 `world_apply`，验证地面和变化后的真实 body/过滤/generation；先选择旧 tick 时仍需可用旧前驱。
5. 重连后获得新 session，先收新上下文，再证明保存的旧 revision 不会覆盖它。
6. 输出 messages、applied、latest_revision、session_changes、protocol_errors 和 stale_rejected；任一未实际发生即失败。

在 `test_core_app_network.cmake` 加 MODE=prediction-context 的真实服务端/客户端命令、离线对照和统计检查。CTest 注册 `test_core_app_network_prediction_context`，labels 为 `network;snowflake;core_app;prediction`。

先在旧客户端运行，Expected: 不识别 0x4022 或没有上下文断言，真实 RED；不能因无该模式而 SKIP。

- [x] **Step 2: 实现接收、显式选择和生命周期复位**

把 0x4022 处理放进现有客户端收包分发，所有等待循环不得因忽略它而丢消息。新增上下文状态只在该模式创建/销毁。处理 BRCC 时调用真实 `history_append()`，不直接改 `PhysicsWorld`。

只有测试明确选择一个输入 tick 后，才调用 `history_select()` 和 `world_apply()`。比较真实 body 的槽、generation、shape、位置和过滤，禁止只比较 fingerprint。欢迎信息标识新 session；重连复位历史，但旧 revision 包必须仍被识别为陈旧，不能覆盖新状态。

CMake 给 `test_core_app_net_client` 的现有直接源码清单追加 `src/physics/physics_replay_context.c`，利用已有 `physics.c`、`bvh.c`、`math.c` 和日志，不新增 engine 主库链接。

- [x] **Step 3: 运行真实 GREEN 与负向变异**

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_prediction_context|test_core_app_network_world_level_users|test_core_app_network_prediction|test_core_app_network_combat)$'
```

Expected: 4/4 PASS，真实至少两个 revision、显式 apply、重连和 stale 拒绝均发生，protocol_errors=0，离线 trace 一致。临时移除变化检测或允许收包即应用必须判红；恢复后通过。

在 macOS Snowflake CI 的同一选择式加入新场景，注册/执行计数由 25 调为 **26**。`test_ci_execution_semantics` 先要求该场景存在并观察旧 workflow RED，再修改 workflow 取得 GREEN；不改变凭证 UNAVAILABLE 规则。

- [x] **Step 4: 文档和提交**

在 `online_session_network.md`、`runtime_network.md` 记录实际计数、时序和“预测尚未启用”的边界。提交：

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt \
  engine/tests/test_ci_execution_semantics.cmake .github/workflows/ci.yml \
  engine/tests/data/core_app_prediction_context.scenario \
  docs/design/online_session_network.md docs/design/runtime_network.md \
  docs/design/core_app_integration.md docs/design/client_prediction.md \
  docs/Implementation_Status.md docs/superpowers/plans/2026-12-09-prediction-replay-context.md
git commit -m "test(core_app): verify replay collision context over Snowflake"
```

---

### Task 5: fuzz、sanitizer、评审、完整回归与远端交付

**Files:**
- Create: `engine/tests/fuzz_physics_replay_context.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `docs/superpowers/specs/2026-12-09-prediction-replay-context-design.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`
- Modify: 本计划中已完成步骤的复选框

**Interfaces:**
- Consumes: 前四项全部产物。
- Produces: 可重复 fuzz、sanitizer、全量与远端状态证据；不是角色预测完成证明。

- [ ] **Step 1: 先建立 fuzz 不变量并注册 RED**

`fuzz_physics_replay_context --seed N --iterations N` 从地面、墙、sphere、capsule、parked body 的 canonical 上下文做位翻转、截断、插入、删除、保留位、shape、revision、tick、指纹和非有限浮点变异。

接受时必须能 decode，且重新 encode 与输入逐字节相同；拒绝时 frame 清零。history_append 不得因畸形输入改历史，FULL 不得覆盖未确认项，select 不得使用未来 tick。先以接受尾随的临时实现确认 fuzz RED，再恢复严格解码。

在三个现有 CI fuzz 构建列表和 `test_ci_execution_semantics` 的显式构建合同中加入 `fuzz_physics_replay_context`。先让合同因缺目标 RED，再加入 workflow。CTest 注册 `fuzz_physics_replay_context_smoke`，目标仍是 EXCLUDE_FROM_ALL，最终必须显式构建。

- [ ] **Step 2: 运行普通、ASan+UBSan、TSan 和 fuzz**

构建当前工作树全部目标及所有已注册 fuzz，至少显式包含新目标。运行新 focused、真实上下文、既有 prediction/level-users/combat/transport，再运行：

```bash
./build-baseline/fuzz_physics_replay_context --seed 97 --iterations 2000
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
```

在 `build-combat-asan` 中重建新物理/驱动目标、真实 `core_app`/客户端和 transport，运行新增 focused 与真实上下文场景，设置 `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1`。在 `build-combat-tsan` 运行纯物理/历史和 transport 集，真实 Lua/core_app 进程仍不写成 TSan 通过。记录实际数量，不能预先填写 PASS。

- [ ] **Step 3: 规格符合性与代码质量评审**

调用 `superpowers:requesting-code-review`。评审必须覆盖全部字段、历史前驱保留、revision/tick 对应、原子替换、每连接 pending、生命周期、真实回路和默认回归。Critical/Important 先补 RED 再修复；修复后重跑本任务全部验证。Minor 的已知行为差异不得静默留成“完全一致”声明。

- [ ] **Step 4: 最终完整回归与最终 HEAD archive**

更新全部文档后执行：

```bash
cmake --build build-baseline --parallel 3
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
git diff --check
git status --short --branch
```

如果没有新增其他注册项，本计划新增四个 CTest（物理、驱动、真实回路、fuzz），当前 638 项应变更为 **642 项**；以实际 `ctest -N` 为准，不把预期写成实测。既有四个条件 skip 逐项记录，不得有意外 Not Run。

提交剩余 fuzz/文档后，在最终 HEAD 上重跑：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS。archive 使用 HEAD，不能以未提交文件冒充最终源码。

- [ ] **Step 5: 推送并保存真实远端状态**

```bash
git log --oneline origin/master..HEAD
git diff --stat origin/master..HEAD
git push origin cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
```

当前 PAT 已知不能创建 PR 或 dispatch Actions。如果仍返回 403，记录权限边界和空 run 列表，不绕过权限、不直接推 master、不把 CI 写成通过。若权限已变化，则按实际 run/job 逐项验收，失败必须定位并修复。

文档记录远端 HEAD、真实 CI/Windows/Proton 状态及 NOT RUN 边界。保留工作树，不自动合并。完成本前置后，才为 `2026-12-09-core-app-physical-prediction-design.md` 编写独立实施计划；完整目标保持 active。

## 计划自审记录

- 规格 §4 的固定头、181 字节字段、5840 上限、指纹和 39/36 registry 由 Task 1 覆盖。
- 规格 §5 的历史选择、同 tick 修订、重复、满容量、安全裁剪、活动/spare 原子性由 Task 2 覆盖。
- 规格 §6 的每连接 effective tick、不可变重试、revision、level 与真实 CoreAppThread 由 Task 3/4 覆盖。
- 后续 tick-aware 回调只在规格中保留要求，本计划不提前添加未使用 API。
- TDD RED/GREEN、变异、真实 Snowflake、fuzz、sanitizer、完整回归、最终 HEAD archive、评审与远端权限均有明确执行步骤。
- 本前置不等于角色预测、共享 CoreLevel.world、完整生产客户端或全模块 CryENGINE parity 已完成。
