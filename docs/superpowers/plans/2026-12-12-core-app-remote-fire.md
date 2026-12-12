# core_app Remote Input Fire Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让正式 `core_app --connect` 从真实 scenario 输入和共享 ActionMap 的按下边沿发送 canonical BRCF，并由现有生产服务端继续权威裁决 SHOT/DAMAGE，客户端只读接收。

**Architecture:** 将 kernel action 存储/求值提取为不依赖 World 的 `BreakKernelActionMap`，让原 kernel 与 remote 共用。`CoreAppRemoteInput` 只负责 scenario 游标、事件前后边沿、视图准入、有限请求生命周期和 SHOT 回执关联；`core_app_remote.c` 保留唯一 Snowflake socket/TLS 发送和所有只读 receiver，不创建客户端权威 combat kernel。

**Tech Stack:** C11、CMake/CTest、现有 core_app/ECS/kernel/input、固定 Snowflake socket/TLS、Break BRCF/BRCE canonical codec、现有 test_framework 与 CMake 进程 driver。

规格：`docs/superpowers/specs/2026-12-11-core-app-remote-fire-design.md`。工作目录：`/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote`。计划日期使用当前日期 2026-12-12；规格创建于 2026-12-11。

## Global Constraints

- 基线为 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf`；规格提交 `66362ad0` 已在本地。工作树为 detached linked worktree，不合入 master、不改写历史、不清理其它 worktree。
- 网络直接使用 `/home/timeshift/opensource/snowflake`，固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不复制网络实现，不修改 Snowflake 工作区。
- BRCF/v1 固定 64 字节，不改 wire/id/registry；BRCE、Aspect、BRPJ、World 接收仍只读，客户端绝不本地扣血或判定死亡。
- 仅覆盖受控共享 User/Chaser 的一次生产输入开火；不是通用相机、多人身份、预测、完整 Cry ActionMap 或完整 CryENGINE parity。
- `quit` 必须等待所有已接收 fire 边沿对应的、通过 mirror 校验的 SHOT；仅发送不算接受。`--frames` 仍是 applied World packets 上限，不改成 tick。
- 无 scenario 时保留只读 remote；原 kernel API、离线模拟、默认绑定和已有生产 fire-only 测试语义不变。
- 每个实现任务先获得实际编译/行为 RED，再最小实现 GREEN；不得把未执行的测试、CTest 未注册或故意写错的期望值作为 RED。
- 所有新测试必须实际运行；完整数字、SHA、sanitizer/CI 状态由执行结果填写，不继承旧切片的 663 项结果。
- 每个任务结束后做独立 spec-compliance + quality 评审并提交。最终评审无开放发现、完整验证通过后才普通 fast-forward `origin/cryengine-behavior-parity`；不强推、不自动建 PR。
- 自动模式下不调用 AskUserQuestion。执行使用 `superpowers:subagent-driven-development`，每个 Task 用新 coder 子代理，接口与本计划保持一致；子代理省略 model 参数。

## 文件与依赖结构

- `engine/src/kernel/break_kernel_action_map.c`：纯 action 存储、绑定校验、求值和事件前后 pressed 查询。
- `engine/src/kernel/break_kernel.h`、`break_kernel_internal.h`、`break_kernel.c`、`break_kernel_actions.c`：原公共 API 与 owner 生命周期委托。
- `engine/apps/core_app/core_app_actions.h/.c`：core_app 唯一默认 action 组合、局部覆盖和 scenario 数字事件映射。
- `engine/apps/core_app/scenario.h/.c`、`core_app_input.h/.c`：新输入事件和真实状态应用。
- `engine/apps/core_app/core_app_remote_input.h/.c`：无 socket 的输入调度、视图准入、有限 fire 生命周期与统计。
- `engine/apps/core_app/core_app_remote.h/.c`、`main.c`：配置、所有权、BRCF 发送、SHOT 回执和有界退出。
- `engine/tests/test_break_kernel_actions.c`、`test_core_app_actions.c`、`test_core_app_runtime.c`、`test_core_app_remote_input.c`：组件 RED/GREEN。
- `engine/tests/test_core_app_remote_driver.c`、`test_core_app_remote_peer.c`、`test_core_app_remote_input_fire.cmake`、`test_core_app_remote_launch.cmake`：真实 TLS/AUTH canonical 对端和生产 CLI 回路。
- `engine/tests/data/core_app_remote_fire.scenario`、`core_app_remote_fire.bindings`：正式生产两进程输入与显式局部绑定，不是测试专用产品命令。
- `engine/tests/fuzz_core_app_scenario.c` 及其生成 corpus：新语法的 fuzz/重放合同。
- `engine/CMakeLists.txt`、`.github/workflows/ci.yml`、相关 CMake 合同：目标所有权、测试注册与 CI 选择。

新增 `core_app_input` 静态库只含 `scenario.c`、`core_app_input.c`、`core_app_actions.c`；`core_app_runtime` 移除这三个编译单元并 PUBLIC 链接它，保持消费者行为。`core_app_remote` 和 `core_app_remote_test` 各自编译 `core_app_remote_input.c`，链接 `core_app_input`，不把整个 core_app_runtime/Lua 引入 remote 库。

---

### Task 1: 无 World 的 ActionMap 与共享 core_app 默认绑定

**Files:**
- Create: `engine/src/kernel/break_kernel_action_map.c`
- Create: `engine/apps/core_app/core_app_actions.h`
- Create: `engine/apps/core_app/core_app_actions.c`
- Create: `engine/tests/test_core_app_actions.c`
- Modify: `engine/src/kernel/break_kernel.h`
- Modify: `engine/src/kernel/break_kernel_internal.h`
- Modify: `engine/src/kernel/break_kernel.c`
- Modify: `engine/src/kernel/break_kernel_actions.c`
- Modify: `engine/apps/core_app/core_app_simulation.h:18-29`
- Modify: `engine/apps/core_app/core_app_simulation.c:19-135`
- Modify: `engine/tests/test_break_kernel_actions.c`
- Modify: `engine/CMakeLists.txt:878-910,1992-2024,5800-5820,11070-11090`
- Modify: `engine/tests/test_break_kernel_target_contract.cmake`
- Modify: `engine/tests/test_core_app_naming_contract.cmake:63-88`

**Interfaces:**
- Produces，供 Tasks 2–4 使用：

```c
typedef struct BreakKernelActionMap BreakKernelActionMap;

BreakKernelActionMap *break_kernel_action_map_create(void);
void break_kernel_action_map_destroy(BreakKernelActionMap *map);
BreakKernelError break_kernel_action_map_bind(
    BreakKernelActionMap *map, const BreakKernelActionDesc *actions, u32 count);
BreakKernelError break_kernel_action_map_eval(
    const BreakKernelActionMap *map, const InputState *input,
    BreakKernelActionValue *out, u32 cap);
BreakKernelError break_kernel_action_map_event_pressed(
    const BreakKernelActionMap *map, u32 action_index,
    BreakKernelBindSource source, i32 code, i32 pad,
    const InputState *before, const InputState *after, bool *out_pressed);

BreakKernelError core_app_actions_bind(
    BreakKernelActionMap *map, const InputBindings *override);
