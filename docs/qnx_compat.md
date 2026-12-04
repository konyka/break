# QNX 平台兼容（feat/qnx-compat，2026-10-26）

QNX Neutrino 目标的第一个里程碑：**headless 兼容层**。引擎核心与 myui
（dummy PAL 离屏路径）以 QNX 平台定义编译并可在无显示环境运行；窗口/图形
保持 fail-closed；P6（§12）已接入 Screen Vulkan WSI 与显式 Vulkan 配置门，仅有宿主模拟与编译证据。本文记录架构决策、TDD 过程、
验证状态与目标机操作步骤。

**2026-10-26 真机收据**：QNX SDP 8.0.0（qcc/gcc 12.2）x86_64 交叉编译
100% 通过；全部 headless 测试（144 条命令，含 WILL_FAIL 语义）在
QNX 8.0.0 Neutrino x86_64 目标机（QEMU/KVM VM）上 **144/144 通过**，
证据等级由 COMPILED 升级为 **HEADLESS**。

**2026-10-26 Screen 窗口层（追加）**：SDP 提供 `screen.h` + 双架构
`libscreen.so`，新增 `window_screen.c`（ENGINE_QNX_SCREEN，默认探测启用）：
平台层经 Screen API 自建原生窗口、轮询 close/pointer 事件；x86_64 与
aarch64le 双架构交叉编译+链接 100%（**COMPILED**）。Vulkan-via-Screen 已在 P6（§12）
接入；GL-via-Screen 与运行时收据（需目标机 screen 服务）仍是后续工作。

## 1. 范围与证据等级

| 能力 | 状态 | 证据 |
|------|------|------|
| 平台描述符（`ENGINE_TARGET_FAMILY_QNX`） | 契约锁定 | `test_platform_compat_qnx`（模拟）、`test_platform_compat`（真机，通过） |
| net_loop（POSIX `poll()` 后端） | 全量语义验证 | `test_net_loop_qnx` 宿主 CI + `test_net_loop`/`test_net_replication` 真机通过 |
| 引擎核心（task/time/filewatch/network/audio/script/…） | **真机全量 HEADLESS** | QNX 8.0.0 x86_64 目标机 144/144（见 §5） |
| myui（widget/layout/css/edit/echart/mvvm/离屏 vgcanvas） | **真机全量 HEADLESS** | 同上（myui 全部 headless 测试在目标机通过） |
| 效率（吞吐下限断言） | 真机冒烟锁定 | `test_qnx_perf_smoke` 目标机实测见 §6 |
| 窗口层（QNX Screen） | **COMPILED**（x86_64 + aarch64le 交叉编译/链接） | `ENGINE_QNX_SCREEN` 默认探测启用；`test_platform_compat_qnx_screen`（描述符契约，host CI） |
| 图形 API / Vulkan | 默认 headless；显式 Vulkan 为 **COMPILED（HOST SIM）** | `auto` 解析为 `headless`；`ENGINE_RHI_BACKEND=vulkan` 仅在探测到 Screen 层时允许（§12）；GPU 运行时 NOT RUN |

窗口/图形升级到 Screen WSI 的路径见 §7。

## 2. 架构决策

### 2.1 平台描述符（`engine/src/platform/platform_compat.h`）

```
TARGET_FAMILY = QNX          NET_LOOP = POLL
SURFACE      = UNAVAILABLE   REQUIRES_HOST_SURFACE = 0
GRAPHICS_API = NONE          NATIVE/TARGET_GRAPHICS_API = NONE
VULKAN       = UNAVAILABLE   SUPPORT_EVIDENCE = COMPILED
```

`REQUIRES_HOST_SURFACE = 0` 与 OHOS（=1）刻意不同：QNX 里程碑是
headless 可运行，不需要也不接受宿主注入 surface；图形入口全部 fail-closed。

### 2.2 net_loop POLL 后端（`engine/src/network/net_loop_poll.c`）

QNX Neutrino 没有 epoll/kqueue，`poll()` 是原生就绪通知机制。在 poll 的
约束内做吞吐优化：

- 兴趣集保存在用户态 slot 数组，**仅注册变更时置 dirty**，稳态 `wait()`
  一次调用恰好一次 `poll()` 系统调用、零数组重建；
- `poll()` 一次系统调用返回一批就绪 fd（批量语义与其余后端一致）；
- 非阻塞 pipe 实现跨线程 wakeup（`write()` 异步信号安全）；
- 电平触发（poll 固有）：每次 wait 都报告仍就绪的 socket；调用方按
  文档化的高吞吐模式排空 socket，在 ET 后端与 LT 后端下同为最优；
- slot↔pollfd 映射在 wait 期间稳定（loop 线程亲和），但 rebuild 前被
  remove 的 slot 会残留旧映射——`test_net_loop` 的 QNX 段专门验证该
  陈旧映射不会上报死 slot。

### 2.3 headless RHI 解析

`ENGINE_RHI_BACKEND` 在 qnx 平台默认 `auto`，解析结果为 `headless`：

- 显式 opengl/metal/d3d12 → 配置期 FATAL（fail-closed，不静默回退）；
- 显式 vulkan → 仅当 Screen 层可用（`ENGINE_QNX_SCREEN=ON` 且找到
  `screen/screen.h` + `libscreen`）时解析为 `vulkan`，否则 FATAL（P6，§12）；
- 未经 `ENGINE_RHI_BACKEND=vulkan` 单独打开 `ENGINE_VULKAN=ON` → 配置期 FATAL;
- `engine_link_rhi_backend()` 增加 `headless` 分支链接 `engine_rhi_headless`
  （全入口 fail-closed），保持构建图在目标上完整。

### 2.4 平台层与系统库

- `window_mobile.c` 守卫扩展到 QNX：提供全部 `platform_*` 符号，
  `platform_create` 在无宿主 native window 时返回 NULL（fail-closed）；
- filewatch 走可移植轮询回退分支（无 inotify）；
- QNX socket API 在 libsocket：`check_library_exists` 探测式链接
  （glibc/macOS 宿主模拟时在 libc，自动跳过）；
- 引擎编译定义 `ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L`。

### 2.5 myui

