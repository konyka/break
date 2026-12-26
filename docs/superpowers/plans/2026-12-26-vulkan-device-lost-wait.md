# Vulkan 设备丢失等待与清理实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 Vulkan present 返回的设备丢失立即锁存，并阻止后续销毁路径再次发起阻塞等待或重置 command buffer。

**Architecture:** 保留现有 `VKBackend.device_lost` 与 RHI 生命周期返回码，在 Vulkan API 边界统一记录结果。设备丢失后仅跳过失效设备上的等待和 reset，资源释放保持原顺序；真实 GPU 回归复用测试专用后端变体。

**Tech Stack:** C11、Vulkan 1.2、CTest、Win32、CMake/Ninja、现有 `BREAK_RHI_VK_TESTING` 故障注入。

## Global Constraints

- 遵循 `docs/superpowers/specs/2026-12-26-vulkan-device-lost-wait-design.md`；GPU 首次报错的硬件根因仍未确定，不把正常重跑写成硬件故障已修复。
- 先让新回归在真实后端上失败，再修改生产行为；不降低既有 FS6、验证层或 core_app 断言。
- 测试接口仅存在于 `BREAK_RHI_VK_TESTING`；不新增依赖，不改变公开 RHI API。
- 构建使用 `CMAKE_BUILD_PARALLEL_LEVEL=1 cmake --build <dir> --parallel 1`，每个构建配置单独执行。
- 无窗口或设备创建失败的测试返回 77；创建设备后的真实断言失败不得改成 skip。

---

### Task 1: present 故障注入与失败回归

**Files:**
- Modify: `engine/src/rhi/rhi_vk.c:625-673`
- Create: `engine/tests/test_rhi_vk_device_lost.c`
- Modify: `engine/CMakeLists.txt:4617-4640`

**Interfaces:**
- Consumes: `rhi_frame_begin_ex`、`rhi_frame_end_ex`、`rhi_present_ex`、`rhi_device_idle`、`rhi_device_destroy`、`rhi_device_get_native_device` 的现有签名。
- Produces: 测试专用 `void rhi_vk_set_present_result_for_test(i32 result)`；0 表示调用真实驱动，其他值作为 `VkResult` 返回。
- Produces: 测试专用 `void rhi_vk_test_blocking_wait_counts(u64 *device_idle, u64 *fences, u64 *command_resets)`，返回实际 Vulkan API 调用次数。

- [x] **Step 1: 添加测试专用 API 边界**

在现有 `#ifdef BREAK_RHI_VK_TESTING` 块中加入计数器、present 结果和三个透明包装；包装在未注入时直接调用同名真实 API，宏只影响其后的后端调用：

```c
static VkResult g_vk_test_present_result = VK_SUCCESS;
static u64 g_vk_test_device_idle_count;
static u64 g_vk_test_fence_wait_count;
static u64 g_vk_test_command_reset_count;
void rhi_vk_set_present_result_for_test(i32 result) {
    g_vk_test_present_result = (VkResult)result;
}
void rhi_vk_test_blocking_wait_counts(u64 *device_idle, u64 *fences,
                                      u64 *command_resets) {
    if (device_idle) *device_idle = g_vk_test_device_idle_count;
    if (fences) *fences = g_vk_test_fence_wait_count;
    if (command_resets) *command_resets = g_vk_test_command_reset_count;
}
static VkResult vk_test_queue_present(VkQueue queue, const VkPresentInfoKHR *info) {
    if (g_vk_test_present_result != VK_SUCCESS) return g_vk_test_present_result;
    return vkQueuePresentKHR(queue, info);
}
static VkResult vk_test_device_wait_idle(VkDevice device) {
    ++g_vk_test_device_idle_count;
    return vkDeviceWaitIdle(device);
}
static VkResult vk_test_wait_fences(VkDevice device, u32 count,
                                    const VkFence *fences, VkBool32 wait_all,
                                    u64 timeout) {
    ++g_vk_test_fence_wait_count;
    return vkWaitForFences(device, count, fences, wait_all, timeout);
}
static VkResult vk_test_reset_command_buffer(VkCommandBuffer buffer,
                                             VkCommandBufferResetFlags flags) {
    ++g_vk_test_command_reset_count;
    return vkResetCommandBuffer(buffer, flags);
}
#define vkQueuePresentKHR vk_test_queue_present
#define vkDeviceWaitIdle vk_test_device_wait_idle
#define vkWaitForFences vk_test_wait_fences
#define vkResetCommandBuffer vk_test_reset_command_buffer
```

新增 `test_rhi_vk_device_lost.c`，使用现有 `expect_true` 风格和 `rhi_vk_test_resource_counts`。先断言正常 idle 使 device-idle 计数增加；begin/end 成功后注入 `-4`，断言 present 返回 `RHI_RESULT_DEVICE_LOST` 且 `rhi_device_lost(dev)` 为 true，再断言 idle 返回 false 且计数不变：

