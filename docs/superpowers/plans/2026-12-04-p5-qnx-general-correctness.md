# P5 QNX General Correctness Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将历史 QNX 分支中仍缺失的通用正确性修复，基于当前主分支逐项以 TDD 重实现，不整分支移植旧平台代码。

**Architecture:** 每个行为独立提交和评审，只修改当前对应函数与测试。QNX 专有行为通过私有宿主模拟目标取得 RED/GREEN，真实 QNX 仍单独验收；Screen、WSI、Vulkan post 和外部工具链留给 P6–P10。

**Tech Stack:** C11、CMake/CTest、POSIX/Win32/QNX 平台分支、现有 MyUI/RHI 测试、ASan/UBSan/TSan。

## Global Constraints

- 基线：`master` = `7bc69a2ea75824a8395a25eeb64ce569234a5dc3`；执行前同步最新主分支。
- 历史对照仅为 `origin/feat/qnx-compat` = `e4474a5199adf7970221f6e48233a864a9d51971`，不得整文件覆盖。
- 不恢复 X11/GLX，不修改 Screen PAL、WSI、Vulkan post 或外部工具链。
- C11、无新第三方依赖、不改变公共函数签名；构建/CTest 并行度为 3。
- 每项先保存真实 RED，再最小实现 GREEN；性能重构用操作次数合同，不伪造行为 RED。
- 宿主 QNX 模拟只能记 HOST SIM PASS；真实 QNX、物理 Screen/GPU 和交叉工具链保持 NOT RUN。
- 每项更新 `docs/testing/qnx_general_correctness.md`，区分 PASS、FAIL、SKIP、NOT RUN、UNAVAILABLE。

## File Map

- `engine/src/platform/time.c`：睡眠与 wall-clock 正确性。
- `engine/src/myui/mypal/my_timer.c`：pending 队列提交压缩。
- `engine/src/asset/async_loader.c`：请求堆容量。
- `engine/src/rhi/rhi_gl.c`：depth cubemap 资源释放。
- `engine/src/myui/myr/my_vgcanvas_soft.c`：软件光栅饱和转换。
- `engine/src/myui/myui/widgets/my_chart.c`：visual map 插值与极端范围。
- `engine/src/crash/break_crash.c`：QNX 线程身份和信号掩码。
- `engine/src/engine.c`：FPS 使用原始墙钟 delta。
- `engine/tests/`：只新增或扩展上述对应测试；不新增平台产品模块。
- `docs/testing/qnx_general_correctness.md`：本阶段实际命令和证据总表。

## Shared Build Setup

```bash
cmake -S engine -B build-p5-normal -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=vulkan
cmake -S engine -B build-p5-asan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=vulkan -DENGINE_USE_ASAN=ON
cmake -S engine -B build-p5-ubsan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=vulkan -DENGINE_USE_UBSAN=ON
cmake -S engine -B build-p5-tsan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=vulkan -DENGINE_USE_TSAN=ON
```

ASan 使用 `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`；UBSan 使用 `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`；TSan 使用 `TSAN_OPTIONS=halt_on_error=1`。

---

### Task 1: 平台时钟 deadline、EINTR 与未来时间戳

**Files:**
- Modify: `engine/src/platform/time.c`
- Modify: `engine/src/platform/time.h`
- Create: `engine/tests/test_platform_time.c`
- Create: `engine/tests/test_platform_time_qnx.c`
- Modify: `engine/CMakeLists.txt`
- Create: `docs/testing/qnx_general_correctness.md`
- Modify: `docs/qnx_compat.md`

**Interfaces:**
- Preserves: `time_microseconds_checked()`、现有 Windows checked clock 与测试 hook。
- Produces: `time_delta_since(last_us)` 在 `now < last_us` 时返回 `0.0`；普通 POSIX 使用剩余 `timespec` 续睡；QNX 使用同一规范化绝对 deadline 续睡。

- [ ] **Step 1: 写宿主 POSIX 与 QNX 模拟 RED**

Linux GNU/Clang 目标分别使用 `--wrap=nanosleep` 和私有 `ENGINE_PLATFORM_TIME_QNX_TEST=1` 加 `--wrap=clock_gettime --wrap=clock_nanosleep`。测试不得在正式库全局定义 `__QNX__`。