- `MYUI_PAL` 默认 `dummy`（离屏、确定性），与 QNX headless 形态一致；
- `MYUI_GLES2` / `MYUI_GL_DESKTOP` / `MYUI_VULKAN` 探测仅限
  linux/win32，qnx 自动跳过（无窗口系统）；
- myui 全部 headless 测试（布局/CSS/编辑器/echart/MVVM/窗口管理/指标）
  与平台无关，QNX 平台定义下原样通过。

### 2.6 Screen 窗口层（`engine/src/platform/window_screen.c`）

- CMake 在 qnx 平台探测 SDP 的 `screen/screen.h` + `libscreen`（默认
  `ENGINE_QNX_SCREEN=ON`）；toolchain 的 `CMAKE_FIND_ROOT_PATH` 同时挂
  `$QNX_TARGET` 与 `$QNX_TARGET/<arch>`（QNX 多架构布局：头文件在
  `usr/include`，库在 `<arch>/usr/lib`）；
- 平台描述符随之切换：surface = `ENGINE_SURFACE_QNX_SCREEN`（平台自建
  原生窗口，非宿主注入），默认图形 API 仍 fail-closed；显式 Vulkan 构建见 §12，证据 COMPILED；
- `platform_create` 走 `screen_create_context(SCREEN_APPLICATION_CONTEXT)`
  → `screen_create_window` → 属性（SIZE/FORMAT_RGBA8888/USAGE）→
  `screen_flush_context`；目标机无 screen 服务时首步即失败、返回 NULL
  （运行时优雅 fail-closed，headless 行为不受影响）；
- `platform_poll` 非阻塞 `screen_get_event`：只处理来源为本窗口的事件
  （P6b，§12.z）；CLOSE 与 manager close subtype → 可取消的 QUIT
  （`platform_cancel_close` 清除，P6/P6b）；
  POINTER → 坐标（`input_set_mouse`）+ 左中右键（`input_set_key`，
  `SCREEN_*_MOUSE_BUTTON` 掩码）+ 垂直滚轮（`SCREEN_PROPERTY_MOUSE_WHEEL`，
  上为正，遵循引擎统一的滚动方向约定）；KEYBOARD → `SCREEN_PROPERTY_SYM` +
  `SCREEN_PROPERTY_FLAGS`（KEY_DOWN/KEY_REPEAT/KEY_SYM_VALID）经
  `screen_keymap.h` 映射到引擎共享键码；
  尺寸查询实时读 `SCREEN_PROPERTY_SIZE` 并缓存，变化时 WSI 进入 RESIZED；
  显示器枚举与 DPI 读 Screen display 属性（P6b，§12.z）；
- `screen_keymap.h`：QNX 键符号（Unicode 可打印集 + `KEYCODE_PC_KEYS`
  偏移）→ 引擎键码的纯整数映射，宿主全平台可测
  （`test_screen_keymap`）；`window_screen.c` 以 `_Static_assert` 把镜像
  常量钉死在真实 `<sys/keycodes.h>` 上，漂移即编译错误；
  文本/IME/剪贴板留给图形里程碑（fail-closed 桩）；
- WSI 句柄语义：`platform_window_native/surface_native` = `screen_window_t`，
  `platform_display_native` = `screen_context_t`——即
  `vkCreateScreenSurfaceQNX` 所需的一对句柄（P6 已接入，§12）。

## 3. TDD 记录

| 循环 | 红 | 绿 |
|------|----|----|
| 平台描述符 | `test_platform_compat_qnx` 编译失败（枚举不存在） | `platform_compat.h` 增加 QNX 族 + `ENGINE_NET_LOOP_POLL` |
| poll 后端 | `test_net_loop_qnx` 配置失败（后端源不存在） | `net_loop_poll.c` 实现 + 故障注入钩子 |
| 平台接线 | 宿主 QNX 模拟构建失败（`task.c` nanosleep、`platform_vk_surface.c` unused-function、测试目标缺 qnx 分支） | 引擎/测试 CMake qnx 分支 + `pvk_resolve` WSI 条件定义 |
| 效率冒烟 | `test_qnx_perf_smoke`（新） | 三条吞吐下限断言 + 实测打印 |
| 宿主 CI | Windows 构建 `test_qnx_perf_smoke` 失败（无 `poll.h`/`sys/socket.h`/`clock_gettime`）；macOS `_SC_NPROCESSORS_ONLN` 被 `_POSIX_C_SOURCE` 隐藏 | 该目标仅在 linux/macos/qnx 构建；macOS 追加 `_DARWIN_C_SOURCE` |
| 真实 SDP 交叉编译 | qcc 构建失败：`_SC_NPROCESSORS_ONLN`/`CLOCK_MONOTONIC` 被 `-std=c11` 严格模式隐藏；`-lpthread`/`-ldl` 不存在（QNX 8 并入 libc）；独立网络测试缺 `-lsocket`；`__isfinitef` 需 `-lm` | toolchain 加 `-D_QNX_SOURCE` + 交叉 binutils；qnx 分支去 pthread/dl、补条件 socket/m 链接 |
| 目标机运行 | 首轮 127/137：4 个 Memory fault（QNX 默认栈过小）、6 个数据路径/参数问题 | 运行器 `ulimit -s 8192`（README 的 8MB 栈假设）；`ENGINE_TEST_SOURCE_ROOT` 可覆盖 + 目标机部署布局；ctest 参数/WILL_FAIL 语义纳入运行器 → **144/144** |
| Screen 窗口层 | `test_platform_compat_qnx_screen` 编译失败（`ENGINE_SURFACE_QNX_SCREEN` 不存在） | `platform_compat.h` 增加枚举与 ENGINE_QNX_SCREEN 描述符变体；`window_screen.c` 双架构交叉编译 100% |
| Screen 键映射 | `test_screen_keymap` 编译失败（头不存在） | `screen_keymap.h` 纯整数映射 + `_Static_assert` 钉死 `<sys/keycodes.h>` 镜像 |
| 目标机 test_vfs 偶发 | qnx6 `ftruncate` 按剩余空间截断却返回成功 → >MAX 前置条件静默失效 | 测试前置校验实际文件大小（文件系统给不出 >MAX 稀疏文件时跳过断言；引擎逻辑本身正确） |

