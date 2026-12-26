# Runtime backend selection and OpenGL fallback

Status: **delivered with limits** (2026-10-26, branch `sdd/rhi-runtime-fallback`; evidence in §8). Owner decision history: OpenGL is retained permanently as the last-resort fallback and the rendering-comparison reference; the default backend on Linux and Windows is Vulkan; this document adds the **runtime** fallback that was previously only a build-time choice.

## 1. Goal and non-goals

Goal: with `ENGINE_RHI_BACKEND=auto`, one binary contains both the Vulkan and the OpenGL backend. At device creation it tries Vulkan first; if Vulkan device creation fails, it creates an OpenGL device on the **same platform window** and continues with OpenGL for the rest of the process. The choice is explicit and observable.

Non-goals (NOT delivered):
- No fallback after a successful device creation. Device loss, present failure, or a driver crash mid-run does **not** switch backends: all GPU resources would have to be re-created, which is a separate project.
- No switching back to Vulkan at runtime, and no two live devices on different backends.
- D3D12 and Metal are not part of the runtime chain. They stay explicit single-backend builds (`-DENGINE_RHI_BACKEND=d3d12|metal`). The mechanism is generic enough to add them later.
- No change to single-backend builds: explicit `vulkan` / `opengl` / `metal` / `d3d12` builds keep exactly one backend, no dispatch layer, no new overhead.

## 2. Build shapes

| `ENGINE_RHI_BACKEND` | Backends linked | Device creation |
|---|---|---|
| `auto` on Linux/Windows, Vulkan deps + GL available | Vulkan + OpenGL + dispatch | runtime chain `vulkan -> opengl` |
| `auto` with Vulkan deps missing | OpenGL only (as today) | OpenGL, configure-time warning |
| `vulkan`, `opengl`, `metal`, `d3d12` (explicit) | exactly one | requested backend, fail closed |

`ENGINE_RHI_BACKEND_EFFECTIVE` stays `vulkan` for the multi-backend shape (Vulkan is the primary), so shader-variant selection, test registration and receipts are unchanged. A new `ENGINE_RHI_MULTI_BACKEND` compile definition marks the multi-backend shape.

## 3. Dispatch mechanism

The app calls the public `rhi_*` API exactly as before; no app source changes are needed to route calls.

Facts this design relies on (verified 2026-10-26 against `libengine.a`, `libengine_rhi_opengl.a`, `libengine_rhi_vulkan.a`):
- The core (`libengine.a`) and the backends export **disjoint** symbol sets: 72 core `rhi_*` functions, 135 backend `rhi_*` functions (132 at introduction; the merge of origin/master on 2026-10-28 added `rhi_shader_create_path`, `rhi_shader_create_compute_path` and `rhi_cmd_draw_indexed_instanced_base`). The 135 are identical between GL and VK except the VK-only test helpers (see §3).
- The two backend libraries share **no** global symbol outside those 135, so they can be linked into one binary once their API symbols are namespaced.
- No code takes the address of a public `rhi_*` function (verified before this work; the generated binding tables now take the addresses of the namespaced `rhi_gl_*` / `rhi_vk_*` functions, which is the mechanism itself).

Mechanism:
1. `engine/src/rhi/dispatch/rhi_backend_api.txt` lists the 135 backend API names and is the single source of truth.
2. Each backend is compiled with a namespace header (`rhi_gl_*` / `rhi_vk_*`) in the multi-backend shape only. The namespace covers exactly the 135 names; core helpers are untouched.
3. `RHIApi` is a table of 135 function pointers whose types are copied from the public declarations. One table is bound per backend.
4. The public `rhi_*` symbols in a multi-backend binary are small forwarders in the dispatch layer that call through the **active** table. They are real functions, not macros, so public headers do not change and no function-like macro can leak into tests or apps.
5. Before any device is created, the active table is a stub table: every entry logs once and returns a zero/failure value instead of crashing.
6. Creation and destruction of the active table are owned by the runtime module, not by the generic forwarders.

The generated files are committed (no build-time code generation, no new build dependency). A contract test keeps them in sync with `rhi_backend_api.txt`, and an `nm` contract test pins the exported-symbol shape.

## 4. Selection rules

`rhi_device_create(backend, ...)` keeps its explicit meaning: it creates exactly the requested backend if that backend is linked, otherwise fails (`UNAVAILABLE`). It never falls back by itself. On success it installs that backend's table as active.