```c
TEST(future_time_delta_does_not_underflow) {
    ASSERT_FLOAT_EQ(time_delta_since(UINT64_MAX), 0.0, 0.0);
}

TEST(posix_sleep_retries_eintr_with_remaining_time) {
    inject_eintr_sequence(1500000u, 750000u, 250000u);
    time_sleep_us(1500u);
    ASSERT_EQ(sleep_calls, 3u);
    ASSERT_EQ(request_ns[0], 1500000u);
    ASSERT_EQ(request_ns[1], 750000u);
    ASSERT_EQ(request_ns[2], 250000u);
}
```

QNX 假时钟从 `123 s + 999500000 ns` 开始，1500 µs 睡眠的 deadline 必须三次均为 `124 s + 1000000 ns`、flag 为 `TIMER_ABSTIME`，且只读一次时钟。EINVAL 只调用一次；读时钟 EIO 时睡眠调用数为 0。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-normal --parallel 3 --target test_platform_time test_platform_time_qnx
ctest --test-dir build-p5-normal --output-on-failure --no-tests=error \
  -R '^(test_platform_time|test_platform_time_qnx)$'
```

Expected: 新目标缺失或新断言在当前实现上失败；记录实际失败原因，不能用空测试注册代替 RED。

- [ ] **Step 3: 最小实现**

普通 POSIX 保持相对睡眠，kernel 将剩余时间写回同一个 `timespec`：

```c
struct timespec remaining = request;
for (;;) {
    int rc = nanosleep(&remaining, &remaining);
    if (rc == 0) break;
    if (errno != EINTR) break;
}
```

QNX 先把 `clock_gettime(CLOCK_MONOTONIC)` 与请求微秒规范化为绝对 deadline，再对返回 `EINTR` 重试同一 deadline；其他错误退出。`time_delta_since` 在减法前比较 `now <= last_us`，相等仍返回现有 0 值，未来时间返回 0。不得删除 checked-clock API 或 Windows 分支。

- [ ] **Step 4: 运行四配置 GREEN 与回归**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan build-p5-tsan; do
  cmake --build "$b" --parallel 3 --target test_platform_time test_platform_time_qnx
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_platform_time|test_platform_time_qnx)$'
done
cmake --build build-p5-normal --parallel 3 --target test_profiler test_mipmap_stream
ctest --test-dir build-p5-normal --output-on-failure --no-tests=error \
  -R '^(test_platform_time|test_platform_time_qnx|test_profiler|test_mipmap_stream)$'
```

- [ ] **Step 5: 文档与提交**

记录 HOST SIM 与真实 QNX NOT RUN，提交：

```bash
git add engine/src/platform/time.c engine/src/platform/time.h \
  engine/tests/test_platform_time.c engine/tests/test_platform_time_qnx.c \
  engine/CMakeLists.txt docs/testing/qnx_general_correctness.md docs/qnx_compat.md
git commit -m "fix(platform): preserve sleep deadlines across interruptions"
```

---

### Task 2: my_timer pending 单次压缩

**Files:**
- Modify: `engine/src/myui/mypal/my_timer.c`
- Modify: `engine/src/myui/mypal/my_timer.h`
- Modify: `engine/tests/test_myui_window_manager.c`
- Create: `engine/tests/test_myui_timer_pending.c`
- Create: `engine/tests/test_myui_timer_stress.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/myui_integration.md`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Preserves: 公共 timer API、heap 顺序、同 deadline 按 ID、嵌套 fire、取消、lease、OOM 和 deferred destroy。
- Produces: 最外层 fire 的 pending 提交单趟 `read_index/write_index` 压缩，不再逐项头删和全量 reindex。

- [ ] **Step 1: 写操作次数 RED**

Linux 测试目标链接 `--wrap=my_darray_remove_at`。回调新增至少 64 个 timer，只在外层 fire 启用 probe：

```c
ASSERT_EQ(pending_remove_at_calls, 0u);
advance_to_next_deadline();
my_timer_manager_fire(manager);
ASSERT_EQ(callback_count, timer_count);
ASSERT_TRUE(ids_are_in_deadline_then_id_order(trace, callback_count));
```