## 4. 构建

### 4.1 QNX SDP 交叉编译（目标机）

需要 QNX SDP 7.1/8.0（`qcc`/`q++`）：

```bash
source /opt/qnx800/qnxsdp-env.sh   # 设置 QNX_HOST / QNX_TARGET
cmake --preset qnx-cross           # engine/CMakePresets.json：aarch64le 默认
cmake --build engine/build-qnx -j
```

`QNX_ARCH` 可选 `aarch64le`（默认）/`x86_64`/`armle`。toolchain 自动选用
`nto<arch>-ar/ranlib/strip` 交叉 binutils，并在 `-std=c11` 严格模式下补
`-D_QNX_SOURCE`（否则 `_SC_NPROCESSORS_ONLN`、QNX 的 `CLOCK_MONOTONIC`
暴露等被隐藏）。

**在目标机跑 headless 套件**（本次验证用的工作流，x86_64 QEMU/KVM VM；
脚本已入库 `engine/tools/qnx/`）：

1. 配置目标构建时指向目标机上的源码副本（供读取仓库源码/资产的测试）：
   `-DENGINE_TEST_SOURCE_ROOT=/tmp/bt`；
2. 把构建产物二进制 + `engine/{src,shaders}` + `tests/data` + 字体
   `assets/LiberationSans-Regular.ttf` 推到目标机 `/tmp/bt`（cwd 即 `/tmp/bt`，
   `read_engine_source` 的 `../src` 候选路径用 `/tmp/src -> /tmp/bt/src`
   符号链接满足）；
3. 宿主侧生成命令清单：
   `python3 engine/tools/qnx/gen_target_cmds.py <build-dir> <engine> /tmp/bt cmds.txt`
   （等价复刻 `-LE "graphics|fuzz"` 选择，剔除需宿主 CMake 运行时的
   `cmake -P` 契约测试，标注 `WILL_FAIL` 语义）；
4. 目标机侧运行：`sh run_target_suite.sh cmds.txt`——要点：
   `ulimit -s 8192`（QNX 默认栈远小于 Linux 8MB 假设，大局部数组测试会
   Memory fault）；`EXPECT_FAIL` 前缀测试的非零退出计为通过。

### 4.2 宿主 QNX 平台模拟（无 SDP 时验证接线）

用一个声明 `CMAKE_SYSTEM_NAME=QNX`、实际用宿主 gcc 的工具链文件配置，
引擎按 qnx 平台分支编译（poll 后端、headless RHI、dummy PAL），
全部 headless 测试照常运行。它验证平台接线与 POSIX 代码路径，
**不**验证 qcc 工具链与 Neutrino 目标机运行时——那需要 §4.1 与真机。

## 5. 已验证状态（2026-10-26，分支 feat/qnx-compat）

- Linux 宿主基线（改动前 master）：headless 套件 168 项全绿；
- 宿主 QNX 平台模拟树：全量构建通过；headless 套件 168 项全绿
  （`test_d3d12_dependency_gate` 为 Windows-only 设计内跳过）；
- **真实 QNX SDP 8.0.0 交叉编译（qcc/gcc 12.2）：x86_64 与 aarch64le
  双架构整树 100% 构建通过**（含 Screen 窗口层：探测到 SDP 的
  `screen.h`/`libscreen` 后 `ENGINE_QNX_SCREEN` 自动启用，`window_screen.c`
  编译+链接；无 Screen 的环境自动回退 fail-closed 路径）。aarch64le 为
  COMPILED 证据——本环境无 aarch64 目标机可运行；产物经
  `file`/`ntoaarch64-strip` 校验为 AArch64 QNX 动态可执行；
- **QNX 8.0.0 Neutrino x86_64 目标机（QEMU/KVM VM）：headless 套件
  144/144 命令通过**（含 myui 全部 headless 测试、net_loop/net/network/
  net_replication、task/ECS/规则引擎、verify 工具的 WILL_FAIL 语义用例；
  等价于宿主 `-LE "graphics|fuzz"` 选择，宿主-only 的 cmake 契约测试不在
  目标机复刻）。Screen 窗口层与键映射合入后复跑 **146/146**（新增
  `test_platform_compat_qnx_screen`、`test_screen_keymap`；运行时需随行
  部署 `libscreen.so.1` 并设 `LD_LIBRARY_PATH=/tmp/bt`，运行器已内置）。
  `test_vfs` oversized-file 用例曾在目标机偶发失败：根因是 qnx6
  `ftruncate` 按剩余空间截断却返回成功，>MAX 前置条件静默失效（引擎
  VFS 逻辑本身正确，测试已加前置校验修复）。目标机运行要点与运行器
  语义见 §4.1（脚本已入库 `engine/tools/qnx/`）；
- 未验证（诚实边界）：aarch64le 目标机运行、非 VM 真硬件收据、
  图形/Screen 路径（设计即 fail-closed）。

## 6. 效率验证（test_qnx_perf_smoke）

断言的吞吐下限（刻意宽松，sanitizer/慢 CI 下仍成立）与实测值：

| 子系统 | 断言下限 | 宿主参考（16 核 Linux, gcc -O3） | **QNX 8.0 目标机实测**（x86_64, KVM VM, qcc/gcc 12.2 -O3） |
|--------|---------|----------------------------------|------------------------------------------------------------|
| poll net_loop 数据报 | ≥256/s | 397,824 datagrams/s | **61,918 datagrams/s** |
| task 系统（2 worker） | ≥5,000/s | 3,818,980 tasks/s | **1,775,253 tasks/s** |
| myui 离屏 vg 管线 | ≥20,000 ops/s | 279,720,280 vg ops/s | **97,799,511 vg ops/s** |

目标机整套 144 项测试 7.6 秒跑完（含全部 myui headless 用例）。
目标机后续运行把打印值继续回填本表即可累积收据（对齐
`docs/rhi_backend_evidence.md` 的证据分级习惯）。

## 7. 升级路径（后续里程碑）

1. ~~真机：SDP 交叉编译 + Neutrino 目标跑套件与冒烟~~（已完成，2026-10-26：
   x86_64 交叉 100% + 目标机 144/144 + §6 收据；aarch64le 交叉 100%
   （COMPILED），aarch64le 目标机运行与非 VM 真硬件收据待补）；
