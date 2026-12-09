# Core App Physical Character Prediction Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 `--network --world-replication --prediction --level-users` 的独立客户端用真实 `CharacterController` 即时预测、接受权威校正并回滚重放未确认输入，而不是继续用 24 字节整数物体代替角色。

**Architecture:** 新增独立 `core_app_character_prediction` C11 模块，负责 76 字节 BRLC 状态与“输入 tick → BRCC 碰撞上下文 → character_update”的适配。通用 `BreakPrediction` 增加向后兼容的 tick-aware 回调；服务端只确认已在 CoreAppThread 实际消费的角色输入。独立客户端继续使用固定 Snowflake、TLS/AUTH-v2、BRPI/BRPS 与 BRCC，不增加测试专用服务器状态修改选项。

**Tech Stack:** C11、现有 `BreakPrediction`/`BreakPredictionSession`、`CharacterController`、`PhysicsReplayContextHistory/World`、`break_kernel_move_wish`、Snowflake pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang ASan+UBSan、GCC TSan。

## Global Constraints

- 规格唯一来源为 `docs/superpowers/specs/2026-12-09-core-app-physical-prediction-design.md`；本计划把该规格转成 TDD 步骤，不宣称角色预测已经实现。
- BRLC 状态精确为 **76 字节**。旧普通 prediction 的 24 字节整数状态、输入、快照、统计和 golden 不变；旧测试不得删断言或扩大排除列表。
- 服务端权威。网络输入只能排队，只有 `core_app_level_users_apply()` 在 CoreAppThread 成功后才能确认对应 prediction tick。不得发送仅入队但未执行的状态。
- 不修改 Snowflake，不把网络 worker 指向 `CoreLevel.world` 或 `PhysicsWorld`；这些指针只在既有 CoreAppThread 回调调用期间借用。
- BRPI 输入批次和 BRPS 外层版本保持 1。BRLC 的 magic/version 校验角色状态本身，不新增消息 id。
- 所有内存、输入队列、上下文历史均有界。不得通过关闭墙/载具/过滤、硬编码校正计数或添加服务器篡改开关取得通过。
- 沿用当前 worktree 与 `cryengine-behavior-parity` 分支。每任务独立 RED→GREEN、复审和提交；不直接推 master、不自动合并。
- 本切片不关闭完整 CryENGINE parity，不包含完整生产客户端、通用多 World 合并、完整多人战斗、跨机或公网验收。

## 文件结构与依赖

- `engine/apps/core_app/core_app_character_prediction.{h,c}`：BRLC codec、真实角色 tick 步进；不持有网络连接，不创建 worker。
- `engine/tests/test_core_app_character_prediction.c`：独立 golden、真实物理步进、错误上下文和失败原子性。
- `engine/src/network/break_prediction.{h,c}`：可选 `step_tick`；旧 `step` 行为完全保留。
- `engine/src/network/break_prediction_session.{h,c}`：显式提交 tick 的 BRPS 发送入口；旧入口仍是 inbox-last-tick 包装。
- `engine/apps/core_app/core_app.{h,c}`：只追加现有网络上的只读角色提交回调，不改变固定的八个 runtime 源文件。
- `engine/apps/core_app/core_app_net_transport.c`：输入 tick 与排队字节并行保存，提交后生成 BRLC，close/reset 清除。
- `engine/tests/test_core_app_net_client.c`：共享角色预测客户端辅助函数，迁移现有 level-users 客户端并加入真实校正场景。
- `engine/tests/fuzz_core_app_character_prediction.c`：确定性 BRLC 变异与 canonical 不变量。
- `engine/CMakeLists.txt`、公共 C++20 头测试、CI 和现状文档随所属任务更新。

---

### Task 1: 严格的 76 字节 BRLC 角色状态 codec

**Files:**
- Create: `engine/apps/core_app/core_app_character_prediction.h`
- Create: `engine/apps/core_app/core_app_character_prediction.c`
- Create: `engine/tests/test_core_app_character_prediction.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: `CharacterController`、`PhysicsBodyHandle`、现有 C11 类型。
- Produces: 后续所有任务共用的状态类型与 encode/decode；本任务不接网络或预测器。

```c
#define CORE_APP_CHARACTER_PREDICTION_STATE_BYTES 76u

typedef struct CoreAppCharacterPredictionState {
    CharacterController character;
    u64 collision_context_fingerprint;
} CoreAppCharacterPredictionState;

bool core_app_character_prediction_encode(
    const CoreAppCharacterPredictionState *state, u8 *out, usize capacity);
bool core_app_character_prediction_decode(
    const u8 *data, usize size, CoreAppCharacterPredictionState *out);
