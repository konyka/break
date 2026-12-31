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

## 2026-12-29 审查补充：首次锁存与可重试等待

本轮审查把原设计的覆盖范围扩展到 acquire/end、destroy 首次与逐 frame 等待、pending layout submit，以及非 lost 等待失败后的重试：

1. `vkAcquireNextImageKHR`（含 out-of-date 重试）和统一的 `vk_end_command_buffer` 都立即调用 `vk_note_result`。`VKBackend` 保存所属公共设备，首次锁存同时写入 `dev->status=RHI_DEVICE_STATUS_LOST` 和 lifecycle result；后续公共 begin/end/present 均返回 sticky `RHI_RESULT_DEVICE_LOST`，不再进入 acquire、submit/signal 或 present。fence 二次 timeout 与 frame reset/begin 的 DEVICE_LOST 也走同一锁存入口。
2. `vk_queue_wait_idle` 与 device/fence 等待一样在锁存后 fail-fast。destroy 的逐 frame fence wait 和 command-buffer reset 均检查结果；首次 DEVICE_LOST 后停止后续 wait/reset。pending layout 的 end/submit 首次失败立即锁存，submit 已报 DEVICE_LOST 时不得再调用真实 `vkQueueWaitIdle`。
3. `vk_wait_frames` 返回实际 `VkResult`。buffer/pipeline/acceleration-structure 销毁只在等待成功或明确 DEVICE_LOST 时继续；其它错误保留资源 slot 和 GPU 对象，可用同一 handle 重试。staging upload/download 在任何 frame-wait 失败时中止，不把未等待当成成功。
4. mip reclaim 同样区分结果：非 lost 错误不得释放 fence/command buffer/staging，不得清 pending 或用新 upload 替换它；后续成功回收一次。明确 DEVICE_LOST 保留既有的无等待终局清理语义。
5. 新 result 钩子只失败下一次指定 API，并在进入驱动前返回。计数分别记录 fence-wait 尝试与真实驱动等待，另记录 acquire/end/submit/present/queue-wait/reset 和 buffer/memory 释放。旧的“真实等待后报告合成错误”分配故障钩子保持不变。

首轮 8 个场景覆盖 present、acquire、end、destroy 首次 device wait、destroy 逐 frame fence wait、layout submit、真实 vertex draw 的 buffer 非 lost 重试、异步 mip pending 非 lost 重试。每个丢失场景检查公共状态及后续 begin/end/present，且断言没有第二次 present/signal；非 lost 场景还断言首次失败没有释放，真实等待后的成功重试只释放一次。

独立复审后又闭合三层生命周期：

6. destroy 在任何 slot/shutdown/free 前执行 prepare：device idle、逐 frame wait/reset、one-shot 与 mip 回收全部成功或明确 DEVICE_LOST 才进入终局。普通错误回滚 DESTROYING、保留完整设备与资源，并通过内部结果通道使 `rhi_device_destroy_ex` 返回 `RHI_RESULT_SYNC_FAILED`；旧 void 入口和其它后端的成功契约不变，成功重试仍为 OK。
7. 新增设备拥有的预分配 one-shot pending 记录，分别保存成功即释放的 staging 和失败操作拥有的新目标。texture create 的数据/布局两路、texture_sync_submit、buffer upload/download 在提交后等待失败时不再释放或读取；后续同类调用、资源 destroy 或 device destroy 通过原 fence/queue 明确完成后只回收一次。download 只有 COMPLETE 后才 map/copy 并返回 true。
8. shutdown 不再忽略 mip/pending 回收结果，也不再独立销毁仍拥有 pending 的 backend。设备 A 回收失败后可重试；成功销毁 A 后，设备 B 的 upload 不受悬空 `owner_backend` 影响。新增 queue-wait 驱动前注入和真实调用计数，以及第 N 次 fence-wait 注入，能单独命中 destroy 的 mip 回收。

新增 RED 场景为 `destroy_device_wait_retry`、`destroy_frame_wait_retry`、`destroy_mip_retry_next_device`、`texture_upload_wait_retry`、`texture_layout_wait_retry`、`texture_sync_wait_retry`、`buffer_upload_queue_wait_retry`、`buffer_download_queue_wait_retry`，未修复时 **8/8 均失败**，原 8 场景同时保持通过。验证层实际报告 in-use image、pending fence/command buffer 被释放；A 的旧 shutdown 留下 3 个对象并拒绝 B 上传。旧 download 在断言后继续清理曾崩溃，回归测试因此在破损路径上停止后续驱动调用；修复路径完整执行重试和数据比较。

