# Vulkan 支持矩阵

证据等级定义与收据规则见 `docs/rhi_backend_evidence.md`；本表只列 Vulkan 形态的后端，原生 Metal/D3D12 见 `docs/rhi_metal_d3d12_feature_matrix.md`。2.0.0 起 Linux 仅支持原生 Wayland，默认 Vulkan，OpenGL 仅为最后降级与对比基准。CI lane 名为计划 F Task 7 后的六类 lane（`.github/workflows/ci.yml`）；最近旧矩阵全绿 run 保留为历史证据：https://github.com/konyka/break/actions/runs/38990768014 （@3c92a06b，2026-10-17，含 `evidence-receipt-*` 收据 artifact），不代表 2.0.0 Wayland workflow 已经远端执行。

## 最低版本与已用扩展（实际实现，`engine/src/rhi/rhi_vk.c`）

- **最低 Vulkan 版本 = 1.2**：instance `apiVersion = VK_API_VERSION_1_2`（rhi_vk.c vk_init）；shaderc 运行时编译 target env `vulkan 1.2` / SPIR-V 1.5（`shaderc_compile_options_set_target_env`），两端对齐。
- **实例扩展**：`VK_KHR_surface` + 平台 WSI 扩展（由 `platform_vk_required_instance_extensions` 按平台提供：Wayland=`VK_KHR_wayland_surface`、Windows=`VK_KHR_win32_surface`、macOS(MoltenVK)=`VK_EXT_metal_surface`、Android=`VK_KHR_android_surface`）；可选 `VK_EXT_debug_utils`（存在才启用，R438 validation 消息计数）；`VK_EXT_validation_features` 仅在 `BREAK_VK_SYNC_VALIDATION=1` 时请求（同步验证）。
- **设备扩展**：`VK_KHR_swapchain`（必需，缺失 FATAL）；ray-tracing 组（可选，探测 feature_bits 后启用）：`VK_KHR_acceleration_structure`、`VK_KHR_ray_tracing_pipeline`、`VK_KHR_ray_query`、`VK_KHR_deferred_host_operations`、`VK_KHR_pipeline_library`；`VK_KHR_portability_subset`（设备报告即强制启用，缺失且需要时报 FATAL）；`VK_EXT_device_fault`（可选，R576 vendor fault forensics）。
- **只探测不消费**（capability 迁移期字段，`dynamic_rendering_supported` / `synchronization2_supported`）：`VK_KHR_dynamic_rendering`、`VK_KHR_synchronization2`。

## 平台矩阵