BreakKernelError core_app_actions_bind_kernel(
    BreakKernel *kernel, const InputBindings *override);
```

- 原 `break_kernel_bind_actions(BreakKernel *, const BreakKernelActionDesc *, u32)` 与 `break_kernel_eval_actions(BreakKernel *, const InputState *, BreakKernelActionValue *, u32)` 保持签名。
- 将 `CoreAppAction` 九项枚举原样移到 `core_app_actions.h`；`core_app_simulation.h` include 此头以维持既有消费者。该头 include `scenario.h`、`input_bindings.h`、`<platform/input.h>` 和 `<kernel/break_kernel.h>`，不依赖 physics。
- `event_pressed` 初始写 `*out_pressed=false`；只有精确 source/code/pad 绑定在 `before` 非 down、`after` 为状态 3 时为 true。无效 map/index/state/out 返回 INVALID；轴 source 返回 OK/false。

- [ ] **Step 1: 添加独立 map 的真实边沿 RED**

在 `test_break_kernel_actions.c` 增加并注册 `standalone_action_map_requires_a_real_edge`，核心断言为：

```c
BreakKernelActionMap *map = break_kernel_action_map_create();
ASSERT_NOT_NULL(map);
BreakKernelBinding fire_bindings[] = {
    binding(BREAK_KERNEL_BIND_MOUSE_BUTTON, INPUT_MOUSE_LEFT, 0, 1.0f),
    binding(BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_RB, 0, 1.0f)
};
BreakKernelActionDesc desc = {"fire", fire_bindings, 2u};
ASSERT_EQ(break_kernel_action_map_bind(map, &desc, 1u), BREAK_KERNEL_OK);

InputState before, after;
memset(&before, 0, sizeof(before));
after = before;
input_set_key(&after, INPUT_MOUSE_LEFT, true);
bool pressed = false;
ASSERT_EQ(break_kernel_action_map_event_pressed(
              map, 0u, BREAK_KERNEL_BIND_MOUSE_BUTTON, INPUT_MOUSE_LEFT, 0,
              &before, &after, &pressed), BREAK_KERNEL_OK);
ASSERT_TRUE(pressed);

before = after; /* 同 tick 重复 down：before=3，after=3 */
input_set_key(&after, INPUT_MOUSE_LEFT, true);
ASSERT_EQ(break_kernel_action_map_event_pressed(
              map, 0u, BREAK_KERNEL_BIND_MOUSE_BUTTON, INPUT_MOUSE_LEFT, 0,
              &before, &after, &pressed), BREAK_KERNEL_OK);
ASSERT_FALSE(pressed);

/* 其它 action/无关按键即使 after 中 mouse=3 也不能触发。 */
ASSERT_EQ(break_kernel_action_map_event_pressed(
              map, 0u, BREAK_KERNEL_BIND_KEY, 'w', 0,
              &before, &after, &pressed), BREAK_KERNEL_OK);
ASSERT_FALSE(pressed);
break_kernel_action_map_destroy(map);
```

同一测试覆盖 release 后新按下、pad connected=false 拒绝、pad 0 connected=true 且 0→3 接受、轴/越界 action/NULL 输出和默认 `*out_pressed=false`。在 `test_core_app_actions.c` 增加默认映射 RED：用 `core_app_actions_bind(map,NULL)` 后以 InputState 设置 W、鼠标左键和连接的 RB，检查 `CORE_APP_ACTION_FORWARD/FIRE` 的 down/axis；再加载仅覆盖 `fire key f 0 1` 的 InputBindings，确认 mouse-left 不再 down、F down、W 仍保留默认。解析 `input_bindings_default_text()` 并与 NULL 默认求值逐项比较，防止文本默认与共享表漂移。此时就在 CMake 注册 `test_core_app_actions`（测试源 + 现有 break_kernel），使下一步得到真实编译/链接 RED。

- [ ] **Step 2: 构建并运行 RED**

```bash
cmake --build build-baseline --target test_break_kernel_actions test_core_app_actions -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_break_kernel_actions|test_core_app_actions)$'
```

Expected：实际编译或链接因新 map/API 尚未提供而失败，命令真实运行并保留编译器/链接器输出；只有可执行测试实际启动后的断言失败才记为行为 RED。保存日志到 `build-baseline/remote-input-fire/task1-red.log`，不把未运行 RED 写成测试失败证据。

- [ ] **Step 3: 最小实现纯 map 并保持原 kernel 包装**

在 `break_kernel.h` 写入上述公开声明。在 `break_kernel_internal.h` 保留私有 `BreakKernelAction`，并令 opaque map 的内部定义含：

```c
struct BreakKernelActionMap {
    BreakKernelAction actions[BREAK_KERNEL_HARD_MAX_ACTIONS];
    u32 action_count;
};
```

`BreakKernel` 将 `actions[]/action_count` 替换为 `BreakKernelActionMap *action_map`；create 在现有分配序列中创建它，free/destroy 释放它。原 owner 拒绝仍先于纯 map 调用：

```c
BreakKernelError break_kernel_bind_actions(
    BreakKernel *kernel, const BreakKernelActionDesc *actions, u32 count) {
    if (!kernel || (count > 0u && !actions)) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    return break_kernel_action_map_bind(kernel->action_map, actions, count);
}