扩展现有 OOM 用例为八个编号 pending：第一个入 heap 后 OOM，第一次重试执行 0 号，第二次依次执行 1–7 号；不能只断言计数 1、7。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-normal --parallel 3 --target test_myui_timer_pending
ctest --test-dir build-p5-normal --output-on-failure -R '^test_myui_timer_pending$'
```

Expected: 当前逐项头删使 `pending_remove_at_calls != 0`；若顺序断言也失败，分别记录。

- [ ] **Step 3: 单趟压缩实现**

每轮读取 pending 项：失活项立即释放；可入 heap 项推进读索引；首次 OOM 后，将当前项和所有未扫描项按原顺序写到压缩后的 pending 尾部，重设 `pending_index/location` 并退出本次提交。只替换提交段，不删除其他 sweep 仍使用的 reindex helper。

10k pending stress 只断言创建/触发完整并打印当前中位数，不设墙钟上限；操作次数 RED 才是优化正确性门。

- [ ] **Step 4: 运行 GREEN 与现有生命周期回归**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan; do
  cmake --build "$b" --parallel 3 --target \
    test_myui_timer_pending test_myui_timer_stress test_myui_window_manager
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_myui_timer_pending|test_myui_timer_stress|test_myui_window_manager)$'
done
cmake --build build-p5-normal --parallel 3 --target test_myui_break_pal
ctest --test-dir build-p5-normal --output-on-failure -R '^test_myui_break_pal$'
```

- [ ] **Step 5: 文档与提交**

```bash
git add engine/src/myui/mypal/my_timer.c engine/src/myui/mypal/my_timer.h \
  engine/tests/test_myui_window_manager.c engine/tests/test_myui_timer_pending.c \
  engine/tests/test_myui_timer_stress.c engine/CMakeLists.txt \
  docs/myui_integration.md docs/testing/qnx_general_correctness.md
git commit -m "perf(myui): compact timer pending submissions"
```

---

### Task 3: async_loader 请求堆容量

**Files:**
- Modify: `engine/src/asset/async_loader.c`
- Create: `engine/tests/test_async_loader_heap_capacity.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Produces: `ASYNC_HEAP_SIZE == ASYNC_MAX_REQUESTS == 1024`；不改 completion queue、slot CAS、取消或 shutdown。

- [ ] **Step 1: 写确定性容量 RED**

fake VFS 只阻塞首个 gate 请求，启动一个 I/O worker，不调用 `async_loader_tick`，继续提交 1023 个 payload：

```c
ASSERT_TRUE(wait_until_gate_entered());
for (u32 i = 0; i < 1023u; ++i) {
    u64 id = async_loader_request(loader, payload_path, callback, &ctx[i]);
    if (id != 0u) ids[accepted++] = id;
}
release_gate_and_drain_before_assert();
ASSERT_EQ(accepted, 1024u);
ASSERT_TRUE(all_ids_nonzero_and_unique(ids, accepted));
ASSERT_EQ(callback_count, accepted);
ASSERT_EQ(async_loader_pending_count(loader), 0u);
```

目标设 `RUN_SERIAL TRUE` 和显式 TIMEOUT；失败前也必须释放 gate、drain、shutdown。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-normal --parallel 3 --target test_async_loader_heap_capacity
ctest --test-dir build-p5-normal --output-on-failure -R '^test_async_loader_heap_capacity$'
```

Expected: 当前只接受 gate + 256 个 payload，即 257；不能通过重试请求让测试假绿。

- [ ] **Step 3: 最小实现**

```c
#define ASYNC_MAX_REQUESTS 1024
#define ASYNC_HEAP_SIZE ASYNC_MAX_REQUESTS
_Static_assert(ASYNC_HEAP_SIZE >= ASYNC_MAX_REQUESTS,
               "request heap must accept every request slot");
```

不改 `ASYNC_QUEUE_SIZE`、日志级别或请求调度。