第三轮继续消除绕过 `VKPendingOneShot` 的枚举路径：cubemap 初始 layout、texture/cubemap transition、screenshot queue wait、BLAS/TLAS 设备侧私有 pool 均使用设备持有的完成记录。transition 的测试先通过真实 compute image-bind 建立合法 GENERAL 状态，失败后由 device idle 回收，不重复提交已完成 barrier。screenshot 只有完成后才读像素。cubemap/shadow/cubemap-depth-FBO/AS destroy 在 pending/device/frame 回收普通错误时保留 slot、CPU 包装和 GPU 对象，同一句柄可重试。deferred-retire 的 realloc OOM fallback 增加独立保留记录，非 lost device-wait 失败不再销毁，完成后再释放。若连续 host OOM 且动态节点与内联保底槽均不可用，则明确 fail-stop，不遗失句柄、不释放 GPU 对象；该极端分支未实测。

第三轮 RED 为 `cubemap_create_wait_retry`、`transition_wait_retry`、`screenshot_queue_wait_retry`、`cubemap_destroy_retry`、`aux_destroy_retry`、`retire_oom_wait_retry`，未修复时 **6/6 均失败**。OOM 用例实际命中 retired realloc 失败，验证层报告 draw 引用的 image view 被提前销毁；其它用例捕获 pending fence/command buffer 和 slot 提前释放。GREEN 后六项均通过且无 validation 消息。BLAS/TLAS 代码路径已接线，但本机 `accelerationStructure=0`，没有真实 AS submit 注入证据。

第四轮补上 pending 的完成提交语义：one-shot 可携带 commit callback，仅真实 VK_SUCCESS 后执行，非 lost 等待与 DEVICE_LOST 清理均不得提交。texture transition 完成后同时发布 cur_layout 和全部 mip_layout，native query、readback 与再次合法 GENERAL→READ transition 必须一致。retire fallback 改为动态/内联节点共享的 head/tail FIFO，连续失败不再逆序；录制帧内 OOM 也进入该队列，在当前未提交帧上拒绝提前回收，帧后 idle 可回收。layout submit 与 queue wait 双故障则保存内部 command buffer 的 queue 型 pending，成功后只 free 一次。

第四轮 RED 为 `transition_commit_retry`、`retire_fallback_fifo`、`retire_oom_recording`、`layout_submit_wait_retry`，未修复时 **4/4 均失败**。证据包括 pending 完成后 native layout 未发布及后续 readback validation、动态+内联混合链销毁顺序错误、录制帧 OOM 的 3 个泄漏对象，以及 layout 双故障无 pending/无 command free。修复后四项通过，FIFO 实测顺序为 IMAGE_VIEW→IMAGE→DEVICE_MEMORY。

第五轮修复聚合 wrapper 绕过：offscreen/MRT destroy 在任何 color/depth wrapper free 前回收 one-shot。非 lost 回收失败保留整个聚合及所有句柄，同一句柄重试；成功只 commit 一次，随后 idle 不得再次回调。明确 lost 的回收路径只摘除 pending，不执行 commit。组合测试用现有 native command/image interop 和空 compute suspend 建立合法 GENERAL 状态，新场景自身无 validation 消息。

新增 `offscreen_pending_destroy_retry`、`mrt_pending_destroy_retry`，旧实现普通测试 **2/2 RED**。独立 RelWithDebInfo+ASan 构建中，两者修复前均实际报告 `heap-use-after-free`：写点在 `vk_texture_transition_commit`，释放点分别在 offscreen/MRT wrapper free；修复后两项及完整 ASan device-lost 套件均通过。运行使用 `ASAN_OPTIONS=detect_leaks=0:halt_on_error=1`，这只关闭 LSan，不作为无泄漏证据；资源释放仍由计数和设备终局断言检查。