BreakKernelError break_kernel_eval_actions(
    BreakKernel *kernel, const InputState *input,
    BreakKernelActionValue *out, u32 cap) {
    if (!kernel || !input || (cap > 0u && !out)) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    return break_kernel_action_map_eval(kernel->action_map, input, out, cap);
}
```

把现有 binding_ok、digital_down、binding_axis、事务式 staged copy、名称去重、cap 检查和 axis clamp 移入纯 map 文件，不改变错误码。`event_pressed` 先匹配事件描述，再用 `digital_down(before,binding)==false` 与 after 的 `input_key_pressed()`/`input_pad_button_pressed()`，不得只看 after。

- [ ] **Step 4: 提取共享 core_app action 组合并接入离线 simulation**

`core_app_actions.c` 用 `CORE_APP_ACTION_COUNT` 个 `BreakKernelBinding[BREAK_KERNEL_HARD_MAX_BINDINGS]` 的调用方栈存储构造描述：完整迁移原 `bind_actions()` 的默认 W/S/A/D、pad axes、space、e、mouse-left、RB、F5/F9，以及按 action 名称覆盖逻辑；两个公开 bind 入口共用同一个描述构造 helper，描述只在同步 bind 调用期间使用。

`core_app_simulation_create()` 改为：

```c
if (core_app_actions_bind_kernel(desc->actor_runtime, desc->bindings) != BREAK_KERNEL_OK) {
    return NULL;
}
```

删除 simulation 内旧 key_binding/pad_binding/bind_actions，但保留 `k_action_names`、`core_app_simulation_unknown_action()`、角色和物理职责。不得改变 action 枚举顺序。

- [ ] **Step 5: 更新构建所有权并跑聚焦 GREEN**

`break_kernel` 加入 `src/kernel/break_kernel_action_map.c`；目标合同 foreach 同步加入该源。建立 `core_app_input` 并调整 runtime/remote 依赖，注册 `test_core_app_actions`（include 目录显式含 `engine/src` 和 `engine/apps/core_app`）。`test_core_app_naming_contract.cmake` 必须把旧 runtime 八源精确块改成六源：`core_app.c/core_app_audio.c/core_app_voice.c/core_app_render.c/core_app_checkpoint.c/core_app_simulation.c`，另加 `core_app_input` 三源精确块：`scenario.c/core_app_input.c/core_app_actions.c`，并要求 runtime PUBLIC 链接 `core_app_input`。更新 CMake 中其它 pinned runtime source 列表及命名/CI 合同，不能靠从目标移除合同绕过检查。

```bash
cmake --build build-baseline --target test_break_kernel_actions test_core_app_actions test_core_app_runtime test_input_bindings -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_break_kernel_actions|test_core_app_actions|test_core_app_runtime|test_input_bindings|test_core_app_naming_contract|test_break_kernel_target_contract)$'
```

Expected：全部 PASS；旧 kernel 的 invalid replacement 保持旧绑定，owner/cap/axis/clamp 和离线 intent 不变。运行 `git diff --check`。

- [ ] **Step 6: 独立评审并提交**

派遣一个未参与实现的 coder 做只读 spec/quality 两阶段检查，重点看 World 依赖、失败原子性、owner 顺序、重复 down 和共享默认漂移。修复发现后 scoped 复审；仅提交本任务文件：

```bash
git add engine/src/kernel/break_kernel.h engine/src/kernel/break_kernel_internal.h engine/src/kernel/break_kernel.c engine/src/kernel/break_kernel_actions.c engine/src/kernel/break_kernel_action_map.c engine/apps/core_app/core_app_actions.h engine/apps/core_app/core_app_actions.c engine/apps/core_app/core_app_simulation.h engine/apps/core_app/core_app_simulation.c engine/tests/test_break_kernel_actions.c engine/tests/test_core_app_actions.c engine/tests/test_break_kernel_target_contract.cmake engine/tests/test_core_app_naming_contract.cmake engine/CMakeLists.txt
git commit -m "refactor(input): share standalone action maps"
```

---

### Task 2: scenario 鼠标左键、pad-button 与 fuzz/corpus

**Files:**
- Modify: `engine/apps/core_app/scenario.h:14-58`
- Modify: `engine/apps/core_app/scenario.c:73-99,213-250`
- Modify: `engine/apps/core_app/core_app_input.c:76-108`
- Modify: `engine/tests/test_core_app_runtime.c`
- Modify: `engine/tests/fuzz_core_app_scenario.c`
- Modify: `engine/tests/data/core_app_scenario_corpus/`（仅由既有生成器更新）
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/core_app_integration.md`

**Interfaces:**
- Consumes: Task 1 的 `core_app_input` target 和共享默认表。
- Produces:

```c
typedef enum CoreAppScenarioKeySource {
    CORE_APP_SCENARIO_KEYBOARD = 0,
    CORE_APP_SCENARIO_MOUSE_BUTTON = 1
} CoreAppScenarioKeySource;

/* CoreAppScenarioKind 尾部追加 CORE_APP_SCENARIO_PAD_BUTTON。 */
/* CoreAppScenarioEvent 新增： */
CoreAppScenarioKeySource key_source;
/* PAD_BUTTON 复用 pad、axis 字段中的 pad 与 key_code；button 存在 key_code。 */
```

为避免含义含混，PAD_BUTTON 不使用 `axis` 存 button；button 固定存 `key_code`，pad 存 `pad`，down 存 `key_down`。

- [ ] **Step 1: 写 parser 和真实 InputState RED**

在 `test_core_app_runtime.c` 增加 `scenario_mouse_and_pad_button_reach_input_state`：

```c
static const char text[] =
    "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
    "1 key mouse-left 1\n"
    "1 key mouse-left 0\n"
    "2 pad 0 0 0\n"
    "2 pad-button 0 5 1\n"
    "2 pad-button 0 5 0\n"
    "3 quit\n";
CoreAppScenario scenario = {0};
ASSERT_EQ(core_app_scenario_parse(text, strlen(text), &scenario), CORE_APP_SCENARIO_OK);
ASSERT_EQ(scenario.event_count, 6u);
ASSERT_EQ(scenario.events[0].key_code, INPUT_MOUSE_LEFT);
ASSERT_EQ(scenario.events[0].key_source, CORE_APP_SCENARIO_MOUSE_BUTTON);
ASSERT_EQ(scenario.events[3].kind, CORE_APP_SCENARIO_PAD_BUTTON);
ASSERT_EQ(scenario.events[3].key_code, PAD_BTN_RB);
```

对事件 0/1 在同一 input tick 应用，确认 InputState 最终释放但可通过 Task 3 的事件前后快照观察一次按下。pad-axis 先令 pad 0 connected；单独 PAD-button 不得把 disconnected pad 变 connected。增加参数表：`pad-button 4 0 1`、`0 32 1`、`-1 0 1`、`0 -1 1`、`0 5 2`、缺/多字段、未知 mouse 名全部 INVALID；原 `key w`、`space`、单数字和正式 scenario 仍通过。

- [ ] **Step 2: 构建并运行实际 RED**

```bash
cmake --build build-baseline --target test_core_app_runtime -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^test_core_app_runtime$'
```

Expected：新 enum/字段缺席的编译 RED；提供声明但未实现 parser/apply 时行为 RED。保存 `task2-red.log`。

- [ ] **Step 3: 最小实现 parser 和应用**

KEY 分支先处理精确 `mouse-left`，设置 key_code=300、key_source=MOUSE_BUTTON；否则走原 `key_code()` 且 key_source=KEYBOARD。PAD_BUTTON 用现有 `decimal_u64()` 验证 pad<INPUT_MAX_PADS、button<INPUT_MAX_PAD_BUTTONS、down<=1，并沿用非单调 tick/NUL/超长行/quit 后事件拒绝。

```c
case CORE_APP_SCENARIO_PAD_BUTTON:
    if (event->pad >= INPUT_MAX_PADS || event->key_code < 0 ||
        event->key_code >= INPUT_MAX_PAD_BUTTONS) return BREAK_RUNTIME_INVALID;
    input_set_pad_button(&input->state, (i32)event->pad,
                         event->key_code, event->key_down != 0);
    return BREAK_RUNTIME_OK;
```

不要在这个 case 设置 `connected=true`。Task 3 必须读取 apply 前后状态，不能修改全局 `input_set_key/input_set_pad_button` 的既有状态机来伪造边沿。

- [ ] **Step 4: 扩充 fuzzer 和可重建 corpus**

在 `fuzz_core_app_scenario.c` 的合法文本加入 mouse-left、连接后 pad-button；敌意替换加入上述非法值。`check_accepted()` 除了现有 quit/tick 约束，逐事件检查 KEY source 合法、mouse-left code=300，PAD_BUTTON 的 pad/button/down 范围。`accept-every_command` 和 `accept-same_tick` 覆盖新语法，新增 reject 样本。用同一生成器重建：

```bash
cmake --build build-baseline --target fuzz_core_app_scenario -j3 &&
build-baseline/fuzz_core_app_scenario --emit-corpus engine/tests/data/core_app_scenario_corpus &&
build-baseline/fuzz_core_app_scenario --replay engine/tests/data/core_app_scenario_corpus/*
```

