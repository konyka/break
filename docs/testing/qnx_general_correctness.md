# QNX general correctness

## 2026-12-04 — Task 1：平台时钟 deadline、EINTR 与未来时间戳

- `time_delta_since(last_us)` 在单调时钟读数小于或等于 `last_us` 时返回 `0.0`，避免未来时间戳触发无符号下溢；`time_microseconds_checked()`、Windows QPC checked clock 与现有失败/溢出测试 hook 保留。
- 普通 POSIX 的 `time_sleep_us(u64)` 保持相对睡眠：`nanosleep` 被 `EINTR` 中断后，以 kernel 写回同一个剩余 `timespec` 续睡，不改用全局绝对 deadline。
- QNX 先读取一次 `CLOCK_MONOTONIC`，将请求微秒规范化到绝对 deadline，再以 `TIMER_ABSTIME` 调用 `clock_nanosleep`；`EINTR` 重试使用同一 deadline，永久错误退出，读时钟失败不进入睡眠。
- Linux GNU/Clang 宿主测试通过链接器 wrap 注入系统调用结果。QNX 模拟目标仅私有定义 `ENGINE_PLATFORM_TIME_QNX_TEST=1`，正式库与 Linux 全局均不定义 `__QNX__`。

### 验证

| 配置 | focused 结果 |
|------|--------------|
| normal | 2/2 PASS，0 FAIL |
| ASan | 2/2 PASS，0 FAIL |
| UBSan | 2/2 PASS，0 FAIL |
| TSan | 2/2 PASS，0 FAIL |

normal 联合回归 `test_platform_time`、`test_platform_time_qnx`、`test_profiler`、`test_mipmap_stream`：4/4 PASS，0 FAIL。

**HOST SIM PASS**：QNX 用例验证了只读一次时钟、跨两次 `EINTR` 保持 `124 s + 1000000 ns` 的同一绝对 deadline、`EINVAL` 只调用一次，以及读时钟 `EIO` 时零次睡眠。

**真实 QNX NOT RUN**：本结果不是 qcc/Neutrino 交叉编译或目标机运行收据。

## 2026-12-04 — Review round 1：`time_t` 秒数边界

QNX deadline 在保留原有 `u64` 纳秒加法/乘法溢出检查之后，先将 `deadline_ns / 1000000000` 保存为 `u64 deadline_seconds`，再执行 `u64 -> time_t -> u64` round-trip；不相等即不睡。因此窄无符号类型截断和窄有符号类型产生负值都不能进入 `clock_nanosleep`。

宿主 64 位 `time_t` 无法自然覆盖 32 位边界，所以只有 `test_platform_time_qnx` 私有定义 `ENGINE_PLATFORM_TIME_QNX_TEST_MAX_TIME_T_SECONDS=4294967295ULL`，模拟 QNX 7.1 32 位 unsigned `time_t` 上限。该宏只在 `ENGINE_PLATFORM_TIME_QNX_TEST` 分支内增加预转换检查，没有替代真实 QNX 的通用 round-trip，也未传入正式 engine 或其他平台。

新增 HOST SIM 边界收据：

- `time_sleep_us(4294967296000000ULL)`（2^32 秒请求）读取一次时钟，但 `clock_nanosleep` 调用为 0；
- `time_sleep_us(4294967172000000ULL)` 到达可表示上限，调用一次睡眠，deadline 为 `tv_sec=4294967295`、`tv_nsec=999500000`，证明并非一律拒绝大值。

Round 1 实际重跑：normal、ASan、UBSan、TSan focused 各 **2/2 PASS，0 FAIL**；normal 两项时钟测试与 profiler/mipmap 联合回归 **4/4 PASS，0 FAIL**。证据仍为 **HOST SIM PASS**；**真实 32 位 QNX NOT RUN**。

## 2026-12-04 — Task 2：my_timer pending 单趟压缩

只替换 `my_timer_manager_fire()` 最外层 pending 提交段：`read_index/write_index` 单趟压缩取代逐项头删，失活项立即释放；首次 heap OOM 后当前项和未扫描项按原顺序保留并重设私有索引，供后续 fire 重试。其他 sweep 使用的 `timer_pending_reindex_from` 保留，Task 1 的两个平台时钟提交及其功能未改，公共 timer API 不变。

### RED / GREEN 正确性证据

Linux GNU/Clang `test_myui_timer_pending` 直接链接真实 `myui_core`，以 `--wrap=my_darray_remove_at` 计数且只在外层 fire 开启 probe；没有为测试修改生产行为。生产修改前，64 个 pending 的顺序断言全部通过，但操作数为 **64**，测试因 `observed_remove_calls != 0u` 失败；生产修改后操作数为 **0**，同一测试通过。48 个早 deadline 和 16 个晚 deadline 的回调逐项符合 deadline 优先、同 deadline 按 ID。

扩展 `timer_pending_heap_oom_preserves_added_timer` 为 8 个独立编号 context：首次 heap OOM 后的第一轮重试真实轨迹为 **[0]**，第二轮为 **[1, 2, 3, 4, 5, 6, 7]**。nested fire、回调取消、lease 和 deferred destroy 由原 window-manager 用例回归。

| 配置 | focused（pending、stress、window-manager） | 其他指定回归 |
|------|--------------------------------------------|--------------|
| normal | 3/3 PASS，0 FAIL | `test_myui_break_pal` 1/1 PASS |
| ASan | 3/3 PASS，0 FAIL | 未额外声明 |
| UBSan | 3/3 PASS，0 FAIL | 未额外声明 |

构建使用 `--parallel 3`，CTest 使用 `--parallel 3`。这些结果是 Linux 宿主 timer 单元/集成回归；**真实 QNX NOT RUN**。

### 性能测量（非门槛）