2. Screen：窗口层已 COMPILED（`window_screen.c`，见 §2.6），键盘/滚轮
   已映射（`screen_keymap.h`）；Vulkan WSI（`vkCreateScreenSurfaceQNX`）
   与显式 Vulkan 配置门已在 P6 接入（§12，HOST SIM）；剩余：GL-via-Screen、
   文本/IME/剪贴板/显示器事件、目标机（screen 服务 + Vulkan ICD）运行收据；
3. Vulkan 目标机运行（Screen WSI 已在 §12 接入，需 QNX Vulkan driver 与 P9 shaderc）或 GLES2 后端：
   myui `MYUI_GLES2` 已是可复用后端，接入 Screen EGL；
4. `ENGINE_NET_LOOP_POLL` 在高 fd 数下的 tunable（当前重建仅发生在
   注册变更时，稳态零开销）；
5. 目标机套件纳入日常验证（可选：qconn/ssh 驱动的自建 CI lane）。

## 8. 相关文件

- 平台描述符/契约：`engine/src/platform/platform_compat.h`、
  `engine/tests/test_platform_compat_simulated.c`（SIMULATE_QNX）
- poll 后端：`engine/src/network/net_loop_poll.c`、
  `engine/tests/test_net_loop.c`（QNX 段）、`engine/tests/test_net_loop_qnx`（CMake 目标）
- 效率冒烟：`engine/tests/test_qnx_perf_smoke.c`
- 目标机套件工作流：`engine/tools/qnx/gen_target_cmds.py`（宿主生成命令清单）、
  `engine/tools/qnx/run_target_suite.sh`（目标机运行器）
- 工具链：`engine/toolchain-qnx.cmake`、`engine/CMakePresets.json`（`qnx-cross`）
- fail-closed 修复：`engine/src/platform/platform_vk_surface.c`（`pvk_resolve` 条件定义）、
  `engine/src/platform/window_mobile.c`（QNX 守卫）
- Screen 窗口层：`engine/src/platform/window_screen.c`、CMake 选项 `ENGINE_QNX_SCREEN`、
  契约测试 `test_platform_compat_qnx_screen`

## 9. 2026-12-04 追加：平台时钟 deadline 与 EINTR

P5 Task 1 修复了 `time_delta_since` 对未来时间戳的无符号下溢，并区分睡眠续睡策略：普通 POSIX 继续使用 `nanosleep` 写回的剩余相对 `timespec`；QNX 读取一次单调时钟并规范化绝对 deadline，`EINTR` 后以相同 `TIMER_ABSTIME` deadline 重试，永久错误退出，读时钟失败不睡。`time_microseconds_checked()`、Windows QPC checked clock、现有失败/溢出 hook 及后续 API 均保留。

Linux GNU/Clang 宿主新增 `test_platform_time` 与 `test_platform_time_qnx`。后者只在私有测试目标定义 `ENGINE_PLATFORM_TIME_QNX_TEST=1`，通过 wrap `clock_gettime`/`clock_nanosleep` 验证一次规范化、相同 deadline 重试、永久错误不忙循环和读时钟失败不睡；没有在正式库或 Linux 全局定义 `__QNX__`。

验证收据：normal、ASan、UBSan、TSan focused 各 **2/2 PASS，0 FAIL**；normal 下两项时钟测试与 `test_profiler`、`test_mipmap_stream` 联合回归 **4/4 PASS，0 FAIL**。证据等级仅为 **HOST SIM PASS**；**真实 QNX NOT RUN**，不构成本节之后的新 qcc 或 Neutrino 目标机收据。详细 RED/GREEN 与配置见 `docs/testing/qnx_general_correctness.md`。

## 10. 2026-12-04 追加：crash 线程 ID 与信号掩码

P5 Task 7 让 QNX crash record 的 `tid` 使用 `(u64)(uintptr_t)pthread_self()`；现有 crash child 按 QNX 语义接受主线程 ID 1，不再要求 Linux 的 TID==PID、寄存器或 `/proc/self/maps` 模块元数据。Linux/macOS 的线程 ID 和 install/uninstall 行为保持。

QNX 的 mask 事务只位于 normal-context install/uninstall：安装在任何 handler 替换前保存调用线程 mask，临时屏蔽五类 crash 信号，状态就绪后恢复；部分 `sigaction` 安装失败时逆序恢复已替换 action，再恢复保存 mask、关闭 inbox fd，并保持 `break_crash_is_installed()==false`。初始 mask 查询失败在零次 handler 安装的情况下关闭 fd。卸载先对全部 crash 信号安装 noop（`SIG_IGN`）action，再恢复旧 action，最后以 `SIG_SETMASK` 恢复安装时保存的 mask；async-signal-safe handler 没有增加 mask 操作。

Linux GNU/Clang 的 `test_break_crash_qnx_sim` 直接编译正式 `break_crash.c`，仅该 executable 私有定义 `BREAK_CRASH_QNX_SIM=1` 并 wrap `sigaction`、`sigprocmask`、`pthread_self`；正式库与 Linux 全局均未定义 `__QNX__`。target contract 只允许这一份额外 SIM 源文件引用，正式 archive 仍为一个 TU、零链接依赖、39 个公共符号。

四个 HOST SIM 场景覆盖真实 crash record 的非零注入 pthread TID、初始 mask 保存与卸载恢复、noop 先于旧 action、部分安装逆序回滚/mask/fd/is_installed，以及初始 mask 查询失败。normal、ASan、UBSan 的 `qnx_sim + break_crash + target_contract` 均为 **3/3 PASS，0 FAIL**，构建与 CTest 使用并行 3。证据等级仅为 **HOST SIM PASS**；**真实 QNX TID/mask NOT RUN**，没有新增 qcc 或 Neutrino 目标机收据。详见 `docs/testing/qnx_general_correctness.md`。

## 11. 2026-12-04 追加：crash/QNX 跨平台 CI 回归