```

- [x] **Step 1: 写独立 golden 与失败原子性 RED**

创建 `CharacterController`，覆盖位置、速度、半径、高度、slope/step、grounded/jump、支撑 index/generation、过滤和 fingerprint。预期数组由测试自己的 little-endian helper 填字段，不能调用生产 encode 生成 golden：

```c
static void reference_u32(u8 *out, usize offset, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[offset + i] = (u8)(value >> (8u * i));
}
static void reference_u64(u8 *out, usize offset, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) out[offset + i] = (u8)(value >> (8u * i));
}
static void reference_f32(u8 *out, usize offset, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    reference_u32(out, offset, bits);
}
static void reference_vec3(u8 *out, Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) reference_f32(out + 4u * i, value.e[i]);
}

TEST(character_state_matches_independent_76_byte_golden) {
    CoreAppCharacterPredictionState state;
    memset(&state, 0, sizeof(state));
    state.character = character_create(vec3(1,2,3), 0.4f, 2.0f);
    state.character.velocity = vec3(4,5,6);
    state.character.slope_limit = 0.7f;
    state.character.step_height = 0.3f;
    state.character.grounded = true;
    state.character.jump_requested = true;
    state.character.ground_body = (PhysicsBodyHandle){11u, 12u};
    state.character.collision_layer = 2u;
    state.character.collision_mask = 16u;
    state.collision_context_fingerprint = UINT64_C(0x0102030405060708);
    u8 expected[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    memset(expected, 0, sizeof(expected));
    memcpy(expected, "BRLC", 4u);
    expected[4] = 1u;
    reference_vec3(expected + 8u, state.character.position);
    reference_vec3(expected + 20u, state.character.velocity);
    reference_f32(expected + 32u, state.character.radius);
    reference_f32(expected + 36u, state.character.height);
    reference_f32(expected + 40u, state.character.slope_limit);
    reference_f32(expected + 44u, state.character.step_height);
    expected[48] = 1u;
    expected[49] = 1u;
    reference_u32(expected + 52u, 11u);
    reference_u32(expected + 56u, 12u);
    reference_u32(expected + 60u, 2u);
    reference_u32(expected + 64u, 16u);
    reference_u64(expected + 68u, state.collision_context_fingerprint);
    u8 actual[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    ASSERT_TRUE(core_app_character_prediction_encode(&state, actual, sizeof(actual)));
    ASSERT_TRUE(memcmp(actual, expected, sizeof(expected)) == 0);
    CoreAppCharacterPredictionState decoded;
    ASSERT_TRUE(core_app_character_prediction_decode(actual, sizeof(actual), &decoded));
    ASSERT_EQ(decoded.collision_context_fingerprint, state.collision_context_fingerprint);
    ASSERT_EQ(decoded.character.ground_body.index, 11u);
    ASSERT_EQ(decoded.character.ground_body.generation, 12u);
    ASSERT_TRUE(decoded.character.grounded);
    ASSERT_TRUE(decoded.character.jump_requested);
}
```

同一文件覆盖每个截断长度、一个尾随字节、错误 magic/version、非 0/1 布尔、非零保留位、非有限浮点、非正半径/高度、无效支撑句柄和输出清零。编码短缓冲/非法输入不得修改调用方 sentinel。

- [x] **Step 2: 构建并取得缺接口 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_core_app_character_prediction
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_character_prediction$'
```

Expected: 首次缺头/目标；失败桩下 golden 和非法输入行为失败，不把“找不到目标”记作行为 RED。

- [x] **Step 3: 实现最小严格 codec**

按规格偏移逐字节读写，不复制结构体 padding。decode 先清零输出，在局部状态中完成全部检查后一次提交；encode 使用 76 字节 scratch，全部校验成功后 `memcpy()`。半径和高度必须有限且大于零，其余浮点必须有限；支撑只能精确为 `PHYSICS_BODY_HANDLE_INVALID`，或 index 不为 `UINT32_MAX` 且 generation 非零。布尔编码固定为 0/1，保留字节固定为零。

- [x] **Step 4: GREEN、回归和提交**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_character_prediction test_public_api_cpp20
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_character_prediction|test_public_api_cpp20|test_repo_naming_contract)$'
git add engine/apps/core_app/core_app_character_prediction.{h,c} \
  engine/tests/test_core_app_character_prediction.c engine/CMakeLists.txt \
  engine/tests/test_public_api_cpp20.cpp
git commit -m "core_app: add canonical character prediction state"
```

Expected: 3/3 CTest PASS；临时接受尾随或省略输出清零必须判红。

---

### Task 2: `BreakPrediction` 的 tick-aware 步进兼容接口

**Files:**
- Modify: `engine/src/network/break_prediction.h`
- Modify: `engine/src/network/break_prediction.c`
- Modify: `engine/tests/test_break_prediction.c`
- Modify: `engine/tests/test_public_api_cpp20.cpp`

**Interfaces:**
- Consumes: Task 1 不需要网络；本任务只扩展现有通用预测器。
- Produces: `BreakPredictionStepTickFn` 和 `BreakPredictionConfig.step_tick`，供 Task 3 的角色适配器使用。

```c
typedef bool (*BreakPredictionStepTickFn)(void *user, u64 tick,
                                          const void *state, const void *input,
                                          void *out_state);
/* BreakPredictionConfig 末尾追加；NULL 保留旧 step。 */
BreakPredictionStepTickFn step_tick;
```

- [x] **Step 1: 写实际 tick 传递与旧路径兼容 RED**

```c
typedef struct TickLog {
    u64 ticks[8];
    u32 count;
} TickLog;

static bool tick_log_step(void *user, u64 tick, const void *state,
                          const void *input, void *out_state) {
    TickLog *log = (TickLog *)user;
    if (log->count >= 8u) return false;
    log->ticks[log->count++] = tick;
    *(u32 *)out_state = *(const u32 *)state + *(const u32 *)input;
    return true;
}

TEST(tick_aware_step_receives_apply_and_replay_ticks) {
    TickLog log;
    memset(&log, 0, sizeof(log));
    u32 initial = 0u;
    BreakPredictionConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = sizeof(u32);
    cfg.input_size = sizeof(u32);
    cfg.capacity = 8u;
    cfg.step_tick = tick_log_step;
    cfg.user = &log;
    cfg.initial_tick = 6u;
    cfg.initial_state = &initial;
    BreakPrediction *prediction = NULL;
    ASSERT_EQ(break_prediction_create(&cfg, &prediction), BREAK_PREDICTION_OK);
    u32 input = 1u;
    ASSERT_EQ(break_prediction_apply_input(prediction, 7u, &input), BREAK_PREDICTION_OK);
    input = 2u;
    ASSERT_EQ(break_prediction_apply_input(prediction, 8u, &input), BREAK_PREDICTION_OK);
    BreakPredictionReconcile report;
    ASSERT_EQ(break_prediction_reconcile(prediction, 7u, &initial, &report),
              BREAK_PREDICTION_OK);
    ASSERT_TRUE(report.mispredicted);
    ASSERT_EQ(report.replayed, 1u);
    ASSERT_EQ(log.count, 3u);
    ASSERT_EQ(log.ticks[0], 7u);
    ASSERT_EQ(log.ticks[1], 8u);
    ASSERT_EQ(log.ticks[2], 8u);
    ASSERT_EQ(*(const u32 *)break_prediction_predicted_state(prediction), 2u);
    break_prediction_destroy(prediction);
}
```

`tick_log_step` 记录实际 tick，把当前 `u32 state` 与 `u32 input` 相加并完整写输出。另写 replay 失败用例：tick-aware 回调拒绝时必须返回 `BREAK_PREDICTION_FAILED`，confirmed/predicted 状态及 pending 均不变。现有全部旧 `step` 用例必须原样通过；`step` 与 `step_tick` 同时为 NULL 仍 INVALID。

- [x] **Step 2: 运行 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_break_prediction
ctest --test-dir build-baseline --output-on-failure -R '^test_break_prediction$'
```

Expected: 新字段/回调首次编译失败；失败桩下 tick 序列或失败原子性断言失败。

- [x] **Step 3: 实现统一内部 dispatch**

在 `BreakPrediction` 保存两个回调，用唯一内部 helper 选择 `step_tick` 或旧 `step`。`apply_input()` 传其显式 tick；reconcile 的第 `i` 个 pending 输入传 `confirmed_tick + i + 1`，不能传快照 tick 给每个输入。保留现有 scratch-ring 提交顺序和失败原子性，不改变 resync/stale 语义。

- [x] **Step 4: 验证兼容并提交**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_prediction test_break_prediction_wire test_break_prediction_world \
  test_break_prediction_session test_public_api_cpp20
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_prediction|test_break_prediction_wire|test_break_prediction_world|test_break_prediction_session|test_public_api_cpp20)$'
git add engine/src/network/break_prediction.{h,c} \
  engine/tests/test_break_prediction.c engine/tests/test_public_api_cpp20.cpp