`test_myui_timer_stress` 仅检查单生产者 10,000 个 pending 全部创建、下一轮全部触发，并报告 7 次外层提交的当前中位数，没有墙钟上限，也未移植旧四生产者测试。本次 Debug 宿主记录：normal **1198 µs**、ASan **3078 µs**、UBSan **1780 µs**。性能数字只描述本次测量；正确性依据是上述 **64→0 操作数**、真实 OOM 顺序、生命周期回归及 sanitizer 结果。

### Fix round 1：失活 pending 的 lease 析构重入

独立评审指出 `[P,Q]` 轨迹：P 在外层 fire 中取消且持有最后 lease 引用，压缩释放 P 时同步执行用户析构；若析构 `my_timer_remove(Q)`，Q 被摘除并释放且 pending 大小缩为 1，旧代码仍按缓存的 `pending_size=2` 读取 `items[1]`。若析构请求 `my_timer_manager_destroy()`，还可能在 P 仍属 pending 数组时 dispose，造成重复释放和 manager UAF。

先添加两个真实 window-manager 回归，生产未改时取得 RED：

- remove-sibling 用例的普通构建在前述 due/fire、回调次数、析构次数与 manager 状态断言后，明确失败于 `guard.duplicate_free is true`；destroy-manager 用例随后实际 SEGFAULT。
- ASan 在 `my_timer.c:700` 报告 `heap-use-after-free`，释放栈为 lease destructor → `my_timer_remove(Q)` → `timer_entry_free(Q)`，与评审轨迹一致。

修复先对失活项执行 `my_darray_remove_at(read_index)` 和 `timer_pending_reindex_from`，确认它已从 manager 可见集合摘除后才 `timer_entry_free`；主循环使用实时 `pending->size`，不再跨用户析构缓存边界。新增私有 `pending_committing` 深度，使提交/sweep 中的 manager destroy 延迟到所有权一致后执行，但 `my_timer_remove(Q)` 仍真实执行并返回 `MY_RET_OK`。活动项继续使用 read/write 压缩，没有恢复逐项头删。

Fix 后普通两个新用例验证：P/Q 回调均为 0、P 析构恰好一次、remove(Q) 成功、后续 due 为 `UINT32_MAX` 且再次 fire 为 0；destroy 变体验证 manager 恰好释放一次。normal、ASan、UBSan focused 均重跑为 **3/3 PASS，0 FAIL**，normal 三项 focused + `test_myui_break_pal` 联合为 **4/4 PASS**。活动 64 项 probe 直跑仍为 **0 次** `remove_at`，OOM 的 **[0] → [1,2,3,4,5,6,7]** 顺序回归通过。证据仍为 Linux 宿主测试；**真实 QNX NOT RUN**。

## 2026-12-04 — Task 3：async_loader 请求堆容量

`ASYNC_MAX_REQUESTS` 保持 1024，`ASYNC_HEAP_SIZE` 改为直接引用它，并以 `_Static_assert(ASYNC_HEAP_SIZE >= ASYNC_MAX_REQUESTS)` 固定“每个请求槽都能进入 pending heap”的容量契约。completion queue、slot CAS、取消、shutdown、请求调度和日志级别均未修改，Task 1/2 修复保留。

新增 `test_async_loader_heap_capacity`：fake VFS 只替换 I/O 边界，真实 heap、单个 I/O worker 和 completion 实现保持不变。首个 gate 请求进入 fake read 后阻塞，主线程不调用 `async_loader_tick`，继续各提交一次 1023 个 payload，不重试被拒绝请求。所有功能断言都推迟到释放 gate、tick drain、loader/decode shutdown 和 fake 锁销毁之后；目标设置 `RUN_SERIAL TRUE` 与 `TIMEOUT 60`。

### RED / GREEN 与四配置验证

生产修改前，normal 确定性输出为 **gate=1、accepted=257、callbacks=257、pending=0、drained=1**，随后因 `accepted != 1024u` 失败；shutdown 已正常完成，没有因 RED 断言提前返回而遗留 worker。最小实现后，同一普通二进制输出 **accepted=1024、callbacks=1024、pending=0、drained=1**，并验证全部接受 ID 非零且两两唯一。

| 配置 | selected | PASS | FAIL | 范围 |
|------|----------|------|------|------|
| normal | 3 | 3 | 0 | heap_capacity、async_loader、mipmap_stream |
| ASan | 3 | 3 | 0 | 同上，leak detection 与 halt-on-error |
| UBSan | 3 | 3 | 0 | 同上，halt-on-error |
| TSan | 3 | 3 | 0 | 同上，halt-on-error |

所有构建使用 `--parallel 3`，最终 CTest 使用 `--parallel 3 --output-on-failure --no-tests=error`；四配置均为 `100% tests passed, 0 tests failed out of 3`。没有通过重试请求、重跑失败用例或放宽等待来取得结果。以上为 Linux 宿主单元/集成证据；**真实 QNX NOT RUN**。

## 2026-12-04 — Task 4：OpenGL depth cubemap 销毁

`rhi_cubemap_depth_fbo_create()` 将 depth texture slot 登记为 `RHI_RES_CUBEMAP`，旧销毁路径却按 `RHI_RES_TEXTURE` 查找。查找失败后仍释放 depth slot，因此只看 `rhi_device_resource_usage()` 会假绿，而真实 GL texture name 和对应 `GLTextureData` 遗留。生产修复只把该 lookup 改为 `RHI_RES_CUBEMAP`；FBO 删除、FBO bind cache invalidation、texture-unit cache invalidation、deferred retire 和 depth slot 所有权框架均未改。

`test_rhi_backend_internal_contract` 现在截取的仅是 `rhi_cubemap_depth_fbo_destroy()` 函数区间，并要求其中存在 `dev, fbo->depth_tex, RHI_RES_CUBEMAP`。生产修改前该项确定性 RED；修改后通过。