只提交与生成器变更对应的 corpus 差异，检查二进制/控制字节样本不被文本工具改写。

- [ ] **Step 5: 回归、文档和评审提交**

```bash
cmake --build build-baseline --target test_core_app_runtime fuzz_core_app_scenario core_app -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_runtime|test_core_app_network_offline|fuzz_core_app_scenario_smoke|fuzz_core_app_scenario_corpus)$'
```

更新 scenario 文法、输入状态限制和 fuzz 重建说明，不提前声称 remote 已发送。独立 spec/quality 评审后：

```bash
git add engine/apps/core_app/scenario.h engine/apps/core_app/scenario.c engine/apps/core_app/core_app_input.c engine/tests/test_core_app_runtime.c engine/tests/fuzz_core_app_scenario.c engine/tests/data/core_app_scenario_corpus docs/design/input_extended.md docs/design/core_app_integration.md
git commit -m "feat(input): replay mouse and pad buttons in scenarios"
```

---

### Task 3: 无 socket 的 remote 输入、视图和 fire 生命周期

**Files:**
- Create: `engine/apps/core_app/core_app_remote_input.h`
- Create: `engine/apps/core_app/core_app_remote_input.c`
- Create: `engine/tests/test_core_app_remote_input.c`
- Create: `engine/tests/data/core_app_remote_fire.scenario`
- Create: `engine/tests/data/core_app_remote_fire.bindings`
- Create: `engine/tests/data/core_app_remote_fire_single.scenario`
- Create: `engine/tests/data/core_app_remote_fire_edges.scenario`
- Create: `engine/tests/data/core_app_remote_fire_reload.scenario`
- Modify: `engine/apps/core_app/core_app_actions.h`
- Modify: `engine/apps/core_app/core_app_actions.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Tasks 1–2 的全部 map/bind/scenario API。
- Produces，供 Task 4 使用：

```c
typedef struct CoreAppRemoteInput CoreAppRemoteInput;
typedef struct CoreAppRemoteInputStats {
    u64 fire_edges;
    u64 fire_requests_sent;
    u64 fire_shot_acks;
    u64 fire_view_waits;
    u64 fire_pending;
    u32 quit_requested;
} CoreAppRemoteInputStats;

CoreAppRemoteInput *core_app_remote_input_create(
    const char *scenario_path, const char *bindings_path);
void core_app_remote_input_destroy(CoreAppRemoteInput *input);
BreakRuntimeError core_app_remote_input_accept_snapshot(
    CoreAppRemoteInput *input, const CoreAppSnapshot *snapshot);
BreakRuntimeError core_app_remote_input_prepare(
    CoreAppRemoteInput *input, u64 accepted_level,
    u64 presented_level, u64 presented_tick,
    BreakCombatFireRequest *out_request, bool *out_ready);
BreakRuntimeError core_app_remote_input_mark_sent(
    CoreAppRemoteInput *input, const BreakCombatFireRequest *request);
void core_app_remote_input_acknowledge(
    CoreAppRemoteInput *input, const BreakCombatEvent *event);
bool core_app_remote_input_done(const CoreAppRemoteInput *input);
void core_app_remote_input_stats(
    const CoreAppRemoteInput *input, CoreAppRemoteInputStats *out);
```

- `create(NULL,bindings)` 可验证绑定但输入 disabled；`create(NULL,NULL)` 可返回 NULL 表示无输入资源。非 NULL scenario 必须在联网前完成加载、ActionMap 绑定、未知 action 和 remote 非支持命令拒绝。
- `accept_snapshot` 只在 remote 的 CSNP 状态处理成功后调用；首次建立起点，不回放更早的 fire，若更早区间含 quit 只记录退出。之后 frame 必须非零且严格递增，失败不覆盖最近快照。
- `prepare` 只构造请求，不消耗 sequence；`mark_sent` 成功才推进。`acknowledge` 只处理 mirror 已接受的新 SHOT。
- `done` 仅当 scenario enabled、quit 已读、事件游标到尾且没有未确认 fire 项时为 true。

新增 core_app action helper：

```c
BreakRuntimeError core_app_actions_fire_pressed(
    const BreakKernelActionMap *map, const CoreAppScenarioEvent *event,
    const InputState *before, const InputState *after, bool *out_pressed);
```

它把 KEYBOARD/MOUSE_BUTTON 映射到不同 BindSource，把 PAD_BUTTON 映射到 PAD_BUTTON，其它 kind 返回 OK/false；委托 Task 1 的 `event_pressed`，不复制绑定求值。

- [ ] **Step 1: 写纯组件 RED 和正式 fixture**

创建 `test_core_app_remote_input.c`，通过 CMake 注入 `CORE_APP_TEST_DATA_DIR`。创建含上述 API 声明的 `core_app_remote_input.h`，并立即在 CMake 注册 `test_core_app_remote_input`：先只编译测试源，include 为 `engine/src` 和 `engine/apps/core_app`，链接 `core_app_input break_combat m`，使下一步得到真实未定义引用 RED；实现后把 `core_app_remote_input.c` 加入该测试源列表。先定义测试 helper，后续测试都使用这两个确切定义：

```c
static CoreAppSnapshot snapshot_two_actors(u64 level, u64 frame) {
    CoreAppSnapshot snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.schema_hash = core_app_snapshot_schema_hash();
    snapshot.frame_id = frame;
    snapshot.level_generation = level;
    snapshot.entity_count = 2u;
    snapshot.entities[0] = (CoreAppSnapshotEntity){2u, 1u, 0.0f, 1.0f, 0.0f, 1u};
    snapshot.entities[1] = (CoreAppSnapshotEntity){3u, 1u, 0.0f, 1.0f, 4.0f, 2u};
    return snapshot;
}

static BreakCombatEvent shot_event(u64 id, u64 level, u64 transaction) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_COMBAT_EVENT_SHOT;
    event.event_id = id;
    event.level_generation = level;
    event.transaction = transaction;
    event.source = 4294967297u;
    event.weapon_id = 1u;
    return event;
}
```

至少注册以下实际测试，不以未编译测试代替：

```c
TEST(mouse_edge_prepare_send_and_exact_shot_ack) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = true;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 0u, &request, &ready),
              BREAK_RUNTIME_OK); /* presentation tick 落后 */
    ASSERT_FALSE(ready);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(request.level_generation, 1u);
    ASSERT_EQ(request.view_tick, 1u);
    ASSERT_EQ(request.prediction_handle, 0u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u); /* 处理 tick=2 quit。 */
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatEvent wrong = shot_event(1u, 1u, 2u);
    core_app_remote_input_acknowledge(input, &wrong);
    ASSERT_FALSE(core_app_remote_input_done(input));
    BreakCombatEvent right = shot_event(2u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &right);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_acknowledge(input, &right);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    core_app_remote_input_destroy(input);
}
```

添加本地测试专用 `core_app_remote_fire_edges.scenario`（只供组件/ canonical peer，不作为生产后门）：

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
1 key mouse-left 1
1 key mouse-left 0
1 key w 1
1 key mouse-left 1
2 pad 0 0 0
2 pad-button 0 5 1
2 pad-button 0 5 1
2 pad-button 0 5 0
3 key mouse-left 0
4 quit
```