git commit -m "network: pass input ticks through prediction replay"
```

Expected: 5/5 PASS；把 replay 全传快照 tick 的变异必须判红。

---

### Task 3: 按输入 tick 选择真实碰撞上下文的角色步进

**Files:**
- Modify: `engine/apps/core_app/core_app_character_prediction.{h,c}`
- Modify: `engine/tests/test_core_app_character_prediction.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 codec、Task 2 `step_tick`、已交付 BRCC history/world、`break_kernel_move_wish()`。
- Produces: 可装入 `BreakPredictionConfig.step_tick` 的真实角色步进。

```c
typedef struct CoreAppCharacterPredictionStepContext {
    PhysicsReplayContextHistory *history;
    PhysicsReplayContextWorld *world;
    u64 level_generation;
} CoreAppCharacterPredictionStepContext;

bool core_app_character_prediction_step_tick(void *user, u64 tick,
                                             const void *state, const void *input,
                                             void *out_state);
```

- [x] **Step 1: 写真实物理对照和错误上下文 RED**

构造真实地面和墙，分别在 tick 1/revision 1 与 tick 2/revision 2 保存 BRCC；第二次保存前 park 墙。用相同初始角色和输入分别调用生产 `step_tick` 与直接 `break_kernel_move_wish()` + `character_update()`，比较位置、速度、几何、grounded/jump、ground body、过滤和输出 fingerprint。第二 tick 必须实际选择第二个碰撞上下文。