`test_rhi_wayland_runtime` 新增真实 EGL/GL 生命周期用例，没有引入 X11 依赖。每轮保存 `RHIResourceSlot` 和其中 `GLTextureData.gl_tex` 的 name 字节，以 `glIsTexture` 验证创建时为 `GL_TRUE`；destroy 后实际执行 `rhi_frame_begin/end/present` 推进 deferred retire，再要求 name 为 `GL_FALSE`、整个 `RHICubemapDepthFBO` 清零且 resource usage 回到基线。共执行 32 轮，不能只凭 usage 通过。RED 路径每轮先 `glDeleteTextures` 删除遗留 name 并释放遗留 slot payload，再执行最终断言；设备与 platform 也在断言前销毁。

### RED / GREEN 与三配置验证

Fedora Wayland 会话和真实设备均可用，运行不是 77/SKIP。设备为 **Mesa Intel(R) UHD Graphics (TGL GT1)，OpenGL 4.6 Core，Mesa 26.2.7**。未修复实现的 runtime RED 在 32/32 轮都打印 `leaked GL texture`，最终 `live_after_destroy != 0u`；同一轮源码合同也因要求 CUBEMAP lookup 而 RED。单行修复后普通 runtime 的 damage、depth cube lifetime、f16 cubemap 三个子测试全部通过。

| 构建目录 | 配置 | 最终 selected | PASS | FAIL | 真实 runtime |
|---|---|---:|---:|---:|---|
| `build-p5-gl` | Debug OpenGL + Wayland | 2 | 2 | 0 | 3/3 子测试，32/32 生命周期 |
| `build-p5-gl-asan` | 同上 + ASan | 2 | 2 | 0 | 同上，显式 `detect_leaks=1` |
| `build-p5-gl-ubsan` | 同上 + UBSan | 2 | 2 | 0 | 同上，halt-on-error |

每项 selected=2 都是 `test_rhi_wayland_runtime` 与 `test_rhi_backend_internal_contract`，最终三配置均为 `100% tests passed, 0 tests failed out of 2`。ASan 首次运行在三个功能子测试已经 PASS 后，额外报告 6509 字节外部 vendor 分配；完整堆栈归因于 `libEGL_nvidia.so` 初始化缓存。CTest 复用仓库已有 `core_app_gpu_lsan.supp` 的 NVIDIA-only 模块规则及 `fast_unwind_on_malloc=0` 后通过，直接运行显示 135 次命中全部来自 `libEGL_nvidia.so`，没有抑制引擎静态代码，也没有修改系统 Mesa。

以上静态合同和真实 GL 证据仅覆盖本机 Fedora Wayland/OpenGL。**真实 QNX NOT RUN**；Win32/WGL、其他 compositor/GPU/驱动和完整 CTest 套件 NOT RUN。Task 1–3 文件及行为未改。

## 2026-12-04 — Task 5：软件光栅极端浮点、尺寸与插值 UB

`my_vgcanvas_soft.c` 新增统一的 `soft_float_to_i32()`：NaN 转为 0，大于等于 `2147483648.0f` 的值饱和为 `INT32_MAX`，小于等于 `-2147483648.0f` 的值饱和为 `INT32_MIN`，其余值保持原有截断转换。`soft_floor_i32()`、`soft_ceil_i32()` 和 `soft_round()` 复用该边界；`soft_rect_extent_i32(a,b)` 先以 `int64_t` 求 `b-a`，再通过 `my_rect_offset_i32(0, difference)` 饱和，没有把 origin 与 extent 混为同一参数。

既有直接转换已在原调用点替换，覆盖 span、AA0/AA2 fill/stroke、fill/stroke/rounded rect、clip/reset clip、round cap/join disk、字体 device size 与测量、line parity、BGRA8888/MONO image 以及 `sample_bilinear()` 的 `fx16/fy16`。image 源坐标在乘法前先把目标坐标差提升为 `int64_t`，返回值再饱和。正常双线性 16.16 坐标与 1/256 权重量化公式未改。

### RED / GREEN

新增六组真实 backend 用例：rect、path AA0、path AA2、BGRA8888 image、MONO image、字体测量。直接 NaN/±Inf scale/translation 仍必须返回 `MY_RET_INVALID_PARAMS`；有限 `FLT_MAX` 的累加与乘法用于在光栅内部形成 Inf/NaN，矩形覆盖 `[-3e9,+3e9]`。每个子场景均 save/restore、恢复 scale=1、清出已知背景后绘制红色矩形并断言目标像素；MONO 以全 1 背景验证红色 luma threshold 将目标位清 0，不是只检查进程未崩溃。

生产修改前，普通配置新增 suite 实际为 **1/1 CTest PASS**，没有假定或断言 x86 的越界 cast 结果。UBSan 按简报命令得到 **1/1 FAIL**，首个有效诊断为：

```text
my_vgcanvas_soft.c:571:7: runtime error: signed integer overflow:
-2147483648 + -1 cannot be represented in type 'int'
#0 soft_fill_circle
#1 soft_stroke
#2 my_vgcanvas_stroke
#3 soft_test_extreme_path
#4 test_soft_path_aa0_extreme_transforms_are_bounded
```

该 RED 发生在前面 44 项既有/新增用例已通过之后，不是编译错误、超时或人为崩溃。修复后同一 UBSan 目标为 **1/1 PASS**。针对这条同路径诊断，circle 的圆心偏移、半径平方和行端点使用 64 位运算，行扫描仍由 clip 限制；rect/span 的相邻端点运算也避免饱和后再次触发有符号溢出。