预期 fire_edges 恰为 3：同 tick press/release 一次、W 不重复旧 pressed、release 后第二次、pad 重复 down 不增加；三发 prepare/mark_sent 的 sequence=1/2/3，view tick 使用发送时最新 CSNP，且换代不重置。先发送一发的 mirror SHOT，验证重复确认与 pending 前缀回收不改变其它项。

另覆盖：首次 snapshot 前无 prepare、过去 tick 不回放、frame 回退 STALE、level/presentation 不一致不 ready、交换两个实体仍按身份瞄准、缺/重复身份不 ready、NaN/Inf/零长度方向不 ready、非法参数输出清零、重复 mark_sent INVALID、非 SHOT/错误 source/level/transaction 不 ack、无 fire quit 可 done、绑定覆盖移动/取消 fire、未知 action/不支持的 LEVEL 在 create 失败。

生产 fixture `core_app_remote_fire.scenario`：

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
25 key mouse-left 1
25 key mouse-left 0
80 quit
```

生产绑定 `core_app_remote_fire.bindings` 只含 `version 1` 与 `fire mouse_button 300 0 1`，证明 CLI 的真实局部覆盖进入 remote，其它 action 保持默认。

`core_app_remote_fire_single.scenario` 使用相同头部，只含 `1 key mouse-left 1`、`1 key mouse-left 0`、`2 quit`；上述单发测试和 canonical fire 共用它。`core_app_remote_fire_reload.scenario` 使用相同头部，含 tick 1 的 mouse-left down/up、tick 2 的第二次 mouse-left down/up、tick 4 quit；首个 level-1 frame 1 只触发第一发，level-2 frame 2 触发第二发，level-2 frame 4 读 quit。

- [ ] **Step 2: 构建和运行 RED**

```bash
cmake --build build-baseline --target test_core_app_remote_input -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^test_core_app_remote_input$'
```

Expected：已注册的测试目标完成编译后，在链接时因 remote input 实现尚未提供而出现未定义引用；实现后加入真实源并得到 prepare/edge/ack GREEN。保存 `task3-red.log`，修正所有测试自身夹具错误后再进入实现。

- [ ] **Step 3: 实现有限生命周期**

内部使用固定 `CORE_APP_SCENARIO_MAX_EVENTS` 项数组，每项保存：

```c
typedef struct RemoteFireSlot {
    BreakCombatFireRequest request;
    bool sent;
    bool acknowledged;
} RemoteFireSlot;
```

同时保存 `CoreAppScenario`、`CoreAppInput *`、`BreakKernelActionMap *`、最近 CSNP、游标、next sequence、quit 标志和统计。fire slot 初始 request.sequence=0；append 只记空 slot 并增加 edges；prepare 找首个 `!sent` slot，以当前 next sequence 填充局部 staged request，完整通过视图与 canonical encode 验证后才发布到该 slot/out。

使用 `bool sequence_exhausted` 表示 UINT64_MAX 已成功发送，不能再生成新序号。prepare 在 exhausted 且仍有未发送项时返回 OVERLOAD，不能先发后报错；mark_sent 对普通序号递增，对 UINT64_MAX 只置 exhausted。这样发送成功后的处理不会因递增溢出而把已上网请求留成未发送。

视图身份固定为 `(index=2,generation=1,flags=1)` 和 `(index=3,generation=1,flags=2)`。它们来自 `core_app.c` 的 User/Chaser ECS 下标常量；BRCE 持久 handle 1/2 不是 CSNP index。要求 entity_count=2、schema_hash=`core_app_snapshot_schema_hash()`，按身份而非数组位置各找恰好一项。User/Chaser y 均加 0.25f，direction 用既有 `vec3_normalize`，零向量及任何非 finite 拒绝，max distance 加 1.0f。

`prepare` 要求 latest.level==accepted_level==presented_level 且非零、presented_tick==latest.frame_id；视图未就绪时增加 view_waits、out_ready=false、request 清零，不消耗 slot/sequence。mark_sent 对每个数值字段逐项比较，找到相同且未发送 slot 才标 sent、增加 sent 并检查 next sequence 溢出；重复调用 INVALID。

acknowledge 查找 sent && !acknowledged，event kind=SHOT、source=4294967297、event level/transaction 与 request level/sequence 一致；只标记并压缩已确认前缀。非匹配事件无副作用。所有统计输出按值复制，NULL input 时清零。

- [ ] **Step 4: 构建、GREEN 和评审提交**

```bash
cmake --build build-baseline --target test_core_app_remote_input test_core_app_actions test_core_app_runtime -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_remote_input|test_core_app_actions|test_core_app_runtime)$'
```

注册测试标签 `headless;core_app;network`，它无 socket 可独立重复运行。独立评审重点检查 queue compaction、事件前后快照、sequence 提交点、finite/identity、presentation gate 和无 scenario 兼容。修复后：

```bash
git add engine/apps/core_app/core_app_actions.h engine/apps/core_app/core_app_actions.c engine/apps/core_app/core_app_remote_input.h engine/apps/core_app/core_app_remote_input.c engine/tests/test_core_app_remote_input.c engine/tests/data/core_app_remote_fire.scenario engine/tests/data/core_app_remote_fire.bindings engine/tests/data/core_app_remote_fire_single.scenario engine/tests/data/core_app_remote_fire_edges.scenario engine/tests/data/core_app_remote_fire_reload.scenario engine/CMakeLists.txt
git commit -m "feat(core_app): schedule remote fire from real input"
```

---

### Task 4: 正式 CLI/socket 接线、canonical 对端与真实两进程生产 RED/GREEN

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/apps/core_app/main.c:43-101,286-310,998-1002`
- Modify: `engine/apps/core_app/core_app_remote_input.c`（真实生产身份修正）
- Modify: `engine/tests/test_core_app_remote_input.c`（真实生产身份回归）
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Modify: `engine/tests/test_core_app_remote_peer.c`
- Modify: `engine/tests/test_core_app_remote_launch.cmake`
- Create: `engine/tests/test_core_app_remote_input_fire.cmake`
- Modify: `engine/CMakeLists.txt:6587-6722`

**Interfaces:**
- Consumes: Task 3 全部 remote input API。
- `CoreAppRemoteConfig` 尾部追加：

```c
const char *scenario_path;
const char *input_bindings_path;
```

- `CoreAppRemoteStats` 尾部按顺序追加 `fire_edges`、`fire_requests_sent`、`fire_shot_acks`、`fire_view_waits`、`fire_timeouts`、`fire_pending`、`fire_quit_requested`；旧字段偏移不变，最终 trace 旧字段不变，只在行尾追加新 key=value。
- 现有 `remote_send_envelope()` 仍是唯一发送入口；`core_app_remote_input_prepare/mark_sent/acknowledge` 不接触 socket。

- [ ] **Step 1: 先注册真实两进程 RED，不改生产行为**

创建 `test_core_app_remote_input_fire.cmake`，输入 `CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO BINDINGS WORK_DIR TLS_CERT TLS_KEY`，只启动两个 execute_process 命令：