```c
static PhysicsReplayContextResult append_context(
    PhysicsReplayContextHistory *history, const PhysicsWorld *world,
    u64 level, u64 tick, u64 revision) {
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = physics_replay_context_encode(world, level, tick, revision,
                                               encoded, sizeof(encoded));
    if (size == 0u) return PHYSICS_REPLAY_CONTEXT_INVALID;
    return physics_replay_context_history_append(history, encoded, size);
}

TEST(character_step_uses_the_context_of_the_actual_input_tick) {
    PhysicsWorld *authoritative = physics_world_create(3u);
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    PhysicsReplayContextWorld *replay_world = physics_replay_context_world_create(3u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(replay_world);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        authoritative, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    PhysicsBodyHandle wall = physics_body_create(
        authoritative, vec3(0,0.5f,1), vec3(1,1,0.25f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    CharacterController initial_character = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    u64 initial_fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &initial_fingerprint));
    ASSERT_EQ(append_context(history, authoritative, 3u, 1u, 1u),
              PHYSICS_REPLAY_CONTEXT_OK);

    BreakKernelMoveInput move;
    BreakKernelMoveOutput move_output;
    memset(&move, 0, sizeof(move));
    move.forward = 1.0f;
    CharacterController directly_stepped_character = initial_character;
    ASSERT_EQ(break_kernel_move_wish(&move, &move_output), BREAK_KERNEL_OK);
    character_update(&directly_stepped_character, authoritative, CORE_APP_FIXED_DT,
                     move_output.wish, false);
    CharacterController direct_first = directly_stepped_character;

    physics_body_park(authoritative, wall);
    u64 changed_fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &changed_fingerprint));
    ASSERT_EQ(append_context(history, authoritative, 3u, 2u, 2u),
              PHYSICS_REPLAY_CONTEXT_OK);
    character_update(&directly_stepped_character, authoritative, CORE_APP_FIXED_DT,
                     move_output.wish, false);

    CoreAppCharacterPredictionStepContext context = {history, replay_world, 3u};
    CoreAppCharacterPredictionState input_state = {initial_character, initial_fingerprint};
    CoreAppCharacterPredictionState first;
    CoreAppCharacterPredictionState second;
    u8 initial_encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u8 input[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    input[4] = 8u;
    ASSERT_TRUE(core_app_character_prediction_encode(
        &input_state, initial_encoded, sizeof(initial_encoded)));
    ASSERT_TRUE(core_app_character_prediction_step_tick(
        &context, 1u, initial_encoded, input, encoded));
    ASSERT_TRUE(core_app_character_prediction_decode(encoded, sizeof(encoded), &first));
    ASSERT_EQ(first.collision_context_fingerprint, initial_fingerprint);
    ASSERT_TRUE(memcmp(&first.character.position, &direct_first.position, sizeof(Vec3)) == 0);
    ASSERT_TRUE(core_app_character_prediction_step_tick(
        &context, 2u, encoded, input, encoded));
    ASSERT_TRUE(core_app_character_prediction_decode(encoded, sizeof(encoded), &second));
    ASSERT_EQ(second.collision_context_fingerprint, changed_fingerprint);
    ASSERT_TRUE(memcmp(&second.character.position,
                       &directly_stepped_character.position, sizeof(Vec3)) == 0);
    ASSERT_TRUE(memcmp(&second.character.velocity,
                       &directly_stepped_character.velocity, sizeof(Vec3)) == 0);
    ASSERT_EQ(second.character.grounded, directly_stepped_character.grounded);
    ASSERT_EQ(second.character.ground_body.index, directly_stepped_character.ground_body.index);
    ASSERT_EQ(second.character.ground_body.generation,
              directly_stepped_character.ground_body.generation);
    ASSERT_EQ(second.character.collision_layer, directly_stepped_character.collision_layer);
    ASSERT_EQ(second.character.collision_mask, directly_stepped_character.collision_mask);
    physics_replay_context_world_destroy(replay_world);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(authoritative);
}
```

另覆盖：错误 fingerprint、无历史、旧 level、非法输入/状态、未来 tick 均 false 且输出 sentinel 不变；回放从较新活动上下文回到旧 tick 仍必须使用正确历史，而不是被 world 的 revision 游标误拒绝。