BGRA 正常像素夹具以 2×2 红/绿/蓝/白源图双线性绘制到 4×4，固定断言 `(1,1)` 的 BGRA 字节为 **`[64,64,159,255]`**，即 RGBA `(159,64,64,255)`；它在修复后的 normal/ASan/UBSan 均通过。原 backend 的 rect、path、MONO dither、文字和 capability 用例也全部保留。

### 三配置验证

构建使用 `--parallel 3`，CTest 使用 `--parallel 3 --output-on-failure --no-tests=error`；ASan 显式 `detect_leaks=1:halt_on_error=1`，UBSan 显式 `halt_on_error=1:print_stacktrace=1`。

| 构建目录 | selected | PASS | FAIL | CTest 原始摘要 | Total Test time |
|---|---:|---:|---:|---|---:|
| `build-p5-normal` | 2 | 2 | 0 | `100% tests passed, 0 tests failed out of 2` | 0.42 s |
| `build-p5-asan` | 2 | 2 | 0 | `100% tests passed, 0 tests failed out of 2` | 0.79 s |
| `build-p5-ubsan` | 2 | 2 | 0 | `100% tests passed, 0 tests failed out of 2` | 0.19 s |

每项 selected=2 均为 `test_myui_vgcanvas_backend` 与 `test_myui_window_manager`。没有整文件覆盖历史 soft canvas，没有引入 RGBA8888/Screen 能力或无关渲染重构，Task 1–4 修复保留。以上为 Linux 宿主 focused 证据；**真实 QNX NOT RUN**，完整 CTest、其他架构及 Windows NOT RUN。

### Fix round 1：饱和 font size 后的文字坐标组合与 nearest 覆盖

评审指出第一轮只保护 `soft_dev_font_size()` 的转换，font size/ascent/top 饱和到 `INT32_MAX` 后，glyph 坐标仍在 clip 前以 int32 组合。现有 font 用例因此扩展为真实 shaped 和 unshaped 两次 `draw_text("A",1,1)`：unshaped 使用没有 shape slot 的既有 test-font 变体，强制走 `soft_draw_cp()` fallback；两个子场景均恢复 scale=1 并执行红色像素探针，没有新增测试组。

生产修改前，带 shaped/unshaped draw 的普通 backend 实际 **1/1 PASS**。UBSan halt-on-error 确定性 **1/1 FAIL**，首个栈为：

```text
my_vgcanvas_soft.c:1396:12: runtime error: signed integer overflow:
2147483647 + 2147483647 cannot be represented in type 'int'
#0 soft_draw_shaped_glyph
#1 soft_draw_text
#2 my_vgcanvas_draw_text
#3 test_soft_font_measurement_extreme_scale_recovers
```

以可恢复 UBSan 直跑继续执行后，unshaped 也在 `soft_draw_cp:1350` 得到同一 `INT32_MAX + INT32_MAX` 诊断，栈经 `soft_draw_text:1470`。这两条诊断分别证明 shaped/unshaped 新覆盖有效；正式 RED 仍以 halt-on-error 的 CTest 失败为准。

最小修复只改 `soft_draw_cp()` 和 `soft_draw_shaped_glyph()` 的坐标组合：`gx` 用 `my_rect_offset_i32(rounded_pen,bearing_x)`；`gy` 在 `int64_t` 中组合 ascent、bearing_y 和 shaped offset_y 后一次饱和；每行 `dy` 用 `my_rect_offset_i32(gy,row)`。font 公共 API、shape 选择、pen advance、clip/blend 和返回码未改。正常 unshaped 12px 夹具断言 `(0,11)` RGB 为白色，既有 shaped 正常像素用例继续通过。

BGRA image 用例在原 bilinear 场景全部完成后切换到 NEAREST：正常 2×2→4×4 的 `(1,1)` 固定为红色、`(3,3)` 固定为白色，随后以 scale=`FLT_MAX` 绘制并进入非 MONO nearest 源坐标差商，最后恢复红色探针。原 bilinear `[64,64,159,255]` 量化断言保持且先执行，没有被 nearest 替换。

最终 normal、ASan、UBSan 的 backend 直跑均为 **51 passed / 0 failed / 51 total**；三配置 `test_myui_vgcanvas_backend + test_myui_window_manager` CTest 均为 **2/2 PASS，0 FAIL**。构建与 CTest 继续使用并行 3，直接非有限公共 transform 输入仍返回 `MY_RET_INVALID_PARAMS`。本轮不重写其他光栅路径，验证边界仍仅限 Linux 宿主 focused 测试。

## 2026-12-04 — Task 6：chart visual map 精确插值与极端范围

生产修改只涉及 `chart_interpolate_channel()`、`chart_visual_color()` 和 `chart_draw_visual_map()`。RGBA 各通道先以带符号 `int` 计算 `high-low` 和截断插值，再限制到 0–255，不再把负浮点增量转换为 `uint8_t`。非有限配置端点或 value 使用既有 fallback；有限 float span 保留原归一化与 legend 乘法顺序，只有有限端点的 float span 相减溢出时才用 `long double` 归一化并计算 legend 段中点。公共 API、series/range 校验、其他 chart 模式及 hover/index 逻辑均未修改。

### 精确像素 RED / GREEN

三项新用例均通过真实 `my_chart`、LCD 和 software canvas 绘制，不用容差或生产 helper 生成期待值：