```cmake
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --aspect-replication --combat --combat-projectile
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_BINDINGS=${BINDINGS}
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
```

launcher 在可选 CLIENT_SCENARIO/BINDINGS 非空时把 `--scenario`/`--input-bindings` 传给正式 core_app；旧调用没有这些参数，命令逐字不变。新 CTest 使用 server 原 `core_app_network_loopback.scenario`、client 新 fire scenario/bindings、独立工作目录和 180 秒 timeout，不传 `NET_CLIENT`，不启动 fire-only。

断言两进程 rc=0、port 文件消失，正式客户端最终 `fire_edges=1 fire_requests_sent=1 fire_shot_acks=1 fire_pending=0 fire_quit_requested=1`、errors=0、shots/damage=1/1、health=93、projectile spawned/retired/active=1/1/0、Aspect health=93/flags=0/converged=1、World applied==acks>0；shot trace transaction=1。服务端 combat accepted=1、rejected=0、launched/impacts=1/1、events_sent=2、projectile_events_sent=2、send_failed=0，证明单接收端而非旧双份计数。共享全局事件 id 仍为 SPAWN 1→SHOT 2→DAMAGE 3→RETIRE 4，因此客户端 BRCE-only highwater=3，不把它误写成发送计数。

先让 launcher 接受参数但 main 尚未接线，运行：

```bash
cmake --build build-baseline --target core_app -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^test_core_app_network_remote_input_fire$'
```

Expected：真实进程可运行，但最终缺新统计或 fire=0，取得行为 RED。若 server/client 提前异常，先修测试编排，不能把基础设施失败当作实现 RED。

- [ ] **Step 2: 添加 canonical peer/driver RED**

peer 新增 `fire` 和 `fire_reload` 模式。公共 helper `peer_send_fire_snapshot()` 发送两个正确实体，User=(0,1,0)、Chaser=(0,1,4)；发 CSNP 后调用真实 `peer_send_full()`，并读取 World ACK。然后 `peer_next()` 必须收到 COMBAT_FIRE/version 1/64 字节，用 `break_combat_fire_decode()` 检查 sequence、level、view_tick、origin、direction、max_distance、prediction_handle。

`fire` 模式在收到 seq=1 后先发送 level-1 frame=2 CSNP 让客户端读到 quit，再发送 `event_id=1 transaction=2` 的 SHOT，逐字重发该事件，最后发送 `event_id=2 transaction=1`；错误/重复不能解除 quit。客户端使用 `core_app_remote_fire_single.scenario`。最终 stats 为 edges/sent/acks=1/1/1、pending=0、combat_duplicates=1、errors=0。`fire_reload` 使用 `core_app_remote_fire_reload.scenario`，在 level 1 seq 1 回执后送 CSNP level 2 frame 2 和 full，再要求 seq 2/level 2/view tick 2；第二回执后送 level-2 frame=4 CSNP 让 quit 正常结束。

driver 新增 `run_fire(port,report,ca,scenario,bindings,reload)`，把文件传给 config，运行 `core_app_remote_run(client,0,trace)`，报告实际 stats；self-test 增加不存在 scenario、未知 bindings、remote LEVEL 命令失败且不会连接。CMake 注册 canonical `test_core_app_network_remote_input_fire_peer` 与 `_reload`，证书/fixture 用既有 SNOWFLAKE 测试资产。

先实际构建/运行得到 BRCF 未发送的 RED，再进入生产接线。

- [ ] **Step 3: 实现配置、接收分发和唯一发送边界**

实际生产 RED 已证明旧计划误用 User/Chaser index 1/2；正式 `core_app.c:47-48,1091-1121,2857-2868` 和真实 CSNP trace 均给出 `(2,1,1)/(3,1,2)`。本步骤先将 Task 3 helper/纯组件/peer 的身份统一为这两个 ECS 身份，保留 BRCE source=持久 handle 1 不变，并添加旧 1/2 不得匹配的负断言。此修复不得同时改变 presentation gate、时序或权威规则；若生产仍 RED，保留新证据并单独定位。

`remote_create` 深拷贝两个新路径，调用 `core_app_remote_input_create()`；任何失败经统一 destroy 清理，不联网。`main` 在 remote 分支前令：

```c
remote_config.scenario_path = config.scenario_path;
remote_config.input_bindings_path = config.input_bindings_path;
```

usage 将 read-only remote 改为“remote World/combat client; optional scenario fire input”，明确接收镜像仍只读。

CSNP 在 `remote_core_snapshot()` 成功后调用 `accept_snapshot()`；BRCE 仅在 `mirror_apply()` 成功且 `combat.duplicates` 未增长时把 `last_event` 交给 `acknowledge()`。不从 stats 总 SHOT 数反推回执。

`core_app_remote_step()` 将读取 TIMEOUT 视为可继续泵送，而非提前 return；正常 dispatch 后循环 prepare/send/mark_sent，直到没有可发送项：

```c
if (!client->input) return BREAK_RUNTIME_OK;
BreakCombatFireRequest request;
bool ready = false;
result = core_app_remote_input_prepare(
    client->input, client->accepted_level,
    client->stats.level_generation, client->stats.snapshot_tick,
    &request, &ready);
if (result != BREAK_RUNTIME_OK || !ready) return result;
u8 payload[BREAK_COMBAT_FIRE_BYTES];
if (break_combat_fire_encode(&request, payload, sizeof(payload)) != BREAK_COMBAT_WIRE_OK)
    return BREAK_RUNTIME_INVALID;
result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                              BREAK_COMBAT_WIRE_VERSION, payload, sizeof(payload));
if (result != BREAK_RUNTIME_OK) return result;
return core_app_remote_input_mark_sent(client, &request);
```

实际实现用循环处理所有 ready 项，发送前/后写追加 trace；任一 trace/encode/send/mark 错误 sticky failed，禁止继续发送。BRCE/Aspect/projectile 原顺序和 trace 不改。

- [ ] **Step 4: 实现 quit 有界回执等待并保持 --frames**

`core_app_remote_run()` 在 input quit 首次出现时记录 `remote_deadline(io_timeout_ms)`；`done()` 时退出。quit 且未完成时继续 step，即使当前没有新输入；超过 deadline 只增加一次 fire_timeouts 并返回 TIMEOUT。无 scenario/input 禁用路径不改变现有循环；达到 target_packets 仍走原返回，不隐式等待回执。

stats 在每次 step/run 末尾从 input 值对象刷新 edges/sent/acks/view_waits/pending/quit_requested；`fire_timeouts` 由 remote run 自己的 quit deadline 分支增加，input stats 不含也不覆盖它。不能丢失原 combat/aspect 字段。最终 trace 在 `combat_aspect_convergences=%llu` 后追加：

```text
fire_edges=%llu fire_requests_sent=%llu fire_shot_acks=%llu fire_view_waits=%llu fire_timeouts=%llu fire_pending=%llu fire_quit_requested=%u
```

- [ ] **Step 5: GREEN、兼容回归和独立评审**