`rhi_device_create_compiled(window_native, surface_native, display_native, w, h)` is the chain entry used by the apps (`main.c`, `editor_main.c`, `dxx_break_main.c`, `rhi_swapchain_bench.c`):
1. Chain default: `vulkan`, then `opengl`.
2. `BREAK_RHI_BACKEND=opengl|vulkan` restricts the chain to that one backend (reason `explicit-env`). An unknown value logs a warning and uses the default chain.
3. `BREAK_RHI_NO_FALLBACK=1` keeps only the first chain entry.
4. Every failed entry emits `RHIEVT` `fallback` with the backend and result; a successful entry emits `backend_selected` with the backend actually used.
5. If every entry fails, the function returns NULL and the last result is reported. Nothing is partially created: a failed backend create cleans up after itself, as in the single-backend builds.

`rhi_runtime_active_backend()` reports the active backend name (`vulkan` / `opengl` / `none`) for diagnostics and tests. In the multi-backend build `rhi_rollout_compiled_backend()` / `rhi_rollout_compiled_reason()` return the runtime choice once a device exists (see §8); single-backend builds keep the compile-time answer.

Platform coupling: both backends can be created from the same `Platform`. Linux supports native Wayland only in 2.0.0: GL receives the `wl_egl_window` and VK receives the `wl_surface`; Windows gives both the HWND. No window is recreated and no second window appears. Wayland default/fallback/env selection was subsequently verified on a real compositor (2026-11-10); §8 retains the original 2026-10 delivery evidence as history.

## 5. Failure semantics

- Fallback happens only on device-creation failure. Errors after that point keep their current meaning and never trigger a backend switch.
- An explicit backend request that is not linked fails closed; it never silently selects another backend.
- A call made before any device exists returns a failure value from the stub table, with one log line, instead of dereferencing a null table.
- The stub table, the selection logic, and the event sequence are unit-testable without a GPU through injected factory callbacks and a mock table.

## 6. Testing

- `test_rhi_runtime_select` (headless): chain order, primary failure to fallback, all-fail, env restriction, no-fallback switch, unknown env value, event sequence, stub-table behavior, forwarder routing through a mock table.
- `test_rhi_dispatch_contract`: generated files match `rhi_backend_api.txt` (each name exactly once in the table, the forwarders, the namespace headers, and each binding file).
- `test_rhi_multi_backend_symbols`: `nm` shape of the multi-backend libraries and of one app binary (no duplicate public `rhi_*` definitions, backend symbols namespaced).
- Graphics lane: `test_vulkan` still exercises Vulkan in the multi-backend build. A new smoke test creates a real device through `rhi_device_create_compiled`, forces the Vulkan creation to fail through a test hook, and asserts that the resulting device is OpenGL; it also covers `BREAK_RHI_BACKEND=opengl`.
- Existing suites must stay green on single-backend builds (no dispatch) and on the multi-backend default build.

## 7. Documentation obligations

The runbook currently describes runtime fallback configuration that nothing reads. After this lands, the runbook, `docs/cross_engine/graphics_backend_audit.md` finding 5, the Stage 6 todo and the roadmap must describe the mechanism above, including the non-goals in §1.

## 8. Delivered (2026-10-26)

Implementation: `engine/src/rhi/dispatch/` (generated by `engine/tools/gen_rhi_dispatch.py`; `--check` verifies), `engine/src/rhi/rhi_runtime.{h,c}` (chain logic), `engine/src/rhi/rhi_runtime_backends.c` (real Vulkan/OpenGL factories, multi-backend build only), `engine/src/rhi/rhi_backend_namespace.h`. CMake: `ENGINE_RHI_MULTI_BACKEND` (default ON) takes effect only when `auto` resolves to Vulkan on Linux/Windows; `ENGINE_RHI_MULTI_BACKEND_ACTIVE` records the result.