- 普通 `[0,100]`、`F1E1D1FF → 102030FF`：heatmap 的 `-1/0/50/100/101` 在 `(69,92)/(122,92)/(175,92)/(228,92)/(281,92)` 严格为 **`F1E1D1FF/F1E1D1FF/818181FF/102030FF/102030FF`**。
- 下降蓝色通道 `000001FF → 000000FF`：值 `0/0.5/1` 在 `(86,92)/(175,92)/(264,92)` 严格为 **`000001FF/000001FF/000000FF`**，中点 `(175,92)` 保持 **`000001FF`**。
- 极端 `[-FLT_MAX,FLT_MAX]`：scatter 的 `-FLT_MAX/0/FLT_MAX` 在 `(42,154)/(175,92)/(308,30)` 严格为 **`F1E1D1FF/818181FF/102030FF`**。同一真实 paint 中，legend 第 8/9 段（零基索引 7/8，归一化位置 `15/32`、`17/32`）在 `(257,35)`、`(263,35)` 严格为 **`888786FF`、`7A7B7CFF`**，因此极端 legend 确实经过 `chart_draw_visual_map()`，不是只测数据点。

只添加测试后，normal 与 UBSan 均成功构建，但 `test_myui_chart` 均为 **1/1 CTest FAIL**，内部原始摘要均为 **58 passed / 3 failed / 61 total**。两种构建的实际 RED 相同：普通高端点得到 `112130FF`（应 `102030FF`），下降高端点得到 `000100FF`（应 `000000FF`），极端中点得到 `F1E1D1FF`（应 `818181FF`）。旧实现的下降中点在断言高端点之前已经通过，没有把它虚报为普通行为失败；当前 UBSan 配置也未打印 float-cast-overflow 栈，RED 依据是真实精确像素失败。

最小修复后，同一 UBSan chart 目标先单独通过；最终三配置联合回归如下，构建和 CTest 均使用并行 3：

| 构建目录 | selected | PASS | FAIL | CTest 原始摘要 | Total Test time |
|---|---:|---:|---:|---|---:|
| `build-p5-normal` | 3 | 3 | 0 | `100% tests passed, 0 tests failed out of 3` | 0.03 s |
| `build-p5-asan` | 3 | 3 | 0 | `100% tests passed, 0 tests failed out of 3` | 0.05 s |
| `build-p5-ubsan` | 3 | 3 | 0 | `100% tests passed, 0 tests failed out of 3` | 0.03 s |

每项 selected=3 均为 `test_myui_chart`、`test_myui_chart_group`、`test_myui_echart_adapter`。ASan 显式使用 `detect_leaks=1:halt_on_error=1`，UBSan 显式使用 `halt_on_error=1:print_stacktrace=1`。以上为 Linux 宿主 focused 证据；**真实 QNX、完整 CTest、Windows 和非 x86 宿主 NOT RUN**。Task 1–5 文件及修复保留。

## 2026-12-04 — Task 7：QNX crash 线程 ID 与信号掩码

QNX `bc_thread_id()` 现在返回 `(u64)(uintptr_t)pthread_self()`。现有 crash child 的公共 record 校验在 QNX 接受主线程 ID 1，不要求 Linux TID==PID，也不要求 Linux-only registers、stack window 或 `/proc/self/maps` modules。Linux 继续使用 kernel TID，macOS 继续使用 `pthread_threadid_np`。

QNX install/uninstall 的 mask 操作全部位于 normal context。install 在 handler 替换前查询并保存初始 mask，屏蔽 `SIGSEGV/SIGABRT/SIGILL/SIGFPE/SIGBUS`，完成 pre-opened fd、旧 action、one-shot guard 与 installed 状态后再恢复保存 mask。第四个 handler（`SIGFPE`）注入失败时，已安装项按 `SIGILL → SIGABRT → SIGSEGV` 逆序恢复，然后恢复 mask、关闭 inbox fd，`break_crash_is_installed()` 保持 false。初始 mask 查询失败时没有任何 handler 安装，inbox fd 也关闭。

uninstall 先临时屏蔽五类信号，对全部五项设置 noop `SIG_IGN` action，再恢复全部旧 action，最后 `SIG_SETMASK` 恢复安装时保存的 mask 并关闭 fd。async-signal-safe handler 的既有 restore-and-die 尾部未增加任何 mask 操作。Linux/macOS install/uninstall 路径未改。

### 私有 HOST SIM 与四个场景

仅 `test_break_crash_qnx_sim` executable 定义 `BREAK_CRASH_QNX_SIM=1`，直接编译正式 `break_crash.c` 并 wrap `sigaction`、`sigprocmask`、`pthread_self`。正式 archive 没有该宏、没有链接依赖或新增公共符号；Linux 全局和正式库均不定义 `__QNX__`。

1. fork child 安装真实 crash handler 并由 `SIGABRT` 终止，parent 从 spool 恢复并解析真实 record，断言其 TID 等于注入的非零 `0x12345678`，不是只测 helper 或 mock 返回值。
2. 初始 mask 中 `SIGUSR1` blocked、`SIGSEGV` unblocked；安装后保持该状态。安装后再把当前 mask 改为仅 `SIGUSR2`，卸载必须恢复最初的 `SIGUSR1` 状态，并验证全部 noop 在任何旧 action 之前、保存 mask 的恢复在最后一个旧 action 之后。
3. 第四个 `sigaction` 安装失败，验证三次逆序回滚及真实 action 查询一致、初始 mask 恢复、`/proc/self/fd` 中无 inbox 泄漏、`break_crash_is_installed()==false`。
4. 初始 mask 查询注入 `EIO`，验证安装返回 false、零次 handler 安装、无 inbox fd 泄漏且 installed 为 false。

target contract 将 `src/crash/break_crash.c` 的提及数固定为 2，并要求第二次只能来自精确的 `test_break_crash_qnx_sim` 源列表；SIM 宏、三个 wrap 和 CTest 注册均有合同。正式 `break_crash` archive 规则未放宽：一个 TU、零链接依赖、39 个公共符号。CMake 的旧注释由 36 修正为 39。

### RED / GREEN

生产 `break_crash.c` 修改前，旧生成树首次构建因尚未重配置而没有新 target；按原缓存重配置后测试成功编译并取得真实行为 RED：