| 平台 | Vulkan 形态 | 最低 Vulkan | 证据等级 | 收据 | 已知限制 |
|---|---|---|---|---|---|
| Linux Wayland | 原生（`VK_KHR_wayland_surface`） | 1.2 | GPU_RUNTIME（2026-11-10 本机真实 Wayland，NVIDIA RTX A5000） | `build-remove-x11-vk` graphics 11/11、validation_messages=0、`rhi_receipt_local.json`（`platform=linux-wayland`）；迁移后的 CI lanes 待 push 核查 | CI 使用 Weston + lavapipe 时必须记录实际 passed/skipped，软渲染不计入硬件 GPU 证据 |
| Windows | 原生（Win32 surface；D3D12 已是首选后端，Vulkan 为 fallback 形态） | 1.2 | GPU_RUNTIME + BENCHMARK_COMPARABLE（本机真 GPU benchmark 收据） | 本机 `build-vk/`（RTX 4060 Laptop，`rhi_receipt_local.json` + `docs/receipts/rhi_receipt_windows_vulkan_planf.json` 基线）；CI `lane-headless-windows-clang`（headless 面） | 本机 NVIDIA 混合 GPU 环境性 DEVICE_LOST（规格 §7 登记，见下「已知风险」） |
| macOS | MoltenVK（`VK_EXT_metal_surface`） | 1.2（loader） | GPU_RUNTIME | 本机 M2 133/133（2026-10-13，台账）；CI `lane-native-surface-cocoa`（run 38990768014） | **不计入原生 Metal 证据**（原生 Metal 见特性矩阵文档） |
| iOS | MoltenVK（host-injected CAMetalLayer） | 1.2 | COMPILED | `engine/src/platform/platform_compat.h`（源码审查，2026-10-14 冻结） | 模拟器不计 GPU_RUNTIME；无真机收据（OpenGL 删除闸门 BLOCKED 原因之一） |
| Android | 原生（host-injected `ANativeWindow`，`VK_KHR_android_surface`） | 1.2 | COMPILED | `engine/src/rhi/rhi_vk.c`（host-injected 路径，源码审查） | 需 `ENGINE_ANDROID_NATIVE_WINDOW=ON`；无仓库 runtime/CI 收据 |
| OHOS (HarmonyOS) | — | — | NONE（UNAVAILABLE，fail-closed） | `engine/CMakeLists.txt` harmonyos FATAL_ERROR；`test_platform_compat_harmonyos` | native surface 存在前保持不可用 |
| Proton (Wine/vkd3d-proton) | 兼容层（D3D12 契约在 vkd3d-proton 上的兼容验证） | 1.2（vkd3d-proton 要求 ≥1.3 的功能子集按需） | compat-verified（**兼容参考，不计入 Windows 原生证据**） | `proton-d3d12.yml` workflow；CI `lane-proton`（steamrt sniper 钉 digest 容器构建，周跑，收据 `evidence-receipt-proton`） | SteamRT 缺 Wayland 工具链时 `UNAVAILABLE`，不回退窗口系统；等级不进本表任何行 |
| Steam Deck | 原生（真 GPU，Wayland） | 1.2 | GPU_RUNTIME + BENCHMARK_COMPARABLE（lane 预期；runner 未上线） | `lane-benchmark-steam-deck-vk`（`ENABLE_GPU_LANES` 门控 self-hosted runner；bench 收据 + `hardware_ok` 双门重建 BENCHMARK_COMPARABLE 收据） | 还需配置 `STEAM_DECK_VENDOR_ID` / `STEAM_DECK_DEVICE_ID`；仅 INTEGRATED/DISCRETE 且 ID 匹配，缺配置/unknown/virtual/CPU/ID 不匹配均 UNAVAILABLE 且 lane 失败。当前 runner 未上线，无运行收据（诚实标注，不虚报） |

## 已知风险：NVIDIA 混合 GPU

历史风险登记针对 NVIDIA 616.56，与规格 §7 的记录一致。2026-12-26 本机使用 RTX 4060 Laptop、驱动 **621.01**；先前 Vulkan 失败时段的 Windows System 日志有 4 条 `nvlddmkm` **事件 153**，数据为 `\Device\Video9`、`Error occurred on GPUID: 100`。这些事件与当时的 fence 超时吻合，但没有给出引擎内的首次错误指令，不能据此确定硬件根因。

在同一 Windows 环境中，`0fd84f7e` 的四项 Vulkan 用例通过；仅临时还原 descriptor pool 旧容量后，同一组用例也通过，随后已恢复修复容量。由此排除了“旧容量必然导致本轮故障”的单变量假设，descriptor pool 的独立容量正确性修复仍按 `333b1dd2` 保留。

排查规则：

1. 驱动事件与后端错误处理分开取证。present、acquire、command-buffer end、wait/reset 首次观察到 `VK_ERROR_DEVICE_LOST` 即锁存，并同步公共 `RHI_DEVICE_STATUS_LOST`；后续 begin/end/present 保持 DEVICE_LOST，不再发起 device/fence/queue wait、command-buffer reset 或第二次 present/signal。非 lost 等待错误不得释放仍被 GPU 引用的资源、清 mip/one-shot pending 或进入终局 device slot/shutdown，destroy_ex 必须返回非成功并允许重试。该路径由 `test_rhi_vk_device_lost` 的真实 Vulkan 故障注入覆盖，不能把故障注入结果当成真实硬件恢复证据。
2. 未定位的 `VK_ERROR_DEVICE_LOST` 与 Hi-Z {1,1} 异常先核对原始返回码、验证层、驱动事件及可重复对照，不能仅凭驱动名称推定根因。
3. `TV_ONLY_PSHADOW`/`TV_ONLY_GBUFFER` 隔离门**永久保留**，不得删除或并入 CI；由 `test_vulkan_isolation_gates` 契约测试钉死。当前源码位置以实际搜索为准，旧行号不再作为定位依据。