- [ ] **Step 4: 四配置 GREEN**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan build-p5-tsan; do
  cmake --build "$b" --parallel 3 --target \
    test_async_loader_heap_capacity test_async_loader test_mipmap_stream
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_async_loader_heap_capacity|test_async_loader|test_mipmap_stream)$'
done
```

- [ ] **Step 5: 文档与提交**

```bash
git add engine/src/asset/async_loader.c engine/tests/test_async_loader_heap_capacity.c \
  engine/CMakeLists.txt docs/testing/qnx_general_correctness.md
git commit -m "fix(asset): size async request heap to request slots"
```

---

### Task 4: OpenGL depth cubemap 销毁

**Files:**
- Modify: `engine/src/rhi/rhi_gl.c`
- Modify: `engine/tests/test_rhi_wayland_runtime.c`
- Modify: `engine/tests/test_rhi_backend_internal_contract.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/rhi_backend_evidence.md`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Produces: `rhi_cubemap_depth_fbo_destroy()` 按 `RHI_RES_CUBEMAP` 查找并 retire 真实 GL texture；保留 FBO/depth 所有权和 cache invalidation。

- [ ] **Step 1: 写源码合同与真实 GL RED**

源码合同提取销毁函数并要求 depth lookup 为 CUBEMAP。Wayland 用例保存 depth slot、usage 基线和 GL texture name：

```c
ASSERT_TRUE(glIsTexture(depth_name) == GL_TRUE);
rhi_cubemap_depth_fbo_destroy(device, &fbo);
run_one_frame_to_reclaim_retire_queue();
ASSERT_TRUE(glIsTexture(depth_name) == GL_FALSE);
ASSERT_EQ(rhi_device_resource_usage(device), baseline_usage);
```

重复 32 次；RED 清理必须自行 delete 遗留 name。不得只检查 usage，因为当前错误路径也会释放槽。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-normal --parallel 3 --target engine_rhi_opengl
ctest --test-dir build-p5-normal --output-on-failure -R '^test_rhi_backend_internal_contract$'
```

Expected: 源码合同当前 RED。Wayland/OpenGL 有真实设备时 runtime 也必须 RED；无 compositor/device 返回既有 77，记 UNAVAILABLE/SKIP。

- [ ] **Step 3: 最小实现**

将销毁查找从 `RHI_RES_TEXTURE` 改为 `RHI_RES_CUBEMAP`，不改其他资源销毁框架。

- [ ] **Step 4: 运行合同与 GL 配置**

```bash
cmake -S engine -B build-p5-gl -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl -DENGINE_ENABLE_WAYLAND=ON
cmake -S engine -B build-p5-gl-asan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl -DENGINE_ENABLE_WAYLAND=ON -DENGINE_USE_ASAN=ON
cmake -S engine -B build-p5-gl-ubsan -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_BUILD_TESTS=ON -DENGINE_RHI_BACKEND=opengl -DENGINE_ENABLE_WAYLAND=ON -DENGINE_USE_UBSAN=ON
for b in build-p5-gl build-p5-gl-asan build-p5-gl-ubsan; do
  cmake --build "$b" --parallel 3 --target test_rhi_wayland_runtime
  ctest --test-dir "$b" --output-on-failure --no-tests=error -R '^test_rhi_wayland_runtime$'
done
```

- [ ] **Step 5: 文档与提交**

```bash
git add engine/src/rhi/rhi_gl.c engine/tests/test_rhi_wayland_runtime.c \
  engine/tests/test_rhi_backend_internal_contract.cmake engine/CMakeLists.txt \
  docs/rhi_backend_evidence.md docs/testing/qnx_general_correctness.md
git commit -m "fix(rhi): release GL depth cubemap storage"
```

---

### Task 5: 软件光栅极端浮点、尺寸与插值 UB

**Files:**
- Modify: `engine/src/myui/myr/my_vgcanvas_soft.c`
- Modify: `engine/tests/test_myui_vgcanvas_backend.c`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Produces: NaN→0、有限浮点饱和到 `INT32_MIN/MAX` 后再转换；rect 尺寸用 `int64_t` 求差并饱和；正常像素和返回码不变。

- [ ] **Step 1: 写 UBSan RED**