- [x] **Step 2: 运行 RED**

```bash
cmake --build build-baseline --parallel 3 --target test_core_app_character_prediction
ctest --test-dir build-baseline --output-on-failure -R '^test_core_app_character_prediction$'
```

Expected: 缺 `step_tick` 适配接口；失败桩下真实对照或错误上下文断言失败。

- [x] **Step 3: 实现最小步进适配**

顺序固定为：严格 decode 状态与 12 字节输入；校验 ax/ay/az 均在 `+-CORE_APP_PREDICTION_MAX_ACCEL`；按当前 level 和实际 tick `history_select()`。实现时发现状态属于上一输入 tick，不能直接用可能刚变化的当前上下文拒绝它：tick>1 先用 `history_select(tick-1)` 校验状态 fingerprint，tick 1 与首个出生上下文比较；随后选择当前 tick，在已有 active/spare world 上 reset 到该 level 后应用所选项，并在角色步进后重新计算实际 fingerprint。每个步进都重新选择并应用，因而回放旧 tick 不受上一次活动 revision 限制；失败不得提交 `out_state`。

输入仍经真实 `break_kernel_move_wish()`：`strafe=ax/8`、`forward=ay/8`、yaw=0、jump=false，再调用 `character_update(&state.character, physics_replay_context_world_active(context->world), CORE_APP_FIXED_DT, move_output.wish, false)`。输出包含全部更新后角色字段和实际 fingerprint，encode 成功才提交。reset/apply 失败只影响内部可重建 world，不得让 `BreakPrediction` 的 confirmed/predicted 字节或调用方表现状态改变。

CMake 对真实模块与测试复用 `physics_replay_context.c`、`physics.c`、`character.c`、`bvh.c`、`math.c`、`log.c` 和 `break_kernel_move.c`；不链接 engine 主库，不新增第三方依赖。

- [x] **Step 4: GREEN、tick 回放联合回归和提交**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_character_prediction test_break_prediction test_physics_replay_context
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_character_prediction|test_break_prediction|test_physics_replay_context)$'
git add engine/apps/core_app/core_app_character_prediction.{h,c} \
  engine/tests/test_core_app_character_prediction.c engine/CMakeLists.txt
git commit -m "core_app: step predicted characters against replay contexts"
```

Expected: 3/3 PASS；始终选最新上下文、忽略 fingerprint、回放时受当前 revision 限制的变异均须判红。

---

### Task 4: 只确认真实提交的角色输入，并完成服务端生命周期

**Files:**
- Modify: `engine/src/network/break_prediction_session.{h,c}`
- Modify: `engine/tests/test_break_prediction_session.c`
- Modify: `engine/apps/core_app/core_app.{h,c}`
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_runtime.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1/3 角色 codec/步进、现有 input inbox、当前 `CoreLevel.level_users` 和 `physics`。
- Produces: 显式 tick BRPS 发送与生产角色提交回调。

```c
BreakNetSendResult break_prediction_session_send_snapshot_at(
    BreakPredictionSession *session, BreakConnectionKey connection,
    u64 committed_tick, const void *state);

/* CoreAppNetworkHooks 追加；仅调用期间借用，仍在 CoreAppThread。 */
void (*character_prediction)(void *user, u64 level_generation,
                             const CoreAppLevelUsers *users,
                             const PhysicsWorld *physics);
