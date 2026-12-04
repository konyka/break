# QNX P6：Screen 窗口与 Vulkan WSI 选择性重实现

## 背景

`origin/feat/qnx-compat` 的 `55c4949d8992`（Screen Vulkan WSI + 显式 Vulkan 后端）以及 `6c3efb7e7853`、`678797648ae3` 中的 Screen 窗口部分，尚未进入 `master`。`branch_completion_matrix.md` 第 131、136、143 行把它们映射到 P6。按方案 A，在当前 `master` 上选择性重实现，不整分支合并，不恢复 X11/GLX。

当前 `master` 状态：

- `engine/src/platform/window_screen.c` 已存在（`84cce458`），`InputExtended` 已实现。
- `platform_cancel_close` 是空函数，`SCREEN_EVENT_CLOSE` 永久设置 `quit`，违反 `platform.h` 的可取消关闭合同。
- 窗口属性设置结果全部 `(void)` 丢弃，失败时不清理。
- `platform_vk_surface.c` 没有 QNX 分支；`platform_wsi.h` 把 QNX 映射为 backend 0。
- `engine/CMakeLists.txt` 三处把 QNX 锁死为 headless。
- 宿主模拟模式：`test_platform_screen_simulated` 以 `engine/tests/fake_qnx_screen/` 假头编译真实 `window_screen.c`。

## 约束

- 保留 `InputExtended`、可取消关闭、窗口标题 API（QNX 标题仍按 `platform.h` 返回 false）。
- Vulkan surface 使用 `VK_QNX_screen_surface` / `vkCreateScreenSurfaceQNX`。
- QNX 默认 RHI 仍是 headless；只有显式 `vulkan` 且检测到 Screen 层才允许 Vulkan。
- 命名遵循仓库现有规则和 Google 风格，并满足 `test_repo_naming_contract`。
- 本机没有 QNX SDP、qcc、Screen 服务、QNX Vulkan ICD 或目标机：真实交叉编译、真实 `<screen/screen.h>` 静态断言、目标机 `vkCreateScreenSurfaceQNX`、swapchain/present 均为 **NOT RUN**。

## 任务（每项先写失败测试）

1. **可取消关闭。** `test_platform_screen_simulated.c` 为假 Screen 增加脚本化事件队列；新增 `screen_close_is_cancellable`（CLOSE → poll 返回 QUIT → `platform_cancel_close` → 下一次 poll 返回 NONE）和标题/InputExtended 合同用例。实现：把 `quit` 拆为可取消的 `close_requested`，`platform_cancel_close` 只清除它。
2. **属性设置失败即清理。** 假 Screen 增加单点失败注入；SIZE、FORMAT、USAGE、flush 逐个失败时 `platform_create` 返回 NULL，context/window/event 计数归零。实现：检查每个返回值，走 `screen_destroy_handles`。Vulkan 构建时 usage 加 `SCREEN_USAGE_VULKAN`。
3. **WSI backend。** 新增 `PLATFORM_WSI_BACKEND_QNX_SCREEN = 6`；`ENGINE_PLATFORM_QNX && ENGINE_QNX_SCREEN` 或 `SIMULATE_QNX_SCREEN` 选择它，无 Screen 的 QNX 仍为 0。先在 WSI compile matrix 和 lifecycle 循环加入用例使其失败。
4. **`VK_QNX_screen_surface` 分发。** 新建 `test_platform_vk_surface_qnx_screen.c`，以 `ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1` 编译真实 `platform_vk_surface.c`，验证扩展列表、入口名、create-info（sType 1000378000、context=display、window=surface）、UNAVAILABLE / PROC_MISSING / CREATE_FAILED / INVALID_ARGUMENT。ABI 测试与 token 合同同步增加 QNX 分支。
5. **显式 Vulkan 配置门。** 配置期测试覆盖：QNX `auto` → headless；`vulkan` 无 Screen → FATAL_ERROR；`vulkan` + Screen → effective vulkan；`opengl` 仍失败。`platform_compat.h` 的 QNX+Screen+Vulkan 描述符改为 `VULKAN_SUPPORT_COMPILED` / `TARGET_GRAPHICS_API_VULKAN`，先改 `test_platform_compat_simulated.c` 使其失败。
6. **文档。** 更新 `docs/qnx_compat.md`、`docs/testing/branch_completion_matrix.md` 第 131/136/143 行和 `docs/Implementation_Status.md`。

## 验证

- Linux normal、ASan、UBSan 构建中运行所有新增/修改的 focused 测试。
- 全量 `ctest` 不得新增失败。
- `rg -n "X11|GLX|Xlib"` 不能在新增代码中出现。
- 真实 QNX 项一律记 NOT RUN。

## 明确不在 P6 范围

- shaderc 交叉（P9）、myui Screen PAL（P7）、post/recovery（P8）、收据重写（P10）。
- `678797648ae3` 中的 Screen 软件 PAL/IPC/cursor/GL 属于 P7/P8，P6 只取其 Vulkan 配置门部分。