```text
[1] record_tid != injected_nonzero_pthread_id
[2] mask_queries_at_install != 1
[3] queries != 1
[4] installed is true
=== Results: 0 passed, 4 failed, 4 total ===
0% tests passed, 1 tests failed out of 1
```

首个失败是真实 recovered record 仍写 Linux TID，而非注入的非零 pthread ID；其余分别证明旧实现没有初始 mask 事务并忽略查询失败。最小生产修改后，同一 SIM 直接运行结果为 **4 passed / 0 failed / 4 total**。

最终每个配置均执行：

```sh
cmake --build "$b" --parallel 3 --target test_break_crash_qnx_sim test_break_crash
ctest --test-dir "$b" --parallel 3 --output-on-failure --no-tests=error \
  -R '^(test_break_crash_qnx_sim|test_break_crash|test_break_crash_target_contract)$'
```

| 构建目录 | selected | PASS | FAIL | CTest 原始摘要 | Total Test time |
|---|---:|---:|---:|---|---:|
| `build-p5-normal` | 3 | 3 | 0 | `100% tests passed, 0 tests failed out of 3` | 0.59 s |
| `build-p5-asan` | 3 | 3 | 0 | `100% tests passed, 0 tests failed out of 3` | 0.25 s |
| `build-p5-ubsan` | 3 | 3 | 0 | `100% tests passed, 0 tests failed out of 3` | 0.62 s |

生成树核对显示 SIM `C_DEFINES` 只有 `BREAK_BUILD_ID` 与 `BREAK_CRASH_QNX_SIM=1`，正式 `break_crash` 的 `C_DEFINES` 为空；SIM link line 仅含要求的三个 wrap。没有 SKIP、超时或 sanitizer 报告。

**HOST SIM PASS**：上述结果只覆盖 Linux GNU 宿主上的 QNX 分支与故障注入。**真实 QNX TID/mask NOT RUN**；没有 qcc/Neutrino 交叉编译或目标机运行收据，完整 CTest、Windows 和非 x86 宿主也 NOT RUN。Task 1–6 修复保留。

### Fix round 1：action 严格分类与全文件宏隔离门禁

本轮不改变已通过的 crash 产品行为，只修复评审指出的两个测试 Important。

第一处原 wrapper 把所有不同于旧 action 的值都归为 noop，且完全跳过 IGN 时 `noop_restore_index=-1`、`old_action_restore_index=0`，旧断言 `-1 < 0` 反而通过。现在卸载期间的每次 `sigaction` 都严格分为：无 `SA_SIGINFO` 且 handler 精确为 `SIG_IGN`、对应该信号旧 action、unexpected；NULL query、其他信号及其他 action 都计入 unexpected。测试断言恰好五次 IGN、五次旧 action、零 unexpected，IGN 与旧 action 的五位信号位图均为 `0x1f`，并要求所有 IGN 在首个旧 action 之前。

临时从生产 uninstall 完全删除 noop 构造与五次 `SIG_IGN` 安装循环后，normal SIM 成功构建并取得真实 RED：

```text
uninstall_ignore_count != SIM_CRASH_SIGNAL_COUNT
=== Results: 3 passed, 1 failed, 4 total ===
```

逐字恢复后，生产 `break_crash.c` 的 SHA-256 在变异前后均为 `18d48e2059fc190859770d9748efc06b225b2c19d0ce71e3e3804d406c4704ed`，`git diff --exit-code HEAD -- engine/src/crash/break_crash.c` 返回 0，同一 SIM 恢复 **1/1 CTest PASS**。变异未提交。

第二处原合同只检查第一个正式库小块，不能发现块外目录级宏或其他 target 宏。新合同在完整 `engine/CMakeLists.txt` 中要求唯一精确匹配的 `test_break_crash_qnx_sim PRIVATE ... BREAK_CRASH_QNX_SIM=1 ...` 定义，先从完整文本移除该唯一定义，再拒绝剩余任何 `BREAK_CRASH_QNX_SIM`。原 archive 1 TU、零依赖、39 符号和精确 SIM target 检查全部保留。

临时在正式库块外添加目录级 `add_compile_definitions(BREAK_CRASH_QNX_SIM=1)` 后，target contract 确定性 RED：

```text
BREAK_CRASH_QNX_SIM outside the precise QNX SIM PRIVATE definition is forbidden
0% tests passed, 1 tests failed out of 1
```

移除该变异行后，`engine/CMakeLists.txt` 的 SHA-256 在变异前后均为 `3874889ab2259a29cb8eb90ee2f4097b0fed20b1cee31b28fe2475fe9edc88d0`，对 HEAD 的该文件 diff 为空，contract 恢复 **1/1 PASS**。变异同样未提交。

Fix round 1 最终 normal、ASan、UBSan 均重新构建并运行 `test_break_crash_qnx_sim + test_break_crash + test_break_crash_target_contract`，构建/CTest 并行 3，结果分别为 **3/3 PASS、0 FAIL**（Total Test time：0.61 s / 0.19 s / 0.62 s）。生产 `.c` 与 `engine/CMakeLists.txt` 均不在本轮差异中；证据仍为 **HOST SIM PASS**，真实 QNX **NOT RUN**。

## 2026-12-04 — Task 8：FPS 使用原始墙钟 delta

`engine_frame()` 的 FPS 累加输入由钳制后的 `delta_time` 改为 `raw_delta_time`。模拟步长仍最多为 0.1 秒，原始墙钟帧间隔不钳制；limiter、host poll、帧推进顺序和 `%.0f FPS` 日志格式均未修改。`engine.h` 与 `docs/Engine_Modules.md` 明确区分两种 delta 及 FPS 统计语义。