```

- [x] **Step 1: 写 Session 显式 tick 与生产未提交不确认 RED**

Session 测试要求：旧 `send_snapshot()` 字节与之前完全一致；新入口可发送初始 tick 0、可重发同 tick 的不同状态，拒绝超过该连接 inbox-last-tick 的确认、未知连接和 NULL。真实 reactor 出队逐字节检查 BRPS tick/state。

```c
TEST(explicit_snapshot_tick_allows_initial_and_same_tick_updates) {
    Transport transport;
    ASSERT_TRUE(transport_start(&transport));
    Applied applied;
    memset(&applied, 0, sizeof(applied));
    BreakPredictionSessionConfig config = base_config(&applied, transport.reactor);
    BreakPredictionSession *session = break_prediction_session_create(&config);
    BreakSessionManager *manager = authenticated(1u, 0u);
    ASSERT_NOT_NULL(session);
    ASSERT_NOT_NULL(manager);
    ASSERT_TRUE(break_prediction_session_attach(session, manager));
    ASSERT_TRUE(break_prediction_session_open(session, 1u, 1u));
    u8 state[8] = {1u};
    ASSERT_EQ(break_prediction_session_send_snapshot_at(session, 1u, 0u, state),
              BREAK_NET_SEND_OK);
    state[0] = 2u;
    ASSERT_EQ(break_prediction_session_send_snapshot_at(session, 1u, 0u, state),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(break_prediction_session_send_snapshot_at(session, 1u, 1u, state),
              BREAK_NET_SEND_INVALID);
    BreakConnectionKey to = 0u;
    BreakNetOwnedMessage message;
    BreakPredictionSnapshot snapshot;
    memset(&message, 0, sizeof(message));
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &to, &message),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(break_prediction_wire_decode_snapshot(message.data, message.size, 8u, &snapshot),
              BREAK_PREDICTION_OK);
    ASSERT_EQ(snapshot.tick, 0u);
    ASSERT_EQ(snapshot.state[0], 1u);
    break_net_message_release(&message);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &to, &message),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(break_prediction_wire_decode_snapshot(message.data, message.size, 8u, &snapshot),
              BREAK_PREDICTION_OK);
    ASSERT_EQ(snapshot.tick, 0u);
    ASSERT_EQ(snapshot.state[0], 2u);
    break_net_message_release(&message);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &to, &message),
              BREAK_NET_EVENT_EMPTY);
    break_session_manager_destroy(manager);
    break_prediction_session_destroy(session);
    transport_stop(&transport);
}
```

Transport 测试在真实 level-users 配置下认证并打开连接：输入只经 `net_prediction_apply()` 入队时不得发角色快照；`level_user_intents` 实际弹出 tick 后，再以该 slot 的真实 `CharacterController` 调用 `character_prediction` 才发对应 tick。无新输入时角色状态若变化，允许同 tick 再发。队列满时不得让未执行输入被后续确认隐式覆盖：角色路径的 apply 必须在 inbox 推进前返回 false，并保留 `queue_dropped`/失败统计供诊断；更新既有 queue-overflow 测试以检查 backpressure 和无确认，不删除该用例。close、session 替换和 `prediction_context_unbind` 后不得保留旧快照或已提交 tick。

`test_core_app_runtime` 用实际 level tick 验证回调收到当前 level 的 users/physics，且发生在 `core_app_level_users_apply()` 成功之后；不能用只入队事件伪造该回调。

- [x] **Step 2: 运行 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_prediction_session test_core_app_net_transport test_core_app_runtime
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_prediction_session|test_core_app_net_transport|test_core_app_runtime)$'
```

Expected: 缺显式 tick API/回调；失败桩下未提交确认、同 tick 更新或 close/reset 断言失败。

- [x] **Step 3: 实现提交 tick 跟踪和生产回调**

Session 新入口使用共享编码/send helper，旧入口只传 `break_prediction_inbox_last_tick()`。显式 tick 必须 `<= inbox last`，0 合法；不需要同 tick 去重，因为角色状态可能已改变。

Transport 给每个 slot 增加与输入字节队列严格同索引的 tick 队列、`committed_tick`、当前 BRLC 有效标志和最后发送字节。入队时同时保存 tick/字节，弹出时保存实际提交的 tick；未弹出不得确认。队列满时增加 `queue_dropped` 并在角色路径返回 false，使 inbox 不推进且后续批可重试，不能把该输入当作已执行。无输入的 owner tick 保留上次 committed tick。只在角色回调中从该 slot 当前 `CharacterController` 和当前 physics fingerprint 编码 BRLC。

角色模式的 prediction session `state_size=76`，普通模式仍为 24；transport 的 `prediction_bodies` 数组相应扩为每槽 76 字节，最后发送字节也使用 76。旧整数步进不得改写 BRLC，也不得把 BRLC 前 24 字节交给 World 整数组件；level-users 的 World 位置/flags 仍由既有组件 13..16 提供。角色回调成功后才有有效状态；初始真实出生状态可携带 tick 0。发送前比较完整 76 字节，内容变化时同 tick 可发；OVERLOAD 保留原字节和 committed tick。普通 prediction 仍走原 last-tick 过滤与发送路径。

`app_network_publish()` 在既有 `level_user_states` 之后、network tick 之前调用可选角色回调。close/reset 清 tick 队列、committed tick、有效标志与最后发送字节；旧 level/session 的字节不得复用。新正式库目标位于 `ENGINE_BUILD_TESTS` 之外，只有实际网络消费者链接它；离线 runtime 的固定八源列表不变。

- [x] **Step 4: 默认回归、no-tests 和提交**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_break_prediction_session test_core_app_net_transport test_core_app_runtime
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_prediction_session|test_core_app_net_transport|test_core_app_runtime|test_core_app_network_prediction|test_core_app_target_contract)$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
git add engine/src/network/break_prediction_session.{h,c} \
  engine/apps/core_app/core_app.{h,c} \
  engine/apps/core_app/core_app_net_transport.c \
  engine/apps/core_app/core_app_character_prediction.{h,c} \
  engine/tests/test_break_prediction_session.c \
  engine/tests/test_core_app_net_transport.c engine/tests/test_core_app_runtime.c \
  engine/CMakeLists.txt