2026-12-29 Apple M2 MoltenVK 聚焦证据：device-lost **28/28 场景**通过（前四轮 26 + 聚合 offscreen/MRT 2），连同 alloc-fault、present-recovery、error-contract、wsi-attach、frame-lifecycle、capabilities、static-call-order 和完整 test_vulkan 为 **9/9 PASS**；真实图形 3/3，test_vulkan validation gate=0。聚合用例覆盖非 lost 回收失败、同句柄重试、commit 一次及 destroy 后 idle；ASan 修复前实际捕获两类 UAF，修复后完整 28 场景通过。`detect_leaks=0` 仅关闭 LSan，不当作无泄漏证明。AS 仅完成代码接线，本机无 acceleration-structure feature；连续多层 host OOM 的 fail-stop 未实测。新故障在真实驱动 wait 前注入，真实提交保持未完成引用；这验证后端错误处理而非真实 GPU 丢失，未改变上述 Windows/NVIDIA 根因仍未确定的结论。

2026-12-31 Apple M2 MoltenVK 补充：新增 attachment-first 的 shadow/offscreen/MRT/cubemap-depth 四场景，旧实现均实际报告同一 image view/image/memory 的失效句柄二次销毁；解除已失效 texture slot 对应别名后，普通与 ASan/UBSan **32/32** 通过，validation 为 **0 条诊断**，相关 RHI focused **9/9 PASS**。该顺序覆盖公开 attachment 先销毁再聚合销毁，不改变设备丢失与 pending 的既有结论，也不作为真实 TDR、AS 硬件或其它驱动证据。

## 实测数据行（计划 B，2026-10-15）

填写纪律：禁止无收据填表。只有携带收据的 lane 填实测值；其余 lane 标注「本次无收据」，等级沿用上表，数据列待对应 CI 日志（`Vulkan GPU:` 与 `VK: swapchain present mode=` 两行，见 `rhi_vk.c`）补齐。`feature_bits` 位定义见 `rhi.h` `RHIFeatureBits`；`dynamic_rendering_supported`/`synchronization2_supported` 为迁移期「只探测不消费」字段（`rhi_vk.c` vk_init）。

| Lane | adapter（device_type / device_name） | surface format | present mode | feature_bits | dynamic_rendering | synchronization2 | 收据 |
|---|---|---|---|---|---|---|---|
| Windows（本机，GPU_RUNTIME） | discrete(2) / NVIDIA GeForce RTX 4060 Laptop GPU（driver_version=2588573696，NVIDIA 解码 617.42） | B8G8R8A8_SRGB(50) + SRGB_NONLINEAR(0) | IMMEDIATE（vsync=off，images=3） | 0x7（RAY_TRACING_PIPELINE \| RAY_QUERY \| ACCELERATION_STRUCTURE） | 1 | 1 | 2026-10-15 本机 `ctest --test-dir build-vk -R '^test_vulkan$'` 日志行（`Vulkan GPU:` / `VK: swapchain present mode=`）+ 一次性探针打印（feature_bits/device_type/surface format，取完即还原、不入库）+ `build-vk/rhi_receipt_local.json`（`rhi_swapchain_bench`，GPU_RUNTIME，经 `test_rhi_benchmark_receipt_validate` 校验） |
| Linux X11（CI `lane-gpu-runtime-linux-vk`，lavapipe **软渲染**） | 本次无收据 | 本次无收据 | 本次无收据 | 探测逻辑存在（`test_rhi_vk_probe` 全绿，COMPILED 级）+ 运行值待 CI 日志 | 同左 | 同左 | 本机无 Linux 编译环境；需 CI 日志两行（软渲染值不计入硬件 GPU 证据） |
| Linux Wayland（CI `lane-native-surface-wayland`，weston headless） | 本次无收据 | 本次无收据 | 本次无收据 | 同上 | 同上 | 同上 | 同上 |
| macOS MoltenVK（CI `lane-native-surface-cocoa`） | 本次无收据 | 本次无收据 | 本次无收据 | 同上 | 同上 | 同上 | 同上 |

Metal native note: a GPU-wedge timeout can leave a submitted command buffer's
completion handler pending while teardown releases the Metal backend. This
requires a native macOS timeout test before claiming the timeout path safe;
Linux builds intentionally do not claim that coverage.