在现有 backend 测试加入 rect、path（AA 0/2）、image（当前 BGRA8888/MONO）极端 transform：scale/translation 使用 `FLT_MAX`、NaN、±Inf 和 `[-3e9,+3e9]` 矩形。每个用例最后恢复正常 scale 绘制红色矩形并断言目标像素，证明状态未损坏。不得在普通构建假定 x86 cast 结果。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-ubsan --parallel 3 --target test_myui_vgcanvas_backend
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-p5-ubsan --output-on-failure -R '^test_myui_vgcanvas_backend$'
```

Expected: 当前 `float-cast-overflow` 或相关尺寸运算诊断；普通配置记录实际结果，不伪造崩溃。

- [ ] **Step 3: 饱和 helper 与调用点**

```c
static int32_t soft_float_to_i32(float value) {
    if (isnan(value)) return 0;
    if (value >= 2147483648.0f) return INT32_MAX;
    if (value <= -2147483648.0f) return INT32_MIN;
    return (int32_t)value;
}

static int32_t soft_rect_extent_i32(int32_t a, int32_t b) {
    return my_rect_offset_i32(0, (int64_t)b - (int64_t)a);
}
```

floor/ceil/round、span、fill/stroke、rect/clip/image、disk、字体测量、line parity 和 `sample_bilinear` 的当前直接 cast 必须统一经过有界 helper；不引入 RGBA8888/Screen 能力。

- [ ] **Step 4: 三配置 GREEN**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan; do
  cmake --build "$b" --parallel 3 --target test_myui_vgcanvas_backend test_myui_window_manager
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_myui_vgcanvas_backend|test_myui_window_manager)$'
done
```

- [ ] **Step 5: 文档与提交**

```bash
git add engine/src/myui/myr/my_vgcanvas_soft.c engine/tests/test_myui_vgcanvas_backend.c \
  docs/testing/qnx_general_correctness.md
git commit -m "fix(myui): harden software raster coordinate conversion"
```

---

### Task 6: chart visual map 插值与极端范围

**Files:**
- Modify: `engine/src/myui/myui/widgets/my_chart.c`
- Modify: `engine/tests/test_myui_chart.c`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Produces: 通道在带符号 int 域插值并限制到 0–255；有限端点相减溢出时用 `long double` 归一化；非有限配置/value 走既有 fallback。

- [ ] **Step 1: 写精确像素 RED**

普通 `[0,100]`、颜色 `0xF1E1D1FF→0x102030FF`，值 -1/0/50/100/101 分别严格得到 low/low/`0x818181FF`/high/high。下降通道 `0x000001FF→0x000000FF` 中点必须为 `0x000001FF`。极端 `[-FLT_MAX,FLT_MAX]` 的 -FLT_MAX/0/FLT_MAX 必须为 low/mid/high，并让 legend 实际经过 `chart_draw_visual_map()`。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-ubsan --parallel 3 --target test_myui_chart
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-p5-ubsan --output-on-failure -R '^test_myui_chart$'
```

Expected: 当前中点错误落到 low、负 float→unsigned 或其他实际诊断；保存原始输出。

- [ ] **Step 3: 最小实现**

```c
static int chart_interpolate_channel(uint8_t low, uint8_t high, float t) {
    int delta = (int)high - (int)low;
    int value = (int)low + (int)(delta * t);
    if (value < 0) return 0;
    if (value > 255) return 255;
    return value;
}
```

有限 float span 保持原路径；span 非有限但端点有限时用 `long double` 计算 `t` 与 legend 中点，再 clamp `[0,1]`。不重写 series/range 或其他 chart 模式。

- [ ] **Step 4: 三配置 GREEN**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan; do
  cmake --build "$b" --parallel 3 --target test_myui_chart test_myui_chart_group test_myui_echart_adapter
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_myui_chart|test_myui_chart_group|test_myui_echart_adapter)$'
done
```

- [ ] **Step 5: 文档与提交**

```bash
git add engine/src/myui/myui/widgets/my_chart.c engine/tests/test_myui_chart.c \
  docs/testing/qnx_general_correctness.md
git commit -m "fix(myui): harden chart visual map interpolation"
```

---

### Task 7: QNX crash 线程 ID 与信号掩码