```bash
cmake --build build-baseline --target core_app test_core_app_remote_input test_core_app_remote_driver test_core_app_remote_peer -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_remote_input|test_core_app_network_remote_input_fire|test_core_app_network_remote_input_fire_peer|test_core_app_network_remote_input_fire_reload|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_remote_combat|test_core_app_network_remote_combat_aspect)$'
```

再跑旧 `test_core_app_network_remote_projectile_production{,_reload,_inflight,_lethal}`，确认其三进程、fire-only 和统计未被改写。检查同 tick 重复 down、无关键、pad 未连接和错误 SHOT 的实测结果，不仅检查最终总 shots。

独立 spec/quality 评审后修复并复审，提交：

```bash
git add engine/apps/core_app/core_app_remote.h engine/apps/core_app/core_app_remote.c engine/apps/core_app/core_app_remote_input.c engine/apps/core_app/main.c engine/tests/test_core_app_remote_input.c engine/tests/test_core_app_remote_driver.c engine/tests/test_core_app_remote_peer.c engine/tests/test_core_app_remote_launch.cmake engine/tests/test_core_app_remote_input_fire.cmake engine/CMakeLists.txt
git commit -m "feat(network): send authoritative fire requests from core_app"
```

---

### Task 5: 定向变异、证据文档和 CI 注册

**Files:**
- Modify: `engine/CMakeLists.txt`（仅最终测试选择需要调整时）
- Modify: `.github/workflows/ci.yml:1517`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Build_Guide.md`
- Modify: `docs/superpowers/specs/2026-12-11-core-app-remote-fire-design.md`
- Modify: `docs/superpowers/plans/2026-12-12-core-app-remote-fire.md`

**Interfaces:**
- Consumes: Tasks 1–4 全部可执行测试和真实 trace。
- Produces: 证据 ID `CRY-NETWORK-REMOTE-INPUT-FIRE-001`，以及变异前后 SHA-256/RED/恢复 GREEN 的可审查记录。

- [ ] **Step 1: 实际执行忽略 fire pressed 的变异**

在 `core_app_remote_input.c` 的事件入队判断临时忽略 `pressed==true`，先保存原文件 SHA-256 与 diff，再构建真实测试：

```bash
sha256sum engine/apps/core_app/core_app_remote_input.c
cmake --build build-baseline --target test_core_app_remote_input test_core_app_remote_driver test_core_app_remote_peer core_app -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_remote_input|test_core_app_network_remote_input_fire|test_core_app_network_remote_input_fire_peer)$'
```

Expected：实际 fire_edges/sent=0 或 quit 超时，测试 RED。用反向 Edit 恢复完全相同代码，`sha256sum -c` 对照 before，重跑相同选择 GREEN。日志和 before/mutated/restored 散列只存 `build-baseline/remote-input-fire/`。

- [ ] **Step 2: 实际执行 release 重复发包变异**

临时把边沿条件扩展为“release 也追加 fire”。构建/运行组件与 canonical 测试，预期 fire_edges/sequence 增加、release 产生额外 BRCF 而 RED；不要用修改服务端伤害来制造失败。反向 Edit 精确恢复，SHA-256 验证后 GREEN。

- [ ] **Step 3: 实际执行错误 SHOT 回执变异**

临时让 `acknowledge` 不检查 transaction 或接受任意 SHOT。canonical peer 先送 transaction=2、再重复，最后才送 transaction=1；变异实现应在错误回执后错误退出或导致 peer 读 EOF，从而 RED。恢复后必须证明只有正确 seq=1 解除等待。保存散列和日志，不能仅写“理论上会失败”。

- [ ] **Step 4: presentation gate 变异与额外负证据**

临时将 presented level/tick 检查移除，在纯组件和 canonical rebaseline 交错用例上运行；应在旧 presentation 下产生 BRCF 而 RED。若该变异已被现有断言覆盖则记录实际失败断言，否则补充永久测试后重跑，不能用人工修改服务端结果制造通过。精确恢复并 GREEN。

- [ ] **Step 5: 注册 CI 和维护当前文档**

把 `test_core_app_remote_input`、canonical fire/reload、真实 `test_core_app_network_remote_input_fire` 加入 `.github/workflows/ci.yml` 的 Snowflake 条件选择；不删旧测试。Windows/CI semantics 合同若检查选择，增加新名称，不放宽断言。新增唯一测试后，macOS Snowflake 的选择数量以实际 `ctest -N` 为准，只写配置，不写已运行。

`cryengine_parity.md` 新增 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`，参考 `ActionMap.cpp:234-345` 和 `WeaponInput.cpp:54-69,75-80`，明确 Break wire/固定瞄准不是 Cry 原始协议，证据限定为实际通过的 source-derived、unit/canonical 和 real production-server/production-client Linux loopback。旧 fire-only 证据不回溯升级。

其它文档明确：正式 remote 可以发送输入请求，但 World/combat/Aspect/projectile 接收仍只读；scenario 新语法、无连接 pad 不触发、客户端无权威 kernel、回执/退出语义和已知 origin 信任边界。规格与计划追加实际实现/验证结果，不预写当前提交自身 SHA。

- [ ] **Step 6: 全量前 focused/合同检查和评审提交**

```bash
cmake --build build-baseline --target core_app test_break_kernel_actions test_core_app_actions test_core_app_runtime test_core_app_remote_input test_core_app_remote_driver test_core_app_remote_peer -j3 &&
ctest --test-dir build-baseline --output-on-failure -R '^(test_break_kernel_actions|test_core_app_actions|test_core_app_runtime|test_input_bindings|test_core_app_remote_input|test_core_app_network_remote_input_fire.*|test_core_app_network_remote_projectile_production.*|test_core_app_naming_contract|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics)$'
git diff --check
```

若实际测试名与仓库命名合同不同，以 `ctest -N` 查得的现有合同名为准，不跳过合同。做一次 whole-branch 规格/质量评审，解决全部 Critical/Important/Minor 或明确记录用户接受；再提交：

```bash
git add .github/workflows/ci.yml engine/CMakeLists.txt docs
git commit -m "docs(network): record production remote input fire evidence"
```

---

### Task 6: fresh 全量验证、最终 HEAD 合同和远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-remote-fire-design.md`
- Modify: `docs/superpowers/plans/2026-12-12-core-app-remote-fire.md`
- Modify: `docs/design/cryengine_parity.md`（仅填写实际最终收据）
- Modify: `docs/Implementation_Status.md`（仅填写实际最终收据）
- No production changes unless a fresh verification failure has a separately reproduced RED and reviewed fix.

**Interfaces:**
- Consumes: Tasks 1–5 的 clean HEAD、已恢复变异和文档记录。
- Produces: 精确 HEAD 的真实测试结果、最终状态提交、普通 fast-forward 和 post-push 收据。

- [ ] **Step 1: 固定验证 HEAD 并检查无遗留变异**

```bash
git status --short
git diff --check
git log --oneline --decorate -8
git -C /home/timeshift/opensource/snowflake rev-parse HEAD
sha256sum -c build-baseline/remote-input-fire/restored.sha256
```

`restored.sha256` 必须由 Task 5 的四个真实 before 散列生成，路径为仓库内被变异文件。工作树在验证开始时必须干净；Snowflake 必须仍为 c72c6285…，其 status 不由本任务清理。