Deviations from §3-§4:
- The active table is an `_Atomic` pointer with acquire/release, and the once-only stub log is an `atomic_flag`: the command-buffer submit thread (`renderer/cmd_buffer.c`) issues `rhi_cmd_*` calls, so a plain global would race.
- `rhi_rollout_set_runtime_selection()` (core) records the chain's choice, so later `RHIEVT` lines (`device_lost`, `present_failure`) name the backend actually in use. Single-backend builds never call it and keep the compile-time answer.
- The VK-only test helpers (`rhi_vk_validation_*`; `rhi_vk_set_alloc_failure_for_test` until 2026-10-28, now compiled only into the `engine_rhi_vulkan_alloc_fault` test variant) are not part of the dispatch table and stay unrenamed in the Vulkan backend.
- `editor` and `dxx_break` now create their device with `rhi_device_create_compiled`. `rhi_swapchain_bench` deliberately keeps explicit per-backend creation: it is a per-backend benchmark and must not silently measure the fallback.

Verified on this host (Linux X11; Vulkan = NVIDIA RTX A5000 through NVK, OpenGL = Mesa 26.2.4 4.6 compatibility):
- Fresh default configure resolves to the multi-backend build; full build exit 0. `engine_demo` carries exactly one public definition per backend API name and 131 namespaced symbols per backend (`test_rhi_multi_backend_symbols`).
- Headless: `ctest -LE 'graphics|fuzz'` 205/205 on the multi-backend tree, 204/204 on an explicit OpenGL tree, 205/205 on an explicit Vulkan tree.
- Graphics on the multi-backend tree: `ctest -L graphics` 8/8, including `test_vulkan` (golden MAE 0.00, Vulkan validation on) and `test_rhi_runtime_fallback_{default,forced,env_opengl}`. Each fallback case clears to magenta on the real window, reads the frame back through the chosen backend, and checks the centre pixel.
- `editor` runs on Vulkan by default and on OpenGL with `BREAK_RHI_FAIL_VULKAN=1`; the log shows `fallback(vulkan)` then `backend_selected(opengl, config-fallback)`.
- ASan + UBSan multi-backend tree: dispatch and selection unit tests and all three real-window fallback cases, zero reports. TSan: three reader threads against 20 000 table swaps, zero reports.
- Unit evidence: `test_rhi_dispatch` 44 checks, `test_rhi_runtime_select` 49 checks; mutations (dropped forwarder, missing rename, mis-routed forwarder, no fallback, ignored env, table not installed, failed create resetting a live device's table to the stub) all fail the tests.
- A failed create restores the previously installed table, so a later failing `rhi_device_create` does not strand a live device on the stub table.
- Real (non-hook) Vulkan failures also fall back cleanly on this host: missing ICD (`VK_ICD_FILENAMES=/nonexistent.json`, fails before the instance), invalid `RE_VK_DEVICE_INDEX` (fails after instance + surface), and an injected depth-memory allocation failure (fails after VkDevice + swapchain on the window). Each renders and reads back on OpenGL; ASan + UBSan report nothing beyond a 13 KB leak inside the Vulkan driver that a normal successful Vulkan run shows too.

Not verified: Windows and Wayland runtime fallback (no such host); CI. The `engine_demo` OpenGL shader link error noted at delivery (`vWorldPos` explicit location with no matching output) was a separate bug in `pbr_clustered_arr.vert` and is fixed (commit `1e09e998`); with `BREAK_RHI_FAIL_VULKAN=1` the full demo scene now runs on OpenGL. The slow GL runs measured at the time (60 frames in about 100 s) were an environment effect, not an engine cost: the GNOME session was screen-locked, and mutter/Xwayland throttles frame callbacks for invisible windows to 1 per second, which a vsync-on `glXSwapBuffers` waits on (a standalone GLX program shows the same 1 swap/s). With the screen unlocked, `engine_demo` on OpenGL runs at the 60 FPS vsync cap, also through the multi-backend forced fallback; Vulkan (MAILBOX present) is not throttled this way.

## 9. Current platform boundary (2026-11-10)

Linux is native Wayland-only in 2.0.0; the X11 delivery evidence in §8 is historical. On a real Wayland compositor, `test_rhi_runtime_fallback_{default,forced,env_opengl}` passed 3/3 with actual rendering/readback: default selected Vulkan, forced failure selected OpenGL, and the environment override selected OpenGL. Windows runtime fallback and the migrated CI workflow remain to be checked on their native runners; this update does not claim them.


## 补充（2026-11-20）：arm64 RenderGraph/RHI 核心验证

arm64 lane 新增 `test_rhi_dispatch`（44 项检查）、`test_rhi_capabilities`（59 例）、`test_rhi_error_contract`（7 例）、`test_rhi_frame_lifecycle_contract`（5 例）和 `test_render_graph`（22 例），统一选择达到六十一项。原生与交叉 focused 均为 5/5，无新增 skip。

这些结果覆盖 dispatch、设备/帧所有权、资源与错误边界、生命周期和 RenderGraph 编译/执行，均使用 headless/stub 路径。选择表达式带局部结尾锚点；本项不构成运行时后端 rollout、真实 OpenGL/Vulkan、WSI、GPU 或画面一致性证据。

## 补充（2026-12-21）：D3D12 声明顺序缺陷与静态调用顺序合同

`18d6127c`（2026-12-16）在 `rhi_d3d12_create_graphics_pso` 中调用新的 `static` 辅助函数 `rhi_d3d12_blend_factor`，却把定义放在调用方之后且没有前向声明。该文件由 `#if defined(_WIN32)` 保护，Linux 门禁不会编译它；远端 `windows-d3d12` 连续 24 次在 Build 步骤失败（`rhi_d3d12.c:3555` 与 `:3609` 的三条 clang 错误），直到本切片才修复。修复是在调用方之前加一行前向声明（与 `rhi_vk.c:4794`、`rhi_d3d12.c:1846` 的既有写法一致），定义、映射与行为均未改变。

新增 `test_static_call_order`（`engine/tests/test_static_call_order.py`，标签 `headless;platform_contract`）以文本方式扫描 `engine/src` 与 `engine/apps` 的 `.c`/`.h`/`.m`/`.cpp`/`.hpp`（当前 1123 个文件），报告在文件内首次声明或定义之前被调用的 `static` 函数，并先运行 16 个内嵌自检。已知边界：只识别第 0 列开始的声明，不展开宏，不把取函数地址视为使用，不记录返回函数指针的函数；参数遮蔽后定义的 `static` 函数会产生误报，当前树中不存在。WARP GPU-runtime 与真机 GPU 步骤在本机仍未运行，构建转绿不等于 GPU 证据。

## 补充（2026-12-24）：读回失败清理、离屏视口与扫描边界

Vulkan 普通纹理和 cubemap 读回在 staging buffer/memory 已创建后若最终 `vkMapMemory` 失败，现在返回前同时销毁 buffer 并释放 memory。真实 MoltenVK 故障注入覆盖两条路径，失败后计数恢复，关闭注入后的像素读回一致，验证层不再报告这两类资源泄漏。测试计数包装位于所有 mip/deferred 回收入口之前，设备销毁后的 buffer/memory 计数必须为 0，避免只覆盖 immediate staging 而高估已释放资源。

D3D12 通用显式视口按当前绑定目标选择方向：交换链保持正高度，离屏/MRT 使用 `TopLeftY=y+h`、负高度，使 NDC -Y 位于内存第 0 行；depth-only 与独立全目标视口保持原行为。macOS 可运行的状态测试覆盖四种目标，真实 Windows D3D12/WARP 仍须由对应工作流验证。

静态调用顺序扫描不再要求续行必须直接以 `name(` 开头，能够识别 `static` 独占一行及声明符括号另起一行的合法多行声明；新增两项自检，原扫描器对这两项均漏报。本轮实际扫描 1125 个文件、0 findings，其余已知文本扫描边界未宣称消除。

## 补充（2026-12-25）：纹理数组绑定失败的内存回收

`rhi_texture_array_create` 将设备内存分配和 `vkBindImageMemory` 失败分开清理。分配成功、绑定失败时同时释放 `VkDeviceMemory` 并销毁 image，避免资源句柄尚未登记就返回导致设备销毁也无法回收。分配失败仍只需销毁 image，后续 image view 和上传失败路径不变。

`test_rhi_vk_alloc_fault` 新增仅测试变体使用的 bind 故障注入，在真实 MoltenVK 设备上检查失败后内存计数回到基线、关闭注入后创建恢复，以及设备销毁后的 buffer/memory 计数为零。发布后端不包含该测试符号。此结果不代表原生 Windows Vulkan 或其他驱动已运行。

## 补充（2026-12-26）：纹理 descriptor pool 的完整集合预算

`333b1dd2` 修正 per-frame Vulkan descriptor pool 的 combined-image-sampler 容量。`rhi_cmd_bind_texture` 每次绑定都会从当前 frame pool 分配一个使用 `desc_layout` 的 set；该布局有 16 个基础纹理描述符，partially-bound 模式下 binding 5 和 10 各由 1 扩为 4，因此每 set 最多 22 个。旧配置同时允许 `maxSets=4096`，却只提供 1024 个 combined-image descriptors，类型容量不能覆盖池声明的集合数。

新预算直接使用同一 `feat_partially_bound` 状态计算：普通模式为 `4096*16=65536`，partially-bound 模式为 `4096*22=90112`；`maxSets`、pool flags、其它描述符类型、布局和 frame reset 均不变。这不是 descriptor set 缓存或绘制合并，也不改变每帧分配模型。

在当前 `e4d372c5` 基线的 Intel TGL GT1 真实 Vulkan 上，1000-draw 阶段可重复产生 **56,000** 条 `VK_ERROR_OUT_OF_POOL_MEMORY`，功能绘制仍报告通过，但最终 validation hard gate 为 **0/1 FAIL（6.51 秒）**。仅改容量后同一用例为 **1/1 PASS（6.70 秒）**，1000-draw 功能断言保持通过，`VALIDATION GATE: 0`；连同 `test_rhi_vk_alloc_fault`、`test_rhi_vk_probe` 的 focused 为 **3/3 PASS（6.80 秒）**。没有修改测试阈值或隐藏 validation 消息。

完整 auto/Vulkan+fuzz 为 **742 = 738 PASS + 4 个既有条件 SKIP + 0 FAIL（543.18 秒）**，fresh OpenGL+fuzz 为 **730 = 726 PASS + 4 SKIP + 0 FAIL（476.56 秒）**；两套 fuzz label 均为 **37/37**。Clang ASan+UBSan 首次启用 LSan 时，两个 GPU 进程功能断言通过但报告相同的 19,527 字节外部模块分配；保留 ICD 映射并关闭 fast unwind 后，栈全部归属 `libnvidia-glcore.so`/`libnvidia-glsi.so` 的 loader 枚举缓存，没有项目帧。复用仓库已有且仅含 NVIDIA 模块的 `core_app_gpu_lsan.supp` 后，真实 Vulkan focused **3/3 PASS（24.95 秒）**；没有关闭 LSan 或扩大 suppression。上述本机证据不替代其它原生驱动、Windows/macOS 或完整 CryENGINE parity 验收。

## 补充（2026-12-26）：present 设备丢失的传播与清理

`rhi_present` 现在把 `vkQueuePresentKHR` 的结果交给 `vk_note_result`，使 `VK_ERROR_DEVICE_LOST` 立即锁存；非成功且非 `VK_SUBOPTIMAL_KHR`/`VK_ERROR_OUT_OF_DATE_KHR` 的返回值记录原始 Vulkan 返回码。RHI 返回分类与现有 swapchain 恢复规则不变。

设备锁存丢失后，`vk_device_wait_idle` 直接返回 `VK_ERROR_DEVICE_LOST`，`vk_wait_frames` 直接返回，`rhi_device_destroy` 跳过逐 frame 的 fence 等待和 command-buffer reset。后续资源销毁、buffer/memory 回收、设备销毁和窗口销毁仍按原顺序执行；健康设备上的等待与 reset 保持原行为。

`test_rhi_vk_device_lost` 复用 `engine_rhi_vulkan_alloc_fault` 的测试专用后端，在真实 Vulkan 设备上注入 present 失败，并通过 Vulkan API 边界的包装统计实际 device-idle、fence-wait 和 command-reset 次数。修复前实测锁存断言失败、lost-device idle 返回成功，销毁的 idle/fence/reset 分别增加 2 次；修复后 `test_rhi_vk_device_lost`、`test_rhi_vk_alloc_fault`、`test_rhi_vk_present_recovery_logic`、`test_rhi_error_contract` **4/4 PASS**，正常 Vulkan/Win32 focused **6/6 PASS**。测试在模拟丢失后显式排空真实 GPU，避免把注入状态留给驱动。测试接口仅在 `BREAK_RHI_VK_TESTING` 下编译，发布后端不包含这些符号。

上述回归验证的是错误传播和清理逻辑。GPU 首次报错对应的硬件/驱动原因仍以实际设备证据为准；事件 153 与 descriptor 容量单变量对照见 `docs/vulkan_support_matrix.md`，完整 Windows 验证记录见 `docs/testing/cross_platform_matrix.md`。