Run `47266568592` 暴露两个独立接线问题。第一，target contract 的精确宏正则依赖 CMake 正则转义行为，旧 CMake 3.28.3 对 `\{` 报警并无法匹配实际 PRIVATE 定义。现改用 bracket literal、`string(FIND)` 和按 literal 长度的单次 `SUBSTRING` 移除；剩余文本出现任何 `BREAK_CRASH_QNX_SIM` 仍失败。CMake 3.28.3/4.3.0 正常合同均 GREEN，目录级宏和重复允许行在两个版本下均 RED，archive 1 TU/零依赖/39 符号及三 wrap 规则未放宽。

第二，ARM64 job `144818520212` 并非 SIM 在 QEMU 中启动崩溃，而是 workflow 的 CTest 前缀正则选择了 SIM、显式构建 target 清单却漏掉它。CI 同版本 QEMU 8.2.2 对缺失二进制的对照同样无输出退出 1。`.github/workflows/ci.yml` 现已把 `test_break_crash_qnx_sim` 加入 ARM 构建清单，CTest 注册和 QEMU 执行保留，未引入 cross-compiling 跳过。

本地使用 GCC 13.3、GNU ld 2.42、Ubuntu ARM64 libc 2.39 与 QEMU 8.2.2 实际构建并运行普通 crash、QNX SIM 和交叉 target contract：**3/3 PASS、0 FAIL**。本机 normal/ASan/UBSan 同三项也各 **3/3 PASS、0 FAIL**。原始 CI 与复验日志位于 `build-p5-ci-47266568592/`。

新增收据等级是 **ARM64 Linux + QEMU USER PASS**，不是 Neutrino 目标机证据。**真实 QNX TID/mask 与 SDP/qcc NOT RUN**；post-fix GitHub CI 需后续推送后运行，当前不预先宣称通过。

## 12. 2026-12-05 追加：P6 Screen 窗口与 Vulkan WSI

P6 在当前 master 上选择性重实现 `55c4949d8992` 的 Screen/WSI 部分，以及 `6c3efb7e7853`、`678797648ae3` 中的 Screen 窗口与 Vulkan 配置门；没有 cherry-pick 或合并历史分支，没有恢复 X11/GLX/Xlib。代码提交 `c6b9da64`。

- **可取消关闭**：`SCREEN_EVENT_CLOSE` 只设置 `close_requested`，`platform_poll` 与 Wayland/Win32 一致，仍把本次队列中的后续事件全部处理完再返回 QUIT，因此关闭确认期间输入不会积压；`platform_cancel_close` 清除该标志，下一次 poll 返回 NONE。`platform_set_window_title` 在 QNX Screen 上仍返回 false，由测试钉住；`InputExtended` 保持不变。
- **初始化失败清理**：SIZE、FORMAT、USAGE 属性与 `screen_flush_context` 的返回值全部检查，任一失败走 `screen_destroy_handles`，`platform_create` 返回 NULL；`ENGINE_VULKAN` 构建的窗口 usage 追加 `SCREEN_USAGE_VULKAN`。
- **WSI backend**：新增 `PLATFORM_WSI_BACKEND_QNX_SCREEN = 6`。`SIMULATE_QNX_SCREEN` 或 `ENGINE_PLATFORM_QNX && ENGINE_QNX_SCREEN` 选择它；无 Screen 的 QNX 仍为 0。
- **Vulkan surface**：`platform_vk_surface.c` 增加 `VK_QNX_screen_surface` 分支，扩展列表为 `VK_KHR_surface` + `VK_QNX_screen_surface`，入口 `vkCreateScreenSurfaceQNX`；create-info 为 sType `1000378000`、context = `platform_display_native`（`screen_context_t`）、window = `platform_surface_native`（`screen_window_t`）。句柄缺失返回 UNAVAILABLE 且不查入口，入口缺失返回 PROC_MISSING，创建失败返回 CREATE_FAILED 并清零 surface。
- **描述符**：QNX + Screen + `ENGINE_VULKAN` 为 `ENGINE_VULKAN_SUPPORT_COMPILED` / `ENGINE_TARGET_GRAPHICS_API_VULKAN`，证据仍为 COMPILED；默认 Screen 与无 Screen 描述符不变。
- **配置门**：qnx `auto` 仍解析为 `headless`；`ENGINE_RHI_BACKEND=vulkan` 只有探测到 Screen 层才解析为 `vulkan` 并给 engine 定义 `ENGINE_VULKAN=1`，否则 FATAL；opengl/d3d12 等仍 FATAL；单独 `-DENGINE_VULKAN=ON` 也 FATAL。Screen 探测从平台分支前移到 RHI 门，两处共用同一结果。

### 12.1 RED/GREEN

| 任务 | RED（实现前实际输出） | GREEN |
|------|------|------|
| 1 可取消关闭 | `screen_close_is_cancellable` 与 `screen_close_leaves_later_events_queued`：`platform_poll(platform) != PLATFORM_EVENT_NONE`（7 例 4 过 3 败，第三个失败是前两例提前返回遗留的句柄计数） | 7/7 |
| 2 失败清理 | `screen_property_failure_cleans_up`：`platform == NULL is false`；`_vk` 变体 `screen_window_usage_matches_build`：`(g_last_usage & SCREEN_USAGE_VULKAN) != 0 is false` | 两个变体各 9/9 |
| 3 WSI backend | `test_platform_wsi_lifecycle_qnx_screen` 与 `test_platform_wsi_compile_matrix` 编译失败：`'PLATFORM_WSI_BACKEND_QNX_SCREEN' undeclared` | lifecycle 8/8，compile matrix 通过（新增 3 个 case） |
| 4 Vulkan surface | `test_platform_vk_surface_qnx_screen` 编译失败：`unknown type name 'PVkScreenSurfaceCreateInfo'`；token 合同：`platform_vk_surface.c missing platform branch token: ENGINE_PLATFORM_QNX`；ABI：`'PVkScreenSurfaceCreateInfo' undeclared` | screen 6/6，headless 3/3（实现前即通过，作为 fail-closed 守卫），ABI 2/2，合同通过 |
| 5 配置门/描述符 | `test_platform_compat_qnx_screen_vk`：`ENGINE_PLATFORM_COMPAT.vulkan_support != ENGINE_VULKAN_SUPPORT_COMPILED`；`test_qnx_rhi_backend_gate`：`qnx explicit vulkan with the Screen layer must configure: … ENGINE_RHI_BACKEND=vulkan is UNAVAILABLE on qnx (headless platform; Screen WSI is not integrated)` | 描述符三变体各 1/1；配置门 8 个嵌套配置加 1 次 vulkan→auto 重配置全部符合预期 |