### Fake-clock RED / GREEN

`test_engine_mobile_host` 的 fake clock 增加可配置步长，默认仍为每次 16 ms。新增 `fps_uses_raw_wall_delta_when_simulation_delta_is_clamped`：目标帧率为 0，每次 clock read 前进 300 ms，一帧读取两次，因此原始墙钟间隔为 0.6 秒。精确断言要求 `raw_delta_time=0.6`、`delta_time=0.1`、`fps_accum=0`、`fps=1/0.6`、`fps_frames=0`。测试先保存实际状态，再恢复 16 ms 步长并执行 `engine_shutdown()`，最后才断言，避免 RED 的提前返回泄漏资源或污染其他测试。

生产修改前，normal 成功构建并取得真实行为 RED：`raw_delta_time` 与 `delta_time` 断言已通过，随后失败为 `fps_accum != 0.0 (diff=0.1)`；旧实现因此只有 `fps_frames=1` 且 `fps=0`。内部摘要为 **3 passed / 1 failed / 4 total**，CTest 为 **0/1 PASS**；shutdown 日志出现在失败断言之前。单行修复后，同一 normal 目标先取得 **1/1 CTest PASS**。

### 三配置验证

| 构建目录 | selected | PASS | FAIL | CTest 原始摘要 | Total Test time |
|---|---:|---:|---:|---|---|
| `build-p5-normal` | 2 | 2 | 0 | `100% tests passed, 0 tests failed out of 2` | 0.01 s |
| `build-p5-asan` | 2 | 2 | 0 | `100% tests passed, 0 tests failed out of 2` | 0.01 s |
| `build-p5-ubsan` | 2 | 2 | 0 | `100% tests passed, 0 tests failed out of 2` | 0.01 s |

每项 selected=2 均为 `test_engine_mobile_host` 与 `test_engine_lifecycle`。构建与 CTest 均使用并行 3；ASan 使用 `detect_leaks=1:halt_on_error=1`，UBSan 使用 `halt_on_error=1:print_stacktrace=1`。无 SKIP、超时或 sanitizer 报告，Task 1–7 修复保留。

以上为 Linux 宿主 focused 证据；**真实 QNX、完整 CTest、Windows 和非 x86 宿主 NOT RUN**。

## 2026-12-04 — Task 9：timer pending 提交期间重入 fire

最终总审发现前置 active 的所有权窗口：pending 为 `[A(active),P(inactive lease)]` 时，A 已进入 heap，但在外层提交完成前仍留有逻辑 pending 槽位。P 摘除并释放时，最后 lease unref 执行用户析构；旧 fire 入口未检查 `pending_committing`，析构中的嵌套 fire 可再次提交 A，使同一 entry 在 heap 中出现两份，后续销毁发生 UAF/double-free。

新增 `timer_pending_active_before_lease_rejects_reentrant_fire`：真实执行 P 析构和嵌套 fire，直接检查提交后的 heap/pending 基数，再检查 A 回调一次、P 不回调、manager/A 无重复释放。生产未改时 normal 确定失败为 `heap_size_after_commit != 1u`；ASan 在重复 A 的 `timer_free_array → timer_entry_free → timer_index_remove` 路径报告 heap-use-after-free。

新增 `timer_pending_heap_oom_rejects_reentrant_fire_and_preserves_retry`：leading active 先占满 heap，A 首次 heap push OOM，P 属于未扫描尾部；P 在既有 sweep 释放并重入 fire。修复前 normal 确定失败为 `state.nested_fired != 0u`。GREEN 要求嵌套 fire 返回 0、首次 OOM 后 heap=8/pending=1、leading/A 均未提前回调；恢复分配后第一轮重试只执行 leading 并提交 A，第二轮只执行 A，最终两者各一次、P 零次。

最小生产修复只在 `my_timer_manager_fire()` 入口增加 `pending_committing != 0u` 时返回 0。普通 callback 的 nested fire 不受此条件影响；既有 sibling remove 和 manager destroy 重入修复不变。deferred dispose 仍在提交深度 decrement 后且为 0 时才执行，新 guard 使提交期间的重入 fire 无法绕入另一条 dispose 路径。

构建与 CTest 均使用并行 3：normal、ASan、UBSan 的 `test_myui_timer_pending + test_myui_timer_stress + test_myui_window_manager` 各 **3/3 PASS，0 FAIL**；normal 上述三项加 `test_myui_break_pal` 为 **4/4 PASS，0 FAIL**。活动 64 项 probe 直跑仍为 **0 次** `remove_at`；既有 OOM `[0] → [1..7]`、deadline/ID、nested fire、lease 和 deferred destroy 回归全部保留。按要求未跑全量；**真实 QNX NOT RUN**。

## 2026-12-04 — P5 最终整合矩阵

被测代码为 `02ad80e634afd10fbdb2a8525771b0fa5714f3d0`。八项实现均通过逐任务独立评审；全分支总审发现的 pending 提交期重入 fire 已通过普通及 OOM 两个针对性 RED、最小 guard 和 scoped re-review 关闭。

- 普通非图形/非 fuzz/非 GPU/非音频设备：**489 selected、485 PASS、4 documented SKIP、0 FAIL、0 意外 Not Run**，178.71 秒。跳过仅为 D3D12 依赖门及三个 Core App nm 工具能力合同。
- 普通完整 fuzz 标签（当前配置未启用 Snowflake）：**29/29 PASS**，7.03 秒；未注册的 Snowflake 专属目标不计入该数量。未修改的 `test_lod_skin` 另为 **1/1 PASS**，3.84 秒，不据此宣称新优化性能。
- ASan+leak：普通集合同样为 **489 selected、485 PASS、4 documented SKIP、0 FAIL**，181.05 秒；fuzz **29/29 PASS**，9.22 秒，无地址或泄漏报告。
- UBSan 跨八项实现 focused：**19/19 PASS**，1.35 秒，无运行时诊断。
- TSan 时钟与异步加载 focused：**5/5 PASS**，3.47 秒，无线程诊断。
- 真实 Wayland/Intel Mesa GL：普通、ASan、UBSan 的 `test_rhi_wayland_runtime + test_rhi_backend_internal_contract` 各 **2/2 PASS**，分别 0.70、1.20、0.88 秒；runtime 每次均为 3/3 子测试、32/32 cubemap 生命周期、0 SKIP。ASan 继续使用既有 NVIDIA-only 外部模块 LSan 抑制，不抑制 engine/test 分配。