```c
rhi_vk_set_present_result_for_test(-4);
RHIResult present_result = rhi_present_ex(dev);
rhi_vk_set_present_result_for_test(0);
expect_true(present_result == RHI_RESULT_DEVICE_LOST,
            "present DEVICE_LOST was not propagated", &failures);
expect_true(rhi_device_lost(dev), "present DEVICE_LOST was not latched", &failures);
rhi_vk_test_blocking_wait_counts(&idle_before, &fence_before, &reset_before);
expect_true(!rhi_device_idle(dev), "lost device idle returned success", &failures);
rhi_vk_test_blocking_wait_counts(&idle_after, &fence_after, &reset_after);
expect_true(idle_after == idle_before && fence_after == fence_before &&
            reset_after == reset_before,
            "lost device idle issued another blocking call", &failures);
```

通过 `rhi_device_get_native_device` 取得真实 `VkDevice`，显式 `vkDeviceWaitIdle` 排空测试 GPU 后销毁 RHI 设备。销毁前后三组等待/reset 计数必须完全相同，最终 buffer/memory 计数为 0。按 `test_rhi_vk_alloc_fault` 的相同配置创建窗口与设备，只有创建失败返回 77。

在 `ENGINE_VULKAN` 分支注册新测试，复用测试后端：

```cmake
add_executable(test_rhi_vk_device_lost tests/test_rhi_vk_device_lost.c)
target_include_directories(test_rhi_vk_device_lost PRIVATE ${TEST_INCLUDE_DIRS})
target_compile_definitions(test_rhi_vk_device_lost PRIVATE ENGINE_VULKAN=1)
target_link_libraries(test_rhi_vk_device_lost PRIVATE
    engine_rhi_vulkan_alloc_fault engine m Vulkan::Vulkan)
add_test(NAME test_rhi_vk_device_lost COMMAND test_rhi_vk_device_lost)
set_tests_properties(test_rhi_vk_device_lost PROPERTIES
    LABELS graphics SKIP_RETURN_CODE 77 TIMEOUT 60)
```

- [x] **Step 2: 运行回归并确认 RED**

Run:

```bash
CMAKE_BUILD_PARALLEL_LEVEL=1 cmake --build build-vk --parallel 1 --target test_rhi_vk_device_lost
ctest --test-dir build-vk --output-on-failure -R '^test_rhi_vk_device_lost$'
```

Expected: FAIL，至少出现 `present DEVICE_LOST was not latched`；idle 或销毁的实际调用计数也增加。若构建或测试设置出错，先修正测试设置，再继续生产修改。

### Task 2: 锁存和销毁路径最小修复

**Files:**
- Modify: `engine/src/rhi/rhi_vk.c:802-820`
- Modify: `engine/src/rhi/rhi_vk.c:829-835`
- Modify: `engine/src/rhi/rhi_vk.c:3437-3466`
- Modify: `engine/src/rhi/rhi_vk.c:4254-4263`
- Test: `engine/tests/test_rhi_vk_device_lost.c`

**Interfaces:**
- Consumes: Task 1 的 present 故障注入和实际等待计数接口。
- Produces: 既有 `rhi_present_ex` 的 `RHI_RESULT_DEVICE_LOST` 与 `rhi_device_lost` 一致；丢失后不再发起新的 Vulkan 等待或 reset。

- [x] **Step 1: 在 present 边界统一记录结果**

紧跟 `vkQueuePresentKHR` 调用，非成功且非预期 swapchain 状态时打印原始码，再调用现有锁存函数：

```c
if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR &&
    res != VK_ERROR_OUT_OF_DATE_KHR)
    LOG_ERROR("VK: vkQueuePresentKHR failed (res=%d)", (int)res);
vk_note_result(vk, res);
RHIResult result = rhi_vk_present_classify((i32)res);
```

- [x] **Step 2: 给所有销毁相关等待加丢失短路**

`vk_device_wait_idle` 首先执行：

```c
if (vk->device_lost) return VK_ERROR_DEVICE_LOST;
```

`vk_wait_frames` 首先执行：

```c
if (vk->device_lost) return;
```

`rhi_device_destroy` 的逐 frame fence wait 与 reset 循环改为：

```c
if (!vk->device_lost) {
    for (u32 i = 0; i < vk->cmd_buffer_count && i < VK_MAX_FRAMES; i++) {
        if (vk->fences[i] != VK_NULL_HANDLE &&
            vkWaitForFences(vk->device, 1u, &vk->fences[i], VK_TRUE,
                            UINT64_MAX) != VK_SUCCESS) {
            LOG_WARN("VK: fence wait failed in device_destroy (frame %u)", i);
        }
        if (vk->cmd_buffers[i] != VK_NULL_HANDLE)
            vkResetCommandBuffer(vk->cmd_buffers[i], 0);
    }
}
```