### 12.2 测试方式与命令

- `test_platform_screen_simulated`（及 `_vk`，额外定义 `ENGINE_VULKAN=1`）以 `tests/fake_qnx_screen` 编译真实 `window_screen.c`；假 Screen 增加脚本化事件队列、单点失败注入和 context/window/event 存活计数。
- `test_platform_vk_surface_qnx_{screen,headless}` 以 `ENGINE_PLATFORM_QNX=1`（screen 变体加 `ENGINE_QNX_SCREEN=1`）编译真实 `platform_vk_surface.c`，用假 `get_proc` 捕获入口名与 create-info。
- `test_platform_vk_surface_abi_qnx_screen` 在宿主用 Khronos `vulkan/vulkan_screen.h` 逐字段钉死 `PVkScreenSurfaceCreateInfo`；假 Screen 头只提供结构体标签。真实 SDP 头的钉死仍由 qnx 交叉构建上的 `test_platform_vk_surface_abi` 承担。
- `test_qnx_rhi_backend_gate`（`tests/test_qnx_rhi_backend_gate.cmake`）仿照 `test_rhi_backend_selection`，用 `CMAKE_SYSTEM_NAME=QNX` + 宿主编译器做真实嵌套 configure，覆盖 auto（有/无 Screen）→ headless、vulkan + Screen → vulkan、vulkan 无 Screen / `ENGINE_QNX_SCREEN=OFF` → FATAL、opengl/d3d12 → FATAL、单独 `ENGINE_VULKAN=ON` → FATAL，共 8 个独立配置；另把 vulkan 树以 `auto` 重配置，要求回到 headless（评审发现的缓存残留 `ENGINE_VULKAN=ON` 曾使其 FATAL）。选择嵌套 configure 而不是文本断言，是因为门逻辑在编译前执行，宿主无需 SDP 即可真实跑通；Screen 层“找到”通过把缓存路径指向假 Screen SDK 实现，Vulkan/shaderc 路径同样以缓存短路，不测试发现逻辑。该测试只在 Linux 宿主注册：嵌套 configure 把宿主编译器当作 QNX 编译器使用，只有 Linux 上的 GCC/Clang 能满足；Windows/macOS lane 不运行它。
- 另以同一宿主 QNX 工具链、假 Screen SDK 和 `ENGINE_RHI_BACKEND=vulkan` 手工配置并构建 `engine` + `engine_rhi_vulkan`，编译通过。
- 构建：`cmake -S engine -B build-p6-normal -DCMAKE_BUILD_TYPE=Debug -DENGINE_RHI_BACKEND=opengl -DMYUI_PAL=dummy -DENGINE_BUILD_TESTS=ON`；ASan/UBSan 以 `CC=clang CXX=clang++` 加 `-DENGINE_USE_ASAN=ON` / `-DENGINE_USE_UBSAN=ON` 配置 `build-p6-asan` / `build-p6-ubsan`，`-j12`。
- focused：normal、ASan、UBSan 各 **14/14 PASS**（11 个可执行测试 + compile matrix、vk surface token 合同、QNX 配置门）。
- 全量（normal）：首次运行时，未提交的计划文件约束说明含命名契约禁用词，使 `test_repo_naming_contract` 失败；改写该说明并提交，再合入含工具 PAL 的新 master（`fbe30126`）后复跑，`ctest -j12` 共 509 项 **100% 通过，0 失败**，其中 4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），169.3 秒。
- 同一合入后，ASan、UBSan 树对 `screen|qnx|wsi_compile|wsi_lifecycle|vk_surface` 匹配的 24 项均 **24/24 PASS**，无 sanitizer 报告。
- 交叉编译检查：`zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror -pedantic -DENGINE_PLATFORM_WINDOWS=1` 编译 `platform_vk_surface.c` 通过；gcc/clang 以 `-Werror -pedantic` 编译 QNX 有/无 Screen 两种 `platform_vk_surface.c` 与有/无 `ENGINE_VULKAN` 的 `window_screen.c` 通过。

### 12.3 NOT RUN

- QNX SDP / qcc 真实交叉编译（x86_64、aarch64le），以及真实 `<screen/screen.h>`、`<sys/keycodes.h>` 下的 `_Static_assert` 与 ABI 钉死；
- 目标机 screen 服务下的窗口创建、关闭取消、指针/键盘事件；
- QNX Vulkan ICD 上的 `vkCreateScreenSurfaceQNX`、swapchain 与 present；
- 真实 SDP 中 `SCREEN_USAGE_VULKAN` 的取值（宿主假头中的数值是任意值）。

以上均未运行，证据等级仅为 **HOST SIM PASS / COMPILED**。注意：显式 `ENGINE_RHI_BACKEND=vulkan` 在真实 QNX 交叉配置时还要求 shaderc（`SHADERC_LIB`/`SHADERC_INCLUDE_DIR`），QNX SDP 不提供，因此在 P9 完成前真实交叉配置会在 shaderc 门失败；宿主配置门测试以缓存路径短路该检查。shaderc 交叉（P9）、myui Screen PAL（P7）、post/recovery（P8）、收据重写（P10）不在 P6 范围，仍为 PLANNED。

### 12.x 独立评审修复（2026-12-05）

独立评审未发现 Critical，发现两项 Important，均先 RED 后 GREEN：

| 问题 | RED | 修复 |
|---|---|---|
| qnx 显式 vulkan 树重配置为 `auto` 时 FATAL：vulkan 分支以 FORCE 写入的 `ENGINE_VULKAN=ON` 被当成用户的旧开关 | `test_qnx_rhi_backend_gate` 新增重配置用例：`qnx vulkan -> auto reconfigure must succeed` | qnx 门内，`auto` 且 `ENGINE_VULKAN` 不是用户选择时把缓存复位为 OFF；用户显式 `-DENGINE_VULKAN=ON` 仍 FATAL |
| CLOSE 后 `platform_poll` 立即 break，与 Wayland/Win32 的整队列处理不一致，关闭确认期间每帧只消费一个事件 | `screen_close_still_drains_later_events`：`input_key_down(input, 256) is false` | 删除 CLOSE 后的 break，队列处理完再返回 QUIT |