以上为当前 Linux 宿主及真实本机 GL 证据。QNX clock/crash 仅为 HOST SIM；真实 QNX SDP、交叉编译、Neutrino TID/mask、物理 Screen/GPU、Windows、非 x86 和 P6–P10 均保持 NOT RUN 或后续计划，不因 P5 合入而关闭。

## 2026-12-04 — Crash/QNX 推送后跨平台 CI 回归

Run `47266568592` 的九个 Linux lane 共同失败于 `test_break_crash_target_contract.cmake:118-123`。旧 CMake 对精确宏正则中的 `\{` 报 `Invalid escape sequence`，随后 `REGEX MATCHALL` 找不到实际存在的 PRIVATE 定义；本机 CMake 4.3 的旧合同却为 GREEN，证明这是版本相关的门禁实现问题，不是宏隔离要求本身错误。

门禁改为 bracket-quoted literal 保存完整允许定义，以 `string(FIND)` 定位，按 literal 长度和 `string(SUBSTRING)` 只移除第一次出现，再拒绝剩余文本中的任何 `BREAK_CRASH_QNX_SIM`。因此没有正则转义或版本差异；重复允许行会留下第二次出现并失败，目录级或其他 target 宏也继续失败。正式 archive 1 TU、零依赖、39 公共符号、精确 SIM 源列表及三个 wrap 检查未放宽。

实际合同矩阵如下；目录级与重复定义均使用 build 目录中的 CMake 文本副本注入，没有修改正式 `engine/CMakeLists.txt`：

| 场景 | CMake 3.28.3 | CMake 4.3.0 |
|---|---|---|
| 修复前正常合同 | RED：`Invalid escape sequence \{` + 精确匹配失败 | GREEN |
| 修复后正常合同 | GREEN | GREEN |
| 目录级 `add_compile_definitions` 变异 | RED | RED |
| 重复 PRIVATE 允许行变异 | RED | RED |

ARM64 job `144818520212` 的 0 秒无输出失败不是 QEMU 缺少测试能力。workflow 的 CTest 正则中 `test_break_crash` 没有结尾锚点，因此实际选择了 `test_break_crash_qnx_sim`；但 ARM 的显式 `cmake --build --target` 清单只有普通 crash target。完整构建日志没有 SIM 编译或链接记录。CI 同版本 QEMU 8.2.2 对不存在可执行文件的最小对照恰为无输出、退出码 1，与 job 收据一致。修复仅在 `.github/workflows/ci.yml` 的显式构建清单加入既有 `test_break_crash_qnx_sim`，保留注册和 QEMU 运行，没有增加 native-only 跳过，也无需修改 crash/SIM 产品或测试逻辑。

本地以 CI 同版本 GCC 13.3、GNU ld 2.42、Ubuntu ARM64 libc 2.39 和 QEMU 8.2.2 构建并运行三项真实 ARM64 测试：**3/3 PASS、0 FAIL**，0.43 秒。普通 crash 与 SIM 都是实际 AArch64 PIE 可执行文件；target contract 也重新交叉编译其最小链接程序并在 QEMU 中执行。SIM 同源码另在 QEMU 11.1.3 下通过。该结果证明测试可以由 QEMU 支持，不据此宣称 GitHub post-fix run 已执行。

本机 normal、ASan、UBSan 的 `test_break_crash_qnx_sim + test_break_crash + test_break_crash_target_contract` 最终各 **3/3 PASS、0 FAIL**（0.63 / 0.19 / 0.62 秒），构建/CTest 并行 3。完整原始 run、ARM job、本地 CMake 变异和 focused 日志归档于 `build-p5-ci-47266568592/`；详细命令与根因排查见 Task 9 CI 报告。

以上新增非本机架构证据仅为 **ARM64 Linux + QEMU USER PASS**；QNX clock/crash 仍为 **HOST SIM PASS**，**真实 QNX SDP/Neutrino/TID/mask NOT RUN**。post-fix GitHub CI、完整 CTest、Windows 及其他非 x86 平台不在本轮本地验证范围内。

## 2026-12-04 — P5 远端 CI 闭环

最终主分支代码 `47102f93971d7347e8550b210f0d3d80dcef530f`：主 CI run `47274105539` success（25 success＋3 条件跳过），Windows D3D12 run `47274105897` success，Proton run `47276240720` success。

初版 `b3efacb2` 的旧 CMake crash 宏合同已在 CMake 3.28.3 上复现 RED并修复为无正则转义的字面量合同；3.28.3/4.3 的目录级及重复宏变异继续 RED。ARM QEMU 的 0 秒失败根因是 workflow 选择了 SIM 却漏构建二进制，现已在显式 target 清单补齐；本地 ARM64 GCC 13.3/QEMU 8.2.2 的普通 crash、SIM、target contract 为 3/3 PASS，没有 native-only 跳过。以上仍是 Linux hosted/ARM Linux QEMU 证据，真实 QNX、物理 Screen/GPU 和 P6–P10 不因此关闭。QUIC run `47266568684` 四场景未执行，保持 UNAVAILABLE。
