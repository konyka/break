# Vulkan 设备丢失后的等待与清理设计

日期：2026-12-26

## 已确认的问题

Windows Vulkan 失败日志包含两类直接证据：

- `core_app` 在 staging 上传后的 `vkWaitForFences` 中等待 20 秒，随后将设备标记为丢失；销毁仍继续调用 fence/device 等待并重置 command buffer，产生重复警告和验证错误。
- `test_vulkan` 的 FS6 阶段收到 `present_failure/ERROR`，但后端没有记录 `vkQueuePresentKHR` 的原始失败码，也没有把该调用的 `VK_ERROR_DEVICE_LOST` 送入现有 `vk_note_result` 锁存逻辑。

Windows 系统事件日志在先前失败时段记录了 `nvlddmkm` 事件 153（`Error occurred on GPUID: 100`）。当前驱动为 621.01，设备随后恢复；最新提交和单变量还原 descriptor pool 旧容量的构建均通过原四项 Vulkan 用例。因此 descriptor pool 容量不是这次故障的已证实原因，GPU 首次报错的硬件根因仍未确定。

本设计修复上述已确认的错误传播与清理缺陷。错误路径回归使用故障注入，不把一次正常 GPU 运行当成驱动故障修复证据。

## 方案

### 采用：统一锁存并跳过失效设备上的等待

1. `rhi_present` 将 `vkQueuePresentKHR` 结果交给 `vk_note_result`，使 `VK_ERROR_DEVICE_LOST` 立即锁存。对成功、`VK_SUBOPTIMAL_KHR` 和 `VK_ERROR_OUT_OF_DATE_KHR` 之外的返回值打印原始 Vulkan 返回码，保留现有 RHI 返回与 swapchain 恢复规则。
2. `vk_device_wait_idle` 在设备已锁存丢失时立即返回 `VK_ERROR_DEVICE_LOST`，不调用驱动。
3. `vk_wait_frames` 在设备已锁存丢失时立即返回，避免每个 frame slot 重复失败日志。
4. `rhi_device_destroy` 只在设备未锁存丢失时执行逐 frame fence 等待与 command buffer reset。其余资源句柄释放、计数归零、设备销毁和窗口销毁顺序保持原样。
5. 测试变体在 Vulkan API 边界注入一次 present 失败，并统计实际发出的 device idle、fence wait 和 command buffer reset 次数。测试代码通过包装函数观察真实后端行为，不读取后端私有状态来制造预期。

### 不采用：延长超时或把设备丢失当成可跳过

延长超时无法修正返回码漏传和销毁路径的额外驱动调用。把失败改成 skip 会隐藏回归，现有功能断言继续保留。

## 测试设计

新增 `test_rhi_vk_device_lost`，复用现有 `engine_rhi_vulkan_alloc_fault` 测试专用后端变体。测试声明的故障注入与等待计数接口只存在于 `BREAK_RHI_VK_TESTING` 构建，发布后端不包含这些符号。

在真实 Win32 窗口和 Vulkan 设备上：

1. 正常 `rhi_device_idle` 必须成功，且实际 device-idle 调用数增加，建立正控制。
2. 完成一次正常 begin/end，在 present 边界注入 `VK_ERROR_DEVICE_LOST=-4`。`rhi_present_ex` 必须返回 `RHI_RESULT_DEVICE_LOST`，`rhi_device_lost` 必须为 true。
3. 随后的 `rhi_device_idle` 必须返回 false，实际 device-idle 调用数不得增加。
4. 通过 native device 显式排空测试 GPU，避免把模拟的丢失状态留给真实驱动。然后销毁 RHI 设备；实际 device-idle、fence-wait、command-buffer-reset 调用数均不得增加，buffer/memory 测试计数必须归零。

未接生产修复时，步骤 2 的锁存断言和步骤 3/4 的等待计数断言必须失败。生产修复后全部通过。无窗口或 Vulkan 设备创建失败仍按该测试现有约定返回 77；已经创建设备后的断言失败返回 1。

同时运行原 `test_rhi_vk_alloc_fault`、`test_rhi_vk_present_recovery_logic`、`test_rhi_error_contract`、完整 `test_vulkan`、两个 core_app GPU 用例和交换链基准，确认正常路径、FS6 与验证层零消息。Windows 剪贴板测试保持真实系统剪贴板检查，不因瞬时占用改成 skip。

## 文档

- `docs/design/rhi_runtime_backend.md`：记录锁存与销毁语义、测试覆盖和真实验证边界。
- `docs/testing/cross_platform_matrix.md`：把剪贴板持续失败的处理改为检查 `GetLastError`、`GetOpenClipboardWindow` 和远程剪贴板同步状态；进程仍在运行且测试通过时不得直接归因于 ToDesk。
- `docs/vulkan_support_matrix.md`：更新当前 NVIDIA 驱动与事件 153 的历史观察，区分硬件首次报错原因和后端错误处理修复。