Minor 同步处理：`test_qnx_rhi_backend_gate` 只在原生 Linux 树注册（`ENGINE_PLATFORM STREQUAL "linux" AND NOT CMAKE_CROSSCOMPILING`），避免 ARM64/Android 交叉树把交叉编译器当宿主编译器；文首、§2.6、§7 中“Vulkan-via-Screen 仍是后续工作”的过时描述已改为指向本节；补充 shaderc 门限制。

### 12.y 原生 CI（2026-12-05）

评审修复 `6a2738da` 经一次性验证分支 `qnx-p6-validation`（仅额外一条 workflow 触发提交和一条空提交，均不进入主线）运行原生 CI：

- run `47384304211`：**23 success、3 skipped、0 failure**；Windows MSVC、Clang、Clang ASan、MinGW、win32 native surface，Linux 全部 lane（含 ASan+UBSan、TSan、ARM64 QEMU、clean-room），以及 macOS native Metal、macOS Redis 均 success。macOS Cocoa + MoltenVK 与 iOS 两条 lane 未分配到 runner、零步骤即被取消，不计为结果。
- 同一代码的重新触发 run `47388358337` 中，macOS Cocoa + MoltenVK（job `145234704855`）与 iOS build-only（job `145234704782`）均 success。
- 三个 skipped 与主线一致：Steam Deck 实机 GPU、D3D12 GPU runtime、Proton 参考 lane。

这些 lane 只覆盖宿主模拟、编译和配置门；真实 QNX 项仍全部 NOT RUN。

### 12.z P6b：输入来源过滤、manager close、resize、显示器与 headless surface 开关（2026-12-05）

P6b 补齐设计规格 §P6 在 master 上剩余的五项，参考 `origin/feat/qnx-compat` 的 `window_screen.c`、`platform_vk_surface.c` 与 `test_platform_screen_simulated.c` 选择性重实现，没有 merge 或 cherry-pick。提交：`5f263fee`（来源过滤）、`879f1a36`（manager close）、`20d2279c`（resize）、`50be5a06`（显示器/DPI）、`c3186e3a`（headless surface 开关）。

- **来源过滤**：POINTER、KEYBOARD 事件先用 `screen_get_event_property_pv(SCREEN_PROPERTY_WINDOW)` 取来源窗口，查询失败或不是本平台窗口即忽略。**CLOSE 事件同样过滤**（历史分支未过滤）：`platform.h` 对 `platform_cancel_close` 的约定是“本窗口的关闭按钮 / WM delete”，而 Screen context 也会收到它引用的其他窗口的 CLOSE，不过滤会让别的窗口关闭时本应用退出。来源查询失败的 CLOSE 也忽略，宁可漏一次关闭请求，也不因无法确认来源而退出。QNX 文档规定查询 `SCREEN_PROPERTY_WINDOW` 得到的非本 context 创建的窗口句柄需由调用方 `screen_destroy_window()` 释放，因此来源不是本窗口时立即释放该句柄（本窗口句柄不释放）。
- **manager close**：这是本项目私有的协作关闭协议，不是 QNX Screen 常量；标准 QNX 窗口管理器不会发送。协作方发送 `SCREEN_EVENT_MANAGER`，并且必须自行设置 `SCREEN_PROPERTY_WINDOW` 为目标窗口（QNX 文档未把 MANAGER 列为携带 WINDOW 属性的事件）。来源为本窗口且 `SCREEN_PROPERTY_SUBTYPE == PLATFORM_SCREEN_MANAGER_CLOSE_SUBTYPE`（`0x4d595543`，即 `MYUC`，宏定义在 `window_screen.c`）时设置 `close_requested`，与 CLOSE 一样可由 `platform_cancel_close` 取消；不移植历史分支的永久 `quit` 和收到后立即停止处理队列。
- **resize**：`platform_get_size` / `_logical_size` / `_drawable_size` 查询到的窗口 `SCREEN_PROPERTY_SIZE` 与 WSI 记录不同时调用 `platform_wsi_surface_resize`，WSI 状态变为 `PLATFORM_WSI_RESIZED`；非正尺寸被忽略，保留上一次尺寸。
- **显示器与 DPI**：`platform_get_monitor_count` / `platform_get_monitor_info` 读取 context 的 `SCREEN_PROPERTY_DISPLAY_COUNT` / `DISPLAYS`；数量为负或大于 64（`PLATFORM_SCREEN_MAX_NATIVE_DISPLAYS`）视为查询失败且不取列表，列表中有 NULL 也失败，结果截断到 `PLATFORM_MAX_MONITORS`。每个显示器读 SIZE（必须为正）、POSITION（必需），ID_STRING（缺失时为 `Screen N`，总是 NUL 结尾）、MODE 刷新率（仅 `SCREEN_DISPLAY_MODE_REFRESH_VALID`）、DPI（缺失时按 PHYSICAL_SIZE 毫米换算，再缺失为 96）；scale = 四舍五入 dpi/96，最小 1，超出 `INT32_MAX` 时饱和。primary 为窗口 `SCREEN_PROPERTY_DISPLAY` 所在显示器，窗口尚未关联显示器时为第一个。任何失败返回 false 且 `out` 清零。`platform_get_dpi` 改为返回 primary 显示器的 DPI，无显示器时为 96（与其他后端 NULL/未知时的 96 一致）；`platform_get_content_scale` 等仍为 1，未改变输入坐标语义。
- **headless surface 开关**：QNX + Screen 下 `BREAK_VK_HEADLESS_SURFACE=1`（其他值或未设置均不生效）时，`platform_vk_required_instance_extensions` 返回 `VK_KHR_surface` + `VK_EXT_headless_surface`，`platform_vk_create_surface_handles` 经 `vkCreateHeadlessSurfaceEXT` 创建（create-info sType `1000256000`，`PVkHeadlessSurfaceCreateInfo` 由 ABI 测试对照宿主 Khronos 头逐字段钉死），`ENGINE_VULKAN` 窗口不再声明 `SCREEN_USAGE_VULKAN`。判断函数 `platform_vk_headless_surface_requested` 放在 `platform_vk_surface.h`，窗口层与 surface 层共用。master 的 `rhi_vk.c` 只经 PAL 取扩展和创建 surface，所以开关无需改 RHI；该路径只离屏渲染、不向 Screen 呈现。CPU readback + Screen post（`BREAK_VK_SCREEN_POST`）属于 P8，未移植。环境变量直接用 `getenv` 读取：`rhi_runtime.h` 的 getenv 注入只服务 RHI 后端选择，PAL 层没有同类接缝；测试用 `TEST_SETENV` / `TEST_UNSETENV` 设置并在每例结束时清除。