**Files:**
- Modify: `engine/src/crash/break_crash.c`
- Modify: `engine/tests/test_break_crash.c`
- Create: `engine/tests/test_break_crash_qnx_sim.c`
- Modify: `engine/tests/test_break_crash_target_contract.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `docs/qnx_compat.md`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Produces: QNX 使用 `(u64)(uintptr_t)pthread_self()`；安装前保存 mask，部分安装失败逆序恢复；卸载先 noop action、再旧 action、最后 `SIG_SETMASK` 恢复保存 mask。
- Preserves: Linux/macOS 行为、正式 `break_crash` 一个 TU、零链接依赖、39 个公共符号。

- [ ] **Step 1: 写私有 QNX 宿主模拟 RED**

仅 SIM executable 定义 `BREAK_CRASH_QNX_SIM=1` 并 wrap `sigaction`、`sigprocmask`、`pthread_self`，绝不在 Linux 全局定义 `__QNX__`。四个用例分别断言：

```c
ASSERT_EQ(record.tid, injected_nonzero_pthread_id);
ASSERT_TRUE(signal_is_blocked(SIGUSR1));
ASSERT_FALSE(signal_is_blocked(SIGSEGV));
ASSERT_TRUE(noop_restore_index < old_action_restore_index);
ASSERT_EQ(break_crash_is_installed(), false);
ASSERT_EQ(mask_query_failure_handler_installs, 0u);
```

现有 crash child 用例接受 QNX 主线程 ID 1，不要求 Linux TID==PID 或 Linux-only registers/modules。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-normal --parallel 3 --target test_break_crash_qnx_sim
ctest --test-dir build-p5-normal --output-on-failure -R '^test_break_crash_qnx_sim$'
```

Expected: 当前非 QNX tid 或无最终 mask 恢复导致对应断言 RED；记录具体首个失败。

- [ ] **Step 3: 最小实现与 target 合同**

QNX install/uninstall 只做 normal-context mask 操作，不修改 async-signal-safe handler。部分 sigaction 失败时逆序恢复已替换 handler、恢复 mask、关闭 inbox fd。target contract 只允许第二个精确 SIM executable 使用 `break_crash.c`，正式 archive 规则不放松；修正 CMake 注释 36→39 公共符号。

- [ ] **Step 4: 三配置 GREEN**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan; do
  cmake --build "$b" --parallel 3 --target test_break_crash_qnx_sim test_break_crash
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_break_crash_qnx_sim|test_break_crash|test_break_crash_target_contract)$'
done
```

- [ ] **Step 5: 文档与提交**

明确 HOST SIM PASS，真实 QNX TID/mask NOT RUN：

```bash
git add engine/src/crash/break_crash.c engine/tests/test_break_crash.c \
  engine/tests/test_break_crash_qnx_sim.c engine/tests/test_break_crash_target_contract.cmake \
  engine/CMakeLists.txt docs/qnx_compat.md docs/testing/qnx_general_correctness.md
git commit -m "fix(crash): restore QNX thread identity and signal mask"
```

---

### Task 8: FPS 使用原始墙钟 delta

**Files:**
- Modify: `engine/src/engine.c`
- Modify: `engine/src/engine.h`
- Modify: `engine/tests/test_engine_mobile_host.c`
- Modify: `docs/Engine_Modules.md`
- Modify: `docs/testing/qnx_general_correctness.md`

**Interfaces:**
- Produces: `fps_accum += raw_delta_time`；模拟 `delta_time` 仍钳制 0.1 秒，日志格式不变。

- [ ] **Step 1: 写 fake-clock RED**

每次 clock read 前进 300 ms，一帧读取两次：

```c
engine_frame(engine);
ASSERT_FLOAT_EQ(engine->raw_delta_time, 0.6, 1e-6);
ASSERT_FLOAT_EQ(engine->delta_time, 0.1, 1e-6);
ASSERT_FLOAT_EQ(engine->fps_accum, 0.0, 1e-6);
ASSERT_FLOAT_EQ(engine->fps, 1.0 / 0.6, 1e-6);
ASSERT_EQ(engine->fps_frames, 0u);
```

测试结束恢复 16 ms fake clock，并先 shutdown 再断言清理。

- [ ] **Step 2: 运行 RED**

```bash
cmake --build build-p5-normal --parallel 3 --target test_engine_mobile_host
ctest --test-dir build-p5-normal --output-on-failure -R '^test_engine_mobile_host$'
```

Expected: 当前只累计 0.1，`fps` 仍为 0。

- [ ] **Step 3: 最小实现**

只把 FPS 累加输入改为 `raw_delta_time`，在 `engine.h` 说明 raw wall 与模拟 clamp 的语义，不改 limiter、host poll 或 `%.0f FPS` 输出。

- [ ] **Step 4: 三配置 GREEN**

```bash
for b in build-p5-normal build-p5-asan build-p5-ubsan; do
  cmake --build "$b" --parallel 3 --target test_engine_mobile_host test_engine_lifecycle
  ctest --test-dir "$b" --output-on-failure --no-tests=error \
    -R '^(test_engine_mobile_host|test_engine_lifecycle)$'