把该循环前的注释改为只描述健康设备；后续资源销毁代码保持原顺序。

- [x] **Step 3: 运行 focused 回归并确认 GREEN**

Run:

```bash
CMAKE_BUILD_PARALLEL_LEVEL=1 cmake --build build-vk --parallel 1 --target test_rhi_vk_device_lost test_rhi_vk_alloc_fault
ctest --test-dir build-vk --output-on-failure -R '^(test_rhi_vk_device_lost|test_rhi_vk_alloc_fault|test_rhi_vk_present_recovery_logic|test_rhi_error_contract)$'
```

Expected: 实际注册的全部用例通过；设备丢失测试断言锁存且三组调用数不变，原分配/映射故障注入不退化。

### Task 3: 实机回归与文档同步

**Files:**
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/qnx_compat.md`
- Modify: `docs/design/rhi_runtime_backend.md`
- Modify: `docs/testing/cross_platform_matrix.md`
- Modify: `docs/vulkan_support_matrix.md`
- Modify: `docs/superpowers/plans/2026-12-26-vulkan-device-lost-wait.md`

**Interfaces:**
- Consumes: Task 2 的真实设备回归结果与失败时段的 Windows `nvlddmkm` 事件 153。
- Produces: 可复核的错误处理说明、剪贴板排查步骤和本次实际验证记录。

- [x] **Step 1: 运行真实 GPU 和完整受影响矩阵**

Run:

```bash
CMAKE_BUILD_PARALLEL_LEVEL=1 cmake --build build-vk --parallel 1
ctest --test-dir build-vk --output-on-failure
```

Expected: 全量实际通过项、条件 skip 和失败逐项记录。另跑 MSVC/MinGW 的受影响交集及根 `test_framework_runtime_build_contract`，不能用 Vulkan 专用测试在不生成该目标的配置上冒充通过。GPU 日志必须含 FS6 PASS、`VALIDATION GATE: 0` 和 clean shutdown。

执行注记：`test_core_app_contract_compat` 先归档 HEAD，再覆盖当前 `engine/CMakeLists.txt`。首次未提交全量运行时，归档缺少新注册的测试源，两个 archive 契约按预期拒绝该不完整快照；其余 544 项通过、7 项条件跳过。实现评审后已提交为 `d973b429`，后续全量以该提交重新执行，不修改契约绕过检查。MSVC 下两项契约均已通过：`compat` 136.02 秒、`ctest_config` 481.54 秒；外层日志等待期间，进程实际在执行嵌套多配置构建。MSVC 全量为 **578 项 = 570 PASS + 8 个条件 SKIP + 0 FAIL（1424.64 秒）**。Clang/Vulkan 全量为 **553 项 = 546 PASS + 7 个条件 SKIP + 0 FAIL（742.37 秒）**，包含原四项 Vulkan 失败、FS6、新设备丢失故障注入和 Win32 剪贴板。MinGW 全量为 **583 项 = 577 PASS + 6 个条件 SKIP + 0 FAIL（1373.38 秒）**。根项目新建 Ninja 配置后，`test_framework_runtime_build_contract` **1/1 PASS（83.41 秒）**。

随后远端新增 `d3e54d4c` 与 `9487a0da`，以 merge `3f708c49` 纳入，保留实现提交 `d973b429`。Clang、MSVC、MinGW 的 Aspect/网络生命周期/路径受影响交集各 **14/14 PASS**；根契约在合并后 **1/1 PASS（79.32 秒）**；原 Vulkan/Win32 场景 **7/7 PASS（21.92 秒）**。`test_break_net_adapter` 因 `BREAK_ENABLE_SNOWFLAKE=OFF` 未注册，POSIX 专用的 `test_fork_deadline` 与 `test_mypal_screen_ipc` 不在 Windows 注册，这些未执行项没有计为通过。

- [x] **Step 2: 更新文档为实测事实**

`Implementation_Status.md` 与 `qnx_compat.md` 更新旧的 present 未锁存缺口记录，`rhi_runtime_backend.md` 记录 present 锁存、丢失后跳过等待/reset、资源释放和测试专用注入边界。`cross_platform_matrix.md` 将 ToDesk 的确定归因改为 `OpenClipboard` 错误、持有者和远程同步状态诊断，记录当前 ToDesk 仍在运行时连续通过。`vulkan_support_matrix.md` 记录驱动 621.01、事件 153 的历史观察及当前通过范围，硬件首次报错原因保持未确定。把本计划步骤改为实际勾选状态，只写已执行结果。

- [ ] **Step 3: 评审、清理并提交推送**

Run:

```bash
git diff --check
git status --short --branch
```

Expected: 没有临时诊断或测试输出进入提交；用户已有 `.scratch-vkprobe/`、`.tmp/` 保持未动。先审查 diff 并运行受影响测试，再提交实现和文档，普通推送后核对远端 CI；不强推，不创建空提交。