#### RED/GREEN

| 任务 | RED（实现前实际输出） | GREEN |
|------|------|------|
| 1 来源过滤 | `screen_input_from_other_windows_is_ignored`：`input->mouse_x != 0.0f (diff=50)`；`screen_close_of_other_windows_is_ignored`：`platform_poll(platform) != PLATFORM_EVENT_NONE` | 11/11（两个变体） |
| 2 manager close | `screen_manager_close_filters_source_and_subtype`：`platform_poll(platform) != PLATFORM_EVENT_QUIT` | 12/12 |
| 3 resize | `screen_size_change_resizes_wsi_surface`：`wsi.state != PLATFORM_WSI_RESIZED` | 13/13 |
| 4 显示器/DPI | 7 个 `screen_monitor_*` 用例全部失败，如 `platform_get_monitor_count(platform) != 1u`、`platform_get_monitor_info(platform, 0u, &info) is false`、`monitor_info_is_zero(&info) is false` | 20/20 |
| 5 headless 开关 | `test_platform_vk_surface_qnx_screen`：`"VK_QNX_screen_surface" != "VK_EXT_headless_surface"`、`platform_vk_create_surface_handles(...) != PLATFORM_VK_SURFACE_OK`、`"vkCreateScreenSurfaceQNX" != "vkCreateHeadlessSurfaceEXT"`；`_vk` 变体：`(g_last_usage & SCREEN_USAGE_VULKAN) == 0 is false`；ABI 测试编译失败：`'PVkHeadlessSurfaceCreateInfo' undeclared` | screen simulated 两个变体各 21/21；vk surface screen 9/9、headless 3/3；ABI（qnx_screen 与宿主）各 3/3 |

（表中 RED 时，失败用例提前返回会遗留句柄计数，后续 `screen_property_failure_cleans_up` 等用例连带失败；实现后全部恢复。）

#### 命令与结果

- 配置：`cmake -S engine -B build-p6b-normal -DENGINE_BUILD_TESTS=ON`；`build-p6b-asan` / `build-p6b-ubsan` 加 `-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DENGINE_USE_ASAN=ON` / `-DENGINE_USE_UBSAN=ON`，sanitizer 树只构建 focused 目标。
- focused：`ctest -R "screen|qnx|wsi|vk_surface" -j12`，normal、ASan、UBSan 各 **27/27 PASS**，无 sanitizer 报告。
- 全量 normal：见 `docs/Implementation_Status.md` 的 P6b 条目。
- `zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Wpedantic -Werror -DENGINE_PLATFORM_WINDOWS=1` 编译 `platform_vk_surface.c` 通过；gcc 以同样选项编译 QNX 有/无 Screen 两种 `platform_vk_surface.c` 通过。

#### NOT RUN

- QNX SDP / qcc 交叉编译，以及真实 `<screen/screen.h>` 中 `SCREEN_EVENT_MANAGER`、`SCREEN_PROPERTY_SUBTYPE`、`DISPLAY_COUNT`、`DISPLAYS`、`DPI`、`PHYSICAL_SIZE`、`MODE`、`ID_STRING`、`screen_display_mode_t` 的取值与布局（假头数值为任意值）；
- **首要目标机核对项**：libscreen 对本 context 创建的窗口，事件 `SCREEN_PROPERTY_WINDOW` 是否返回同一个本地句柄。来源过滤依赖 `source == p->win`；若真实实现每次返回新句柄，所有输入和关闭事件都会被忽略，窗口将无法关闭。宿主模拟按“本窗口返回原句柄、其他窗口返回需释放的新句柄”建模，不能证明该假设；
- 目标机 screen 服务下的来源过滤、manager close subtype、窗口尺寸变化、多显示器枚举；
- QNX Vulkan ICD 上的 `VK_EXT_headless_surface` 与 `vkCreateHeadlessSurfaceEXT`。

证据等级仅为 **HOST SIM PASS / COMPILED**。

#### 独立评审修复

独立评审无 Critical。Important：其他窗口句柄泄漏已修复——假 SDK 改为对其他窗口每次查询分配需释放的新句柄后，`screen_input_from_other_windows_is_ignored` 等用例在 `g_window_count != 0` 处 RED，修复后 focused 27/27 GREEN；manager close 改述为项目私有协议；句柄同一性假设列入 NOT RUN 首项。Minor：headless 开关辅助函数仅在 QNX+Screen 编译，并注明只应在启动前设置环境变量。未加入来源查询失败的调试日志，因为宿主模拟目标不链接日志模块。显示器列表 64 项上限下的热插拔竞争、旋转显示器 PHYSICAL_SIZE 回退与 `platform_get_dpi` 查询成本保留为已知限制。

#### 原生 CI

评审修复后的 `70899431` 经一次性验证分支 `qnx-p6b-validation`（只额外一条 workflow 触发提交，不进入主线）运行 CI run `47402746030`：**25 success、3 skipped、0 failure**。Windows MSVC、Clang、Clang ASan、MinGW、win32 native surface，Linux 全部 lane，macOS native Metal、Cocoa + MoltenVK、Redis、Snowflake 以及 iOS build-only 均 success；三个 skipped 与主线相同。本地 normal 全量 518/518（4 个既有 SKIP），ASan、UBSan focused 各 27/27。`master` 以 fast-forward 前进到 `70899431`。