done
```

- [ ] **Step 5: 文档与提交**

```bash
git add engine/src/engine.c engine/src/engine.h engine/tests/test_engine_mobile_host.c \
  docs/Engine_Modules.md docs/testing/qnx_general_correctness.md
git commit -m "fix(engine): measure FPS from raw wall delta"
```

---

### Task 9: 独立总审、完整矩阵与历史处置

**Files:**
- Modify: `docs/testing/qnx_general_correctness.md`
- Modify: `docs/testing/branch_completion_matrix.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-04-branch-completion-design.md`

**Interfaces:**
- Consumes: Task 1–8 提交和报告。
- Produces: 可合入的 P5 结果；P6–P10 和真实 QNX 仍明确保留。

- [ ] **Step 1: 逐任务与全分支独立评审**

每项分别检查规格和代码质量，随后一名新 reviewer 做跨任务审查。Critical/Important 必须修复并 scoped re-review；不得由实现者自评替代。

- [ ] **Step 2: 明确不移植内容**

在矩阵记录：

- `lod_skin` per-triangle bounds、提前退出和去重是性能优化，历史 ARM 时间不能作为当前证据；本轮不移植，现有 `test_lod_skin` 作为未修改回归。
- async 加载失败 `WARN→DEBUG` 降低可见性，不移植。
- FPS `%.0f→%.2f` 是展示变化，不移植。
- 历史 timer workflow、QCC sanitizer 链接、Screen RGBA、X11 测试和 P6–P10 文件不在本阶段。

- [ ] **Step 3: 最终普通与 sanitizer 矩阵**

```bash
ctest --test-dir build-p5-normal -N
ctest --test-dir build-p5-normal --output-on-failure --no-tests=error -j3 \
  -LE 'graphics|fuzz|gpu|audio_device'
cmake --build build-p5-normal --parallel 3 --target test_lod_skin
ctest --test-dir build-p5-normal --output-on-failure -R '^test_lod_skin$'
```

记录注册数、selected、PASS、SKIP、FAIL、Not Run；汇总各任务 ASan/UBSan 和 time/async TSan。既有第三方限制不能被 focused 结果掩盖。

- [ ] **Step 4: 更新历史提交映射**

- `7347d01f...`：time/timer 映射到 Task 1/2。
- `67879764...`：async/GL/FPS 映射到 Task 3/4/8；lod 和日志明确不移植，其余仍指向 P7–P10。
- `d5b811ee...`：crash 通用修复映射 Task 7，真实 QNX 收据仍 NOT RUN。
- `463d717f...`：timer Windows 可移植性随 Task 2 当前测试与 hosted Windows 证据更新。

- [ ] **Step 5: 合入与推送**

同步最新主分支、解决冲突并重跑受影响测试；最终树普通矩阵和独立评审通过后，普通 merge 到 `master` 并 `git push origin HEAD:master`，不强推、不创建 PR。推送后记录实际 CI，不把 HOST SIM 写成 QNX PASS。

- [ ] **Step 6: 保留后续分支**

P5 完成不代表 QNX 全部完成。`feat/qnx-compat` 继续用于 P6–P10；只有总设计中全部有效内容处理完毕后才能退役。工具 PAL 和实体平台也保持各自未完成边界。