git commit -m "core_app: confirm predicted characters at their committed input tick"
```

Expected: 5/5 PASS，no-tests 构建成功。仅入队就确认、所有回放共享当前 tick、close 后发送旧状态的变异均须判红。

---

### Task 5: 独立客户端的真实误预测、校正与回放闭环

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_network.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`
- Modify: `docs/design/client_prediction.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: 前四任务和 BRCC 前置的全部真实接口。
- Produces: `test_core_app_network_character_prediction`，以及迁移后的既有 level-users 客户端；不改变普通 prediction 场景。

- [x] **Step 1: 注册真实场景并写 RED**

新增客户端模式 `character-prediction`，服务端沿用真实 `--network --world-replication --prediction --level-users` 和既有证书/PSK，使用现有 `core_app_network_loopback.scenario`。客户端建立有界 BRCC history/world、Task 2 的 76 字节预测器和 Task 3 的 step 回调。

客户端先在尚未处理权威出生状态时，用合法的本机关卡初始假设应用至少两个输入；随后处理真实 BRPS。不得修改服务器状态或强行写报告计数。必须实际观察：

```c
typedef struct CharacterPredictionReport {
    u64 inputs;
    u64 corrections;
    u64 replayed;
    u64 protocol_errors;
    u64 stale_rejected;
    u64 session_changes;
    bool mispredicted;
    bool converged;
} CharacterPredictionReport;

static void require_real_character_replay(const CharacterPredictionReport *report) {
    check(report->mispredicted && report->corrections >= 1u && report->replayed >= 1u,
          "character_prediction_real_rollback_replayed_pending_inputs");
    check(report->protocol_errors == 0u && report->converged,
          "character_prediction_converged_without_server_fixtures");
}
```

报告至少含 `inputs`、`corrections`、`replayed`、`mispredicted`、`protocol_errors`、`stale_rejected`、`session_changes` 和 `converged`。重复校正遵守通用预测器语义；旧 session/level、错误 fingerprint、错误版本/尺寸和其他 slot 必须在调用 reconcile 前拒绝。重连后从该 level 的新出生状态重建预测器，不继承旧 pending。

迁移 `world-level-users` 与既有 `prediction-context` 客户端到同一真实角色辅助层：保留原 World、真实墙/载具、输入确认、显式上下文应用和重连断言，不再把 24 字节整数状态当作这两个组合模式的角色状态。先接受真实 tick 0 出生基线再应用输入；但同 tick 的合法 idle 更新在 pending 输入存在时仍可能产生真实校正，不能强求 corrections=0，必须检查最终与最新服务器状态逐字节一致且 protocol_errors=0。新校正场景用尚未处理出生状态前的本机初始假设产生真实差异。普通 `prediction` 客户端继续使用原 24 字节路径和 golden。

CTest 注册 `test_core_app_network_character_prediction`，labels 为 `network;snowflake;core_app;prediction`。先在未接 BRLC 的客户端取得真实 RED，不得 SKIP。

- [x] **Step 2: 实现共享角色客户端和真实 GREEN**

统一收包分发同时保留 BRCC 与 BRPS，不让任何等待循环静默丢弃。BRPS 先严格 outer decode、BRLC decode、session/level/slot 与碰撞 fingerprint 校验，再调用真正的 `break_prediction_reconcile()`；回放失败保持上一次有效表现并计错误。

初始 tick 0 是合法出生基线。其上下文只允许映射到当前 session/level 的首个、effective tick 1 的初始上下文；非零 tick 必须严格 `history_select()`，不得借用未来项。若初始上下文尚未到齐则 STALE，不修改预测器。真实测试不得靠这一特殊规则掩盖其他 tick 的未来状态。

只有 reconcile 成功后才更新本地表现。后续服务端状态必须与回放后的角色预测一致；另确认联网 trace 与同输入的离线 replay 一致，普通离线对照不被误当成有 level-users 的相同 trace。

- [x] **Step 3: 新旧真实回归与 CI 选择**

```bash
cmake --build build-baseline --parallel 3 --target core_app test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_character_prediction|test_core_app_network_prediction_context|test_core_app_network_world_level_users|test_core_app_network_prediction|test_core_app_network_combat)$'
```

Expected: 5/5 PASS，真实误预测和至少一次 pending 回放实际发生，protocol_errors=0。删除 replay 调用、收到 BRPS 直接覆盖表现、忽略 fingerprint 或不迁移旧 level-users 客户端均须判红。

macOS Snowflake CI 同一选择式加入新场景，注册/执行计数由 **26** 调为 **27**；`test_ci_execution_semantics` 先 RED 后 GREEN，凭证 UNAVAILABLE 规则不变。本地以相同选择式 `ctest -N` 核对实际数量。

- [x] **Step 4: 文档和提交**

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt \
  engine/tests/test_ci_execution_semantics.cmake .github/workflows/ci.yml \
  docs/design/client_prediction.md docs/design/core_app_integration.md \
  docs/design/online_session_network.md docs/design/runtime_network.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "test(core_app): verify physical character correction and replay"
```