GREEN（本机 Apple M2 MoltenVK）：前四轮 26 + 第五轮 2 合计 **28/28 场景通过**。`test_rhi_vk_device_lost`、`test_rhi_vk_alloc_fault`、`test_rhi_vk_present_recovery_logic`、`test_rhi_error_contract`、`test_rhi_wsi_attach`、`test_rhi_frame_lifecycle_contract`、`test_rhi_capabilities`、`test_static_call_order`、`test_vulkan` 合计 **9/9 PASS**，其中真实 MoltenVK 图形 3/3。完整 `test_vulkan` 的 validation gate 为 0，两项 golden MAE=0.33/0.64。无设备仍返回 77，混合 ran/skipped 或任一已创建场景失败均不能记为通过。未做全量构建，本轮未运行 Windows、QNX、core_app GPU 或交换链基准。

这些结果是在真实设备/队列/提交上注入 API 返回码，证明后端控制流与资源生命周期；并未让驱动或 GPU 真正进入 DEVICE_LOST，也不证明 NVIDIA 事件 153、WDDM TDR 或其它硬件根因已经修复。

## 文档

- `docs/design/rhi_runtime_backend.md`：记录锁存与销毁语义、测试覆盖和真实验证边界。
- `docs/testing/cross_platform_matrix.md`：把剪贴板持续失败的处理改为检查 `GetLastError`、`GetOpenClipboardWindow` 和远程剪贴板同步状态；进程仍在运行且测试通过时不得直接归因于 ToDesk。
- `docs/vulkan_support_matrix.md`：更新当前 NVIDIA 驱动与事件 153 的历史观察，区分硬件首次报错原因和后端错误处理修复。

## Linux lavapipe 的 mip 计数修正（2026-12-29）

CI run `52524945793` 的 validation job `162503979605` 在真实 Linux lavapipe 上检出 `mip_wait_retry` 的 `mip pending resources were released more than once`。这里不是确认的生产双重释放：`rhi_texture_destroy` 还会退休纹理自己的 memory，而 `vk_retire` 在帧已完成、非录制且无 pending layout 时可以立即释放。不同驱动/时序下这一步可在 texture destroy 当场发生，因此不能把任何 `memory_free` 增量都归为 mip staging。

回归测试仍精确要求 begin 回收 staging buffer/memory 各一次、真实 driver fence wait 增加且 pending=0；texture destroy 后 staging buffer 不得再次释放、pending 仍为零。纹理自己的 memory 只允许不变或增加一次，设备终局仍要求所有资源归零。原有 fence 注入、提前释放、替换 pending 和最终资源检查均未放宽。独立 scoped 审查确认在当前重复回收必然同时触碰 staging buffer 的路径上没有漏检。

修正后本机普通 focused **9/9 PASS**、RelWithDebInfo+ASan **28/28**；Linux 远端结果以 `docs/Implementation_Status.md` 的最终收据为准。前文“未做全量构建”等语句描述各子任务阶段；本轮随后完成的两个完整 macOS 构建树与 Snowflake 85 项也记录在该状态文档，不回写子任务历史。

## Aggregate attachment 先销毁的别名修正（2026-12-31）

后续审查发现另一类独立于 pending commit 的所有权错误：调用方先通过公开 `rhi_texture_destroy` 销毁 attachment，再销毁 shadow/offscreen/MRT/cubemap-depth 聚合对象，聚合中保存的同一 view/image/memory 会被第二次销毁。typed-handle 查询失败只能防止 wrapper 的堆 double-free，不能阻止 Vulkan 句柄 double-destroy。新增四条真实顺序用例在旧实现均取得失效句柄 validation 和计数 RED。

修复后，各聚合析构在对应 attachment typed slot 已失效时将该别名置为 `VK_NULL_HANDLE`。其它仍存活 slot、未包装/MSAA 资源、framebuffer/render pass、创建失败路径及非 lost 重试保持原语义。slot 换代由带 generation 的 typed lookup 区分，不能把新资源误判为已释放别名。

四条用例以真实 compute dispatch + present 推进回收：shadow 为 **1 view/1 memory**，offscreen 为 **2/2**（color+depth），MRT 为 **3/3**（两 color+depth），cubemap-depth 为 **7 view/1 memory**（六 face view 加共享 depth view）。普通及 ASan/UBSan **32/32 PASS**，validation 为 **0 条诊断**，相关 RHI focused **9/9 PASS**。这里验证的是 attachment/aggregate 销毁顺序，不宣称此前28个正常场景都经过该顺序，也不将其夸大为真实 TDR 或其它平台覆盖。