- [ ] **Step 2: 运行未过滤 full CTest 和全部 fuzz**

先完整构建普通与全部显式 fuzz targets：

```bash
cmake --build build-baseline -j3
cmake --build build-baseline --target fuzz_core_app_scenario -j3 &&
ctest --test-dir build-baseline --output-on-failure -j3 &&
ctest --test-dir build-baseline --output-on-failure -L fuzz -j3
```

显式列出并构建源文件 `engine/CMakeLists.txt` 中已有 `ENGINE_BUILD_FUZZ_SMOKE` 分支的 fuzz targets；不得将只构建 scenario 目标写成“全部 fuzz targets 已构建”。记录未过滤 total/PASS/SKIP/FAIL 和耗时，SKIP 不计 PASS。失败必须保留输出并调查，不能删测试或改 regex 隐藏。

- [ ] **Step 3: ASan+UBSan/LSan 与 TSan 适用边界**

在已配置 `build-combat-asan` 构建新组件、driver/peer/core_app，以 `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`、`UBSAN_OPTIONS=halt_on_error=1` 跑新组件、canonical fire/reload、真实两进程及既有 remote combat/projectile 回路。实际运行全部相关 sanitizer 测试并保存日志，检查 sanitizer/leak 输出为空。

在 `build-combat-tsan` 运行 `test_core_app_actions`、`test_core_app_remote_input`、原 kernel action 和适用的 canonical fire TSan；不要把 full-process Lua/core_app TSan 写成通过。已知生产全进程 Lua longjmp 边界保持 NOT RUN，不为了产生失败而重跑已知阻塞场景。

- [ ] **Step 4: 两种 no-tests、CI/macOS 配置和仓库合同**

沿用仓库现有 configure 参数，在独立 `build-remote-input-default-notests`、`build-remote-input-snowflake-notests` 配置并构建 core_app，Snowflake 版本显式传 `-DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON -DBREAK_ENABLE_CRYPTO=ON -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake`，测试关闭。然后执行：

```bash
ctest --test-dir build-baseline --output-on-failure -R '^(test_core_app_naming_contract|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_break_kernel_target_contract|test_core_app_contract_compat|test_core_app_contract_main|test_core_app_checkout_dangling)$'
```

实际运行 `test_remote_ci_windows_contract` 的既有注册入口（以 `ctest -N -R remote_ci` 为准）；macOS 只验证选择配置，不声称实体 macOS。全量后默认 no-tests core_app 再构建一次，防止测试定义泄漏到生产。

- [ ] **Step 5: 验证提交和精确 HEAD 合同**

提交最终代码/文档验证 HEAD，然后在该精确提交上执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

这三项分别是 crash-build、contract-compat、CTest-config。任何文档修改改变 HEAD 后，都必须在新 HEAD 重跑，不从旧报告转移结果。

首轮交付只有以上验证全绿、whole-branch/scoped 评审零开放发现后执行：

```bash
git fetch origin cryengine-behavior-parity
git merge-base --is-ancestor origin/cryengine-behavior-parity HEAD
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
```

若远端已前进且本地不是其直系后继，停止推送并报告，不 rebase/强推/合入 master。记录 `gh run list --branch cryengine-behavior-parity --limit 10` 和 `gh pr list --head cryengine-behavior-parity --json number,title,url` 的实际输出；空 Actions 是 NOT RUN，PR=[] 不自动创建。

- [ ] **Step 6: 最终状态文档、再次合同和最终 fast-forward**

在规格、计划、parity/status 中写实际命令、日志目录、total/PASS/SKIP/FAIL、四项变异 RED/SHA/GREEN、已知 NOT RUN 和首轮远端 SHA。最终状态提交不得预写自身 SHA，也不得声称自己已推送。

提交最终状态后，再执行同一三项 HEAD 合同和 `git diff --check`，确认干净工作区；随后以 `git fetch`、ancestor 检查、普通 `git push origin HEAD:refs/heads/cryengine-behavior-parity` 做最终 fast-forward，并用 `ls-remote` 核对完整最终 SHA。最终回复明确已验证与未运行边界，长期目标保持 active，不能因本切片完成调用长期 goal complete。

---

## 执行记录（2026-12-12）

- Tasks 1–4 已提交：`552b5b1c`、`876d52d3`、`0c381d17`、`8d7b77db`（计划修正）、`827be58f`、`6fca95c9`。
- 名称修正：实际 CTest 为 `test_core_app_remote_input`、`test_core_app_network_remote_input_fire`、`_fire_peer`、`_fire_reload`、`_fire_timeout`、`_fire_eof`；仓库合同实际名为 `test_core_app_naming_contract`、`test_repo_naming_contract`、`test_source_encoding`、`test_ci_execution_semantics`、`test_break_kernel_target_contract`（以 `ctest -N` 为准）。
- fixture 修正：真实生产 fixture 为 `engine/tests/data/core_app_remote_fire_production.scenario`（tick 120 开火，原因见规格第 11.2 节）；Task 3 的 `core_app_remote_fire.scenario` 保持组件用途。
- Task 5：四项变异全部实际 RED、SHA-256 精确恢复后 GREEN，详见规格第 11.3 节；CI Snowflake 选择 40→46 并同步 `test_ci_execution_semantics`；Step 6 focused+合同 19/19 PASS；文档已维护。Task 5 提交不预写自身 SHA。
- 输入游标修复：`fix(core_app): replay remote input across skipped frames` 使首个 CSNP 之后的快照处理全部未处理的 `tick <= frame_id` 事件（规格 6.1、11.2）；组件 15/15，canonical/真实 remote input fire、actions、runtime 共 8/8 PASS。
- Task 6 Steps 1–4（fresh，代码 HEAD `de0bb8f3`）：首轮在 `9532bde4` 发现 `test_core_app_net_transport` 链接失败，由 `fix(build): link core_app_input into transport tests` 修复后重跑。未过滤 **673 = 669 PASS + 4 SKIP + 0 FAIL（374.84 秒）**，fuzz-label **36/36（6.63 秒）**，31 个 fuzz target 构建通过；ASan+UBSan/LSan **33/33（40.54 秒）**，真实两进程 ASan 5/5（首个 World tick 34–39，BRCF view_tick 123–132）；TSan 直接 124/124、canonical fire 7/7；lethal 重复 **0/20 失败**；两种 no-tests 与全量后复建通过；仓库合同 6/6。`restored.sha256` 2/2 不匹配系被变异文件后续合法修改，详见规格 11.5。生产 full-process Lua/core_app TSan NOT RUN；CI NOT RUN；macOS 49 仅配置。
- Task 6 Step 5：验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 的精确 HEAD 三项合同 **3/3 PASS（183.50 秒）**。首轮交付由主代理将 `origin/cryengine-behavior-parity` 从 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；`gh run list` 无行（CI **NOT RUN**，不是 PASS），`gh pr list` 为 `[]`（未创建），无强推或 master 合并。
- Task 6 Step 6：本最终状态提交不包含自身 SHA、不声称自身已推送；其精确 HEAD 须重跑三项合同后由主代理 fast-forward，最终 SHA 以主代理的 `ls-remote` 为准，此前 PENDING。