Expected: 文档记录真实 correction/replay 数值和仍未覆盖的平台，不把独立客户端写成完整生产客户端。

---

### Task 6: fuzz、独立评审、完整回归与远端交付

**Files:**
- Create: `engine/tests/fuzz_core_app_character_prediction.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `docs/superpowers/specs/2026-12-09-core-app-physical-prediction-design.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`
- Modify: 本计划完成步骤

**Interfaces:**
- Consumes: 前五任务全部产物。
- Produces: 可重复 fuzz、评审、sanitizer、全量、最终 HEAD archive 与真实远端状态。

- [x] **Step 1: 建立 BRLC fuzz 和 CI 构建门禁**

`fuzz_core_app_character_prediction --seed N --iterations N` 从全字段合法 76 字节状态做位翻转、截断、插入、删除、magic/version、布尔/保留位、支撑、过滤、fingerprint 和非有限浮点变异。接受时必须 decode 后重新 encode 逐字节相同；拒绝时输出清零。先以接受尾随的实现确认 fuzz RED，再恢复严格解码。

加入三个现有 CI fuzz 显式构建列表与执行语义合同，先 RED 后 GREEN。CTest 注册 `fuzz_core_app_character_prediction_smoke`，目标 `EXCLUDE_FROM_ALL`，最终必须显式构建。

- [x] **Step 2: 运行 focused、fuzz 和 sanitizer**

```bash
./build-baseline/fuzz_core_app_character_prediction --seed 97 --iterations 2000
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
```

在现有 `build-combat-asan` 重建新 codec/角色/通用 prediction/session/transport、真实 core_app 与客户端，运行全部新旧 focused 和真实场景，设置 `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1`。在 `build-combat-tsan` 运行纯库/预测/历史/session/transport 集；真实 Lua/core_app 进程不写成 TSan 通过。记录实际数量，不预填 PASS。

- [ ] **Step 3: 独立规格与代码评审**

调用 `superpowers:requesting-code-review`。至少检查：76 字节全部字段、step_tick 在 apply/replay 的实际 tick、历史选择、初始 tick 0 的受限基线、失败原子性、提交 tick、同 tick 状态更新、pending 重试、close/level/session、旧客户端迁移、真实 correction/replay 与默认回归。

Critical/Important 必须先补 RED 再修，并重新运行本任务相关验证。Minor 的测试边界或已知行为差异必须记录，不能静默变成“完全一致”。

- [ ] **Step 4: 完整普通回归与最终 HEAD archive**

```bash
cmake --build build-baseline --parallel 3
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
git diff --check
git status --short --branch
```

本计划新增 codec/角色一个 CTest、真实回路一个 CTest、fuzz 一个 CTest；若没有额外注册项，642 应变更为 **645**，但只能以实际 `ctest -N` 为准。逐项记录四个既有条件 skip，不得有意外 Not Run。

提交剩余改动后运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS。archive 必须使用提交后的 HEAD；文档再次改变 HEAD 时，对最终文档 HEAD 重跑这三个合同。

- [ ] **Step 5: 推送并保存真实远端状态**

```bash
git log --oneline origin/master..HEAD
git diff --stat origin/master..HEAD
git push origin cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
```

若 PAT 仍不能创建 PR/dispatch，则记录权限边界和空 run 列表，不绕过权限、不直接推 master。若权限变化则逐项验收 run/job，失败先定位修复。文档记录远端 SHA、真实 CI/Windows/Proton 和 NOT RUN 边界。保留 worktree，不自动合并；本切片完成也不关闭完整 CryENGINE parity。

## 计划自审记录

- 规格 §4 的 76 字节、逐字段 golden、非法输入和输出原子性由 Task 1/6 覆盖。
- 规格 §5 的真实 `character_update()`、逐 tick 碰撞历史、指纹一致和失败不变由 Task 2/3 覆盖；旧 revision 游标不能阻止合法旧 tick 回放。
- 规格 §6 的入队/提交分离、显式 tick、同 tick 更新、关闭与换代由 Task 4 覆盖。
- 规格 §7 的真实 `BreakPrediction`、mispredicted/replayed、成功后更新表现由 Task 5 覆盖。
- 普通 24 字节 prediction 的兼容由 Task 2/4/5 的既有测试共同覆盖；level-users 旧客户端必须迁移而不是留下会失败的 24 字节解码路径。
- 规格 §8 的 fuzz、真实 Snowflake、默认回归、sanitizer、完整 CTest 和最终 HEAD archive 均有明确命令。
- 本计划不包含完整生产客户端、共享 live World 或全模块 CryENGINE parity 的完成声明。
