# QNX 平台兼容

> **当前状态（2026-12-05，主线 `6aeda412`）先看 §0。** §1–§8 是 2026-10-26 `feat/qnx-compat` 历史里程碑的原始记录，保留作历史；其中“真机 144/144”等收据对应历史提交 `6be46bd1`/`0b90056f`，不是当前主线的证据。

## 0. 当前能力矩阵（按主线提交重写，2026-12-05）

证据等级：**TARGET** = 当前主线在 QNX 目标机运行通过；**HISTORICAL TARGET** = 只有历史提交的目标机收据，之后相关代码已修改；**HOST SIM** = 宿主用假 SDK 运行真实源码通过；**COMPILED** = 仅编译/配置门证据；**NOT RUN** = 无证据；**PLANNED/DEFERRED** = 未实现。

自历史收据提交 `6be46bd1`（2026-10-26）以来，QNX 路径（`window_screen.c`、`mypal/screen/`、`rhi_vk_screen_post.c`、`platform/time.c`、`platform_vk_surface.c`）在主线上又有 42 个提交，所以下表没有一项是 TARGET。

| 能力 | 当前主线状态 | 证据等级 | 依据 |
|------|--------------|----------|------|
| 平台描述符、`poll()` net_loop、引擎核心与 myui headless | 已实现 | HISTORICAL TARGET + HOST SIM | 历史目标机 144/146（§5）；当前宿主 `test_platform_compat_qnx_screen`、`test_platform_compat_qnx_screen_vk`、`test_net_loop_qnx` |
| 时钟 deadline/EINTR、crash 线程 ID 与信号掩码（P5） | 已实现 | HOST SIM（另有 ARM64 Linux QEMU user） | §9–§11 |
| Screen 窗口：可取消关闭、属性失败清理、来源过滤与外窗句柄释放、manager close、resize→WSI、显示器/DPI、滚轮方向（P6/P6b/P7 修正） | 已实现 | HOST SIM | §12、§12.z、§13.6；首要目标机核对项：事件 `SCREEN_PROPERTY_WINDOW` 对本窗口是否返回同一句柄 |
| 显式 Vulkan 配置门、`VK_QNX_screen_surface`、`BREAK_VK_HEADLESS_SURFACE`（P6/P6b） | 已实现 | HOST SIM + COMPILED | §12；真实 QNX Vulkan ICD NOT RUN |
| Vulkan CPU 回读→Screen post 与 present 恢复，`BREAK_VK_SCREEN_POST`（P8 引擎侧） | 已实现 | HOST SIM（post 模块）+ COMPILED（`rhi_vk.c` 回读路径） | §14；回读信号量/屏障/1 秒 fence 等待从未运行 |
| myui 最小软件 Screen PAL（P7） | 已实现 | HOST SIM | §13；字节序、SYM/CAP、滚轮、manager subtype 依据 Qt QNX 插件源码，未上机 |
| myui 软件光标（P9a） | 已实现 | HOST SIM | §15；原生 pointer session 光标 DEFERRED |
| 应用级剪贴板/IME 测试服务（P9b） | 已实现 | HOST SIM（Linux 宿主实际运行真实 AF_UNIX socket，无假 SDK）+ COMPILED（macOS、musl、arm64 Linux） | §16；不是 OS 剪贴板/系统 IME，不监听网络，不承诺认证或加密；qcc 编译与目标机 NOT RUN |
| myui Vulkan canvas→Screen 挂载（P8/P9c，`my_window_enable_gpu(MY_GPU_VULKAN)`） | 已实现 | HOST SIM（宿主真实 Vulkan：Intel Mesa、NVIDIA、lavapipe） | §17（含 §17.7 评审修复）；真实 QNX Vulkan ICD 与显示 NOT RUN |
| GLES/ANGLE、TLS/ASan 兼容层、AArch64 QEMU 与部署脚本、shaderc/SwiftShader/ANGLE 固定版本（P9） | 未实现 | BLOCKED | 需要 ANGLE 源码、QNX SDP 或 QNX 目标机，本机均没有 |
| QNX SDP/qcc 交叉编译当前主线 | — | NOT RUN | 本机无 SDP；最近一次交叉编译收据是历史提交 `6be46bd1` |
| 当前主线在 QNX 目标机运行（x86_64 或 aarch64le） | — | NOT RUN | 无目标机 |

### 0.1 重新取得目标机收据的步骤

每份收据必须记录：源码提交 SHA、架构（x86_64/aarch64le）、SDP 版本、完整命令、日志文件与每条命令的退出码。宿主全绿不能替代这些收据。

1. 在主仓库对要验收的提交执行 `git archive`，按 §4.1 用 SDP 工具链交叉编译 normal 树（`ENGINE_RHI_BACKEND=auto`，即 headless）。
2. 部署到目标机，运行 headless 套件（§4.1 的运行器），记录通过数和失败项。
3. 有 Screen 服务时，以 `MYUI_PAL=screen` 配置并运行仅在 QNX 注册的真实服务套件 `test_mypal_screen_runtime`、`test_myui_screen_e2e`（其他 Screen 套件依赖假 SDK，不能对真实服务编译）。引擎窗口层目前没有连接真实 Screen 服务的运行时测试；历史分支的 `test_platform_qnx_screen_runtime` 未移植，需要时另行设计。
4. 首先核对 §0 表中的目标机核对项：事件窗口句柄同一性、RGBX8888 字节序、SYM/CAP 文本、滚轮方向、manager close subtype、`screen_send_event` 唤醒、vsync 下 buffer 保持。
5. 有支持 `VK_QNX_screen_surface` 的 ICD 时，以 `ENGINE_RHI_BACKEND=vulkan` 构建并运行 `test_vulkan`；有 `VK_EXT_headless_surface` 时再分别设置 `BREAK_VK_HEADLESS_SURFACE=1` 与 `BREAK_VK_SCREEN_POST=1` 运行。
6. 把结果回填 §0 表，状态改为 TARGET，并在 `docs/testing/branch_completion_matrix.md` 对应行写明收据位置。

## 1. 范围与证据等级（历史，2026-10-26）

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
  `MYUI_PAL=screen` 选择 P7 软件 Screen PAL（§13），只允许 QNX 目标；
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

## 5. 已验证状态（历史，2026-10-26，分支 feat/qnx-compat；不是当前主线收据，见 §0）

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

## 7. 升级路径（历史；当前进度以 §0 为准）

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

#### P7 评审后追加（2026-12-05，分支 `qnx-p7-screen-pal`）

`window_screen.c` 随 P7 独立评审做了两处改动（详见 §13.6 I3、I4；基于 Qt QNX 插件源码，尚未在目标机验证）：manager close 除私有 `0x4d595543` 外也接受标准 `SUBTYPE == SCREEN_EVENT_CLOSE`（`758f977b`，仍可 `platform_cancel_close`）；原始 `SCREEN_PROPERTY_MOUSE_WHEEL` 取反后写入 `scroll_dy`，与 Win32 一致以向上为正（`92ee8241`）。`test_platform_screen_simulated` 两个变体各 22/22。上文“manager close 是项目私有协议、标准窗口管理器不会发送”的描述已被这一改动取代。

#### 原生 CI

评审修复后的 `70899431` 经一次性验证分支 `qnx-p6b-validation`（只额外一条 workflow 触发提交，不进入主线）运行 CI run `47402746030`：**25 success、3 skipped、0 failure**。Windows MSVC、Clang、Clang ASan、MinGW、win32 native surface，Linux 全部 lane，macOS native Metal、Cocoa + MoltenVK、Redis、Snowflake 以及 iOS build-only 均 success；三个 skipped 与主线相同。本地 normal 全量 518/518（4 个既有 SKIP），ASan、UBSan focused 各 27/27。`master` 以 fast-forward 前进到 `70899431`。

## 13. 2026-12-05 追加：P7 最小软件 myui Screen PAL

P7 在当前 master 上选择性重实现 `6c3efb7e7853` 的 myui Screen PAL，以及 `678797648ae3` 中属于最小闭环的 KEY_CAP Unicode、相对指针、进程内剪贴板、非原生 IME 状态和有界批处理；没有 cherry-pick 或合并历史分支。ANGLE/GLES（`my_pal_screen_gl.c`）、Unix-socket IPC（`my_pal_screen_ipc.c`）、软件/原生 cursor（`my_pal_screen_cursor.c`、pointer session）和 Vulkan surfaceless provider 不在 P7 范围：GL/IPC/cursor 留给 P9，Vulkan post/recovery 留给 P8。没有恢复 X11/GLX/Xlib。软件 cursor 已在 P9a 完成（§15）。

代码提交：`84f4846d`（RGBA8888）、`d561b28c`（dirty 并集）、`2ea2c40b`（假 Screen 服务）、`153337c4`（PAL、测试与构建接线）。

### 13.1 范围

- **生命周期与错误清理**：`my_pal_screen_create` 依次创建 context、接收事件、唤醒事件并设置唤醒 cookie，任一步失败都销毁已建句柄。窗口创建检查 SIZE/FORMAT(RGBX8888，§13.6 评审修复前为 RGBA8888)/USAGE(READ|WRITE)/VISIBLE/flush/create buffers、首个 buffer 的 POINTER/STRIDE 与标题，失败释放 native window 与内存。事件处理中销毁窗口（`native_depth`）和 timer 回调中销毁 loop 均延迟到安全点释放。
- **双 buffer、CPU shadow、dirty 包围盒**：每窗口两个 Screen render buffer，每个 buffer 一次性包装成 `my_lcd_mem` 并复用（后续帧不再查询 POINTER/STRIDE，也不分配）。acquire 时从 CPU shadow 恢复该 buffer 缺失的像素，所以交替的不相交 dirty 不会丢历史像素（§13.6 评审修复后只复制缺失 damage，之前每帧复制整个 shadow）；`my_window_paint` 以所有 dirty rect 的并集开始帧，PAL 只 post 一个包围盒。像素格式见 §13.6 C3：最初为共享代码新增的 `MY_PIXEL_FORMAT_RGBA8888`，评审后改用既有 `MY_PIXEL_FORMAT_BGRA8888` 并撤回该共享改动。
- **非阻塞 dequeue/post 与恢复**：dequeue 与 post 均用 `SCREEN_DONT_BLOCK`；`EWOULDBLOCK` 返回 `MY_RET_PENDING`，其他错误返回 `MY_RET_FAIL`。post 失败保留已获取 buffer 和未显示 damage，下一帧把它与新 dirty 合并后再 post。shadow/LCD 包装 OOM 与 POINTER/STRIDE 失败会归还 buffer；resize 中途失败把窗口置为 `buffer_replace_failed`，`get_lcd` 返回 NULL、`begin_frame` 返回 FAIL，再次 resize 可恢复。外部改变 SIZE 或 `SCREEN_EVENT_PROPERTY`(SIZE) 触发重建并投递 `MY_EVENT_RESIZE`。
- **事件循环**：`run` 每轮先 drain 有界批次（256），再 fire timer，再以 timer 截止时间（有待处理项时为 0）调用 `screen_get_event`；`EINTR` 重试，其他错误使 `run` 返回 FAIL。`post_event` 复制 IME 文本；队列非空期间只发一次唤醒（wake 合并）。每批先从队列摘下再无锁派发，handler 中新提交的命令进入下一批；loop 在批内被销毁时，同批后续命令只释放不执行。`run` 返回前有限 drain 当时已排队的项；`destroy` 释放未执行命令的 payload。
- **输入**（§13.6 评审修复后的语义）：键盘按 Qt QNX 插件模型，`KEY_CAP_VALID` 必需，键值为有效 SYM（非 0xFFFFFFFF）否则 CAP，文本只来自有效 SYM：可打印 ASCII 只作为 `MY_EVENT_KEY_DOWN`（文本控件在无 Ctrl 时插入），其他字符只作为 UTF-8 `MY_EVENT_IME_COMMIT`（拒绝代理区、私用区与 >U+10FFFF），同一按键不会两者都发；PC 键与小键盘映射、Shift/Ctrl/Alt、BACK_TAB 加 Shift。指针坐标取 `SCREEN_PROPERTY_SOURCE_POSITION`，按钮变化，滚轮取反后投递。`SCREEN_EVENT_CLOSE`，以及 subtype 为 `SCREEN_EVENT_CLOSE` 或项目私有 `MY_PAL_SCREEN_MANAGER_CLOSE` 的 manager 事件，投递带源窗口的 `MY_EVENT_QUIT`。
- **能力边界**：剪贴板只保存在 PAL 实例内（`my_pal_screen_clipboard_is_process_local()` 返回 true，不同 PAL 实例互不可见，截断按 UTF-8 边界）；没有系统 IME（`my_pal_screen_has_native_ime()` 返回 false），`ime_set_enabled/surrounding/spot` 只记录状态供测试读取，文本只来自键盘 SYM。GL（`gl_enable`/`gl_enable_api`）、`vk_create_surface`、`set_cursor`（P9a 起非 NULL，见 §15）、`move`、`begin_move` 槽位为 NULL，包装函数按 `my_pal.h` 约定返回 NULL / `MY_RET_NOT_SUPPORTED` / `MY_RET_INVALID_PARAMS`；scale 固定 1.0。

### 13.2 构建门

- `MYUI_PAL=screen` 在非 QNX 上 FATAL（`engine/CMakeLists.txt` 与 `engine/src/myui/mypal/CMakeLists.txt` 各有一道：`MYUI_PAL=screen requires QNX Screen`）；QNX 上还要求 `ENGINE_QNX_SCREEN` 找到 `screen/screen.h` 与 libscreen，然后把 PAL 编进 `myui_core` 并定义 `MYUI_PAL_SCREEN=1`。已在 Linux 宿主实际验证两处 FATAL。
- `MYUI_PAL=screen` 时只注册连接真实服务的 `test_mypal_screen_runtime` 与 `test_myui_screen_e2e`（找不到服务时退出码 77，`MYUI_SCREEN_PAL_REAL_SERVICE=1`）。failures/concurrency/present/stability 依赖 `fake_screen_pal.h` 与假服务 hook，不能对真实 libscreen 编译，不注册，并在该宏下 `#error`（§13.6 C2；本节最初写的“六个都注册”是错误的）。这两个只有 QNX 能配置，本轮 **NOT RUN**。
- 其他非 Windows GCC/Clang 宿主构建静态库 `myui_screen_pal_sim`：直接编译真实 `my_pal_screen.c`、宿主专用分发 `tests/fake_qnx_screen_pal/screen_sim_pal.c`（`my_pal_create` 固定返回 Screen PAL）、`time.c` 与假服务 `tests/fake_qnx_screen_pal/fake_screen_pal.c`，注册六个 `*_sim` 测试（标签 `headless;platform_contract;myui_screen`）。不编译共享 `my_pal.c`/`my_pal_dummy.c`，因此与 `MYUI_PAL` 无关（§13.6 C1）。
- 假 Screen 服务与 P6 的 `tests/fake_qnx_screen` 分开，不修改后者：它模拟 buffer 的 free/acquired/front 状态、只在 post 的 dirty rect 内更新的显示图像、按 context 的事件队列和带超时阻塞的 `screen_get_event`（send 唤醒）、manager context 定向投递，以及每个调用的 hook（计数与 errno 注入）。历史测试中的 `-Wl,--wrap` 全部改为这个 hook。

### 13.3 RED/GREEN

| 任务 | RED | GREEN |
|------|------|------|
| RGBA8888（`84f4846d`） | `test_myui_vgcanvas_backend` 编译失败：`'MY_PIXEL_FORMAT_RGBA8888' undeclared`（3 个新用例） | 54/54 |
| dirty 并集（`d561b28c`） | `window_paint_begins_with_union_of_dirty_rects`：`g_window_dirty_frame_capture.dirty.w != expected.w`（267 过 1 败） | 268/268 |
| PAL 与六个宿主套件（`2ea2c40b`、`153337c4`） | 以只含头文件 include 的空 `my_pal_screen.c` 构建 runtime 套件：链接失败 `undefined reference to 'my_pal_screen_create'` 等 | runtime 14/14、failures 17/17、concurrency 3/3、present 3/3、E2E 1/1、stability 3/3 |

PAL 套件按 runtime → failures → concurrency → present → E2E → stability 顺序运行。由于实现与测试同批移植，另做了变异门，证明各套件确实约束对应行为：对 `my_pal_screen.c` 逐一注入 12 个变异，每个都被所属套件捕获，之后源文件 SHA-256 与变异前一致（`ceeee32f…`），变异均未提交：

| 规格项 | 变异 | 捕获套件与失败 |
|------|------|------|
| 1 错误清理 | 窗口属性失败时不销毁 native window | failures 5 例失败：`destroyed_windows == windows` |
| 2 CPU shadow | 跳过 acquire 后的 shadow 恢复 | present 全部失败：`content_errors == 0u` |
| 2 dirty 包围盒 | post 宽度 +1 | present：`rect_errors == 0u` |
| 3 damage 合并 | 不合并未显示 damage | failures：`last_post_rect … == 22 && … == 23` |
| 3 PENDING | `EWOULDBLOCK` 不再映射为 PENDING | failures 2 例：`… == MY_RET_PENDING` |
| 4 wake 合并 | 每次 post 都发唤醒 | concurrency：`screen_run_concurrency(1u)`、`wake_count != 2` |
| 4 有界批次/销毁 | 批内销毁后仍派发后继 | concurrency：`state.child_executed != 0` |
| 5 Unicode | 不投递 KEY_CAP commit | runtime：`g_native_count != 7` |
| 5 滚轮 | 丢弃滚轮 | runtime 2 例：`g_native_count != 8` / `!= 5` |
| 5 close | 忽略 manager close | runtime：`g_native_count != 1` |
| 6 剪贴板 | set 返回 NOT_SUPPORTED | runtime：`set_text … != MY_RET_OK` |
| 6 IME | `has_native_ime` 返回 true | runtime：`my_pal_screen_has_native_ime() is true` |

宿主测试相对历史版本的改动：`--wrap` 改为 hook；stability 读取假服务的成功计数作为 native 句柄收支；去掉 cursor/pointer session、GLES、IPC、Vulkan 用例；stability 的四生产者 soak 增加每生产者 4096 条在途上限（`max_in_flight` 打印在收据行中）。不加上限时，宿主上不限速的 1 秒回归会排队约 2000 万条命令、驻留约 3.8 GiB；加上限后约 9 MiB，0 FIFO/失败错误。

### 13.4 命令与结果

```bash
cmake -S engine -B build-p7-normal -DENGINE_BUILD_TESTS=ON
cmake --build build-p7-normal -j12
(cd build-p7-normal && ctest -R "mypal|myui_screen|my_lcd|vgcanvas|myui_window")
for s in ASAN UBSAN TSAN; do
  cmake -S engine -B build-p7-${s,,} -DENGINE_BUILD_TESTS=ON \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DENGINE_USE_$s=ON
done
```

- focused（6 个 `*_sim` + `test_myui_vgcanvas_backend` + `test_myui_window_manager`）：normal **8/8**；Clang ASan（`detect_leaks=1`）**8/8**、Clang UBSan（`halt_on_error=1`）**8/8**，均无 sanitizer 报告。sanitizer 树只构建 focused 目标。
- TSan：Clang `-DENGINE_USE_TSAN=ON`（`halt_on_error=1`）下 runtime、concurrency、stability 三个多线程/唤醒相关套件 **3/3**，0 个 ThreadSanitizer 报告；已用 `nm` 确认三个 sanitizer 树的可执行文件均含对应运行时符号。
- 全量 normal：`ctest -j12` 共 524 项 **100% 通过、0 失败**，4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），180.4 秒；含 `test_repo_naming_contract`。
- 交叉编译：`zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror` 编译 `my_lcd_mem.c`、`my_vgcanvas_soft.c`、`my_window.c`、`my_pal.c` 通过；`-target aarch64-macos` 编译前三者通过。只是编译证据。

宿主吞吐数字（例如 present 小 damage 每秒约 22 万次 accepted post）只反映假服务内存拷贝，不是 Screen 或显示性能。

### 13.5 NOT RUN

- QNX SDP / qcc 交叉编译 `my_pal_screen.c`，以及真实 `<screen/screen.h>`、`<sys/keycodes.h>` 常量（假头数值是任意值，keycodes 按 QNX 布局手写）；
- `MYUI_PAL=screen` 下连接真实 screen 服务的六个套件：`test_mypal_screen_runtime`、`test_mypal_screen_failures`、`test_mypal_screen_concurrency`、`test_mypal_screen_present`、`test_mypal_screen_stability`、`test_myui_screen_e2e`；
- 真实 Screen 的 `EWOULDBLOCK`、post 后 buffer 归还、manager close 投递、KEY_CAP 填充方式与显示帧率；
- QNX 上的 ASan/UBSan（规格要求的 QNX sanitizer 运行需要目标机）。

证据等级：**HOST SIM PASS / COMPILED**。

### 13.6 独立评审修复（2026-12-05）

QNX 语义依据 Qt QNX 平台插件源码：[`qqnxbuffer.cpp`](https://raw.githubusercontent.com/qt/qtbase/dev/src/plugins/platforms/qnx/qqnxbuffer.cpp)（像素格式）、[`qqnxscreeneventhandler.cpp`](https://raw.githubusercontent.com/qt/qtbase/dev/src/plugins/platforms/qnx/qqnxscreeneventhandler.cpp)（键盘、滚轮、指针、manager close、CLOSE 后释放），以及 [`qqnxrasterwindow.cpp`](https://raw.githubusercontent.com/qt/qtbase/dev/src/plugins/platforms/qnx/qqnxrasterwindow.cpp)（buffer 内容保留）。**以下语义均基于 Qt QNX 插件源码，尚未在目标机验证。**

提交：`a99490ac`（C1）、`b89ebcc9`（C2）、`955c8ba2` + `aa6caa48`（C3）、`054140e3`（I1）、`5759be68`（I2）、`758f977b`（I3）、`92ee8241`（I4）、`fd32b3c2`（I5）、`8730e1d2`（M3）、`3609d16b`（M2/M4）、`1209a744`（M5）。

| 项 | 修复 | RED（实现前实际输出） | GREEN |
|------|------|------|------|
| C1 sim 选错 PAL | `myui_screen_pal_sim` 链接 `myui_core`，后者 PUBLIC 导出 `MYUI_PAL_WAYLAND`/`MYUI_PAL_COCOA`，sim 内的共享 `my_pal.c` 因此分发到 Wayland/Cocoa。改为宿主专用 `screen_sim_pal.c`（固定 `my_pal_screen_create`），sim 不再编译 `my_pal.c`/`my_pal_dummy.c`，也消除重复符号 | `/tmp/p7-wayland`（`-DMYUI_PAL=wayland`）：`runtime_sim (SEGFAULT)`、`failures_sim (Timeout)`，其余四个 Failed，0/6 | 同一 wayland 树 6/6 |
| C2 真实服务注册 | `MYUI_PAL=screen` 只注册 runtime、e2e；四个假服务套件在 `MYUI_SCREEN_PAL_REAL_SERVICE` 下 `#error` | 以只含 `screen/screen.h`、`sys/keycodes.h` 的模拟 SDP 目录做 `gcc -fsyntax-only -DMYUI_SCREEN_PAL_REAL_SERVICE=1`：failures/concurrency/present/stability `fatal error: fake_screen_pal.h：没有那个文件或目录` | runtime、e2e 语法检查 rc=0；其余四个报 `cannot build against real libscreen` |
| C3 字节序 | `SCREEN_FORMAT_RGBA8888`/`RGBX8888` 是本机字节序打包的 `0xAARRGGBB`/`0xXXRRGGBB`（Qt 映射为 `Format_ARGB32_Premultiplied`/`Format_RGB32`），小端内存为 B,G,R,A。LCD 改用既有 `MY_PIXEL_FORMAT_BGRA8888`；窗口改为 `SCREEN_FORMAT_RGBX8888`，合成器忽略 alpha 字节，窗口必然不透明，不依赖每处清屏都写 0xFF。假服务按打包字值解码。共享 `MY_PIXEL_FORMAT_RGBA8888` 已无其他使用者，整体 revert `84f4846d`（含其 3 个测试） | `screen_red_fill_lands_as_packed_argb_bytes`：`pixel[0] == 0u`、`pixel[2] == 0xFFu` 失败 | present 4/4，vgcanvas backend 通过 |
| I1 外窗句柄 | 事件 `SCREEN_PROPERTY_WINDOW` 不属于本 PAL 的窗口时 `screen_destroy_window` 释放该本地句柄（CLOSE 时这也就是 Qt `finishCloseEvent` 做的释放）。本 PAL 的窗口在 destroy 前一直在链表中，匹配到的句柄永不释放。假服务对接收 context 未创建的窗口每次查询分配新句柄 | `screen_foreign_window_events_release_handles`：`live windows before=2 after=7` | failures 18/18；自有窗口 CLOSE 后仍可 post |
| I2 键盘 | 见 §13.1 输入；Shift+a 只得 "A"，Ctrl+Shift+Z 不插入 | runtime `g_native_count != 8`；E2E `edit text: "qAaz"` | runtime 15/15，E2E 1/1（文本 "qA"） |
| I3 manager close | PAL 与 `window_screen.c` 同时接受 `SUBTYPE == SCREEN_EVENT_CLOSE` 与私有 `0x4d595543`；engine 侧仍可 `platform_cancel_close` | runtime `screen_standard_manager_close_subtype`：`g_native_count != 1`；simulated `screen_standard_manager_close_subtype_is_cancellable`：`platform_poll(platform) != PLATFORM_EVENT_QUIT` | runtime 15/15；simulated 两个变体各 22/22 |
| I4 滚轮 | 原始 MOUSE_WHEEL 正值为向下（Qt `wheelDelta *= -10`）；engine `scroll_dy` 与 Win32 一致以向上为正，myui delta 与 Wayland PAL 一致以向上为正，两处都取反 | simulated `input->scroll_dy != -2.0f (diff=4)`；runtime `delta != -3`、`delta != -2` | 同上 |
| I5 整帧 shadow 拷贝 | 每个 buffer 记录自它与 shadow 一致以来、从另一 buffer post 出去的 damage 并集，acquire 时只复制这部分；新包装的 buffer 初始为全窗口 stale，resize 后重新包装 | `screen_damage_and_buffer_reuse`：8 个 16x12 帧复制 `1843200` 字节（8 整帧） | 一次整帧追平 + 7×768 字节，与预期精确相等；present/failures/stability 内容校验通过 |
| M1 | `docs/myui_integration.md` 改述：dirty 并集只对 Screen PAL 有效，其他 canvas 忽略 dirty 参数 | — | — |
| M2 | `my_pal_screen.h` 写明窗口/loop/PAL destroy 只能在 loop 线程调用 | — | — |
| M3 原生事件排空 | 阻塞等待一次后以 timeout 0 继续取事件直到 NONE，上限 256，quit/destroy 时提前停 | `screen_native_flood_drains_before_commands`：`prefix=ECECECECECEC`，`i != SCREEN_FLOOD_MOVES` | concurrency 4/4（`prefix=EEEEEEEEEEEE`） |
| M4 | stability 生产者在在途上限处 `time_sleep_us(100)` 代替 yield 自旋 | —（仅测试负载） | stability 3/3 |
| M5 指针坐标 | 与 Qt 一致无条件取 `SCREEN_PROPERTY_SOURCE_POSITION`；删除假头中自造的 `SCREEN_FLAG_{POSITION,SOURCE_POSITION,DISPLACEMENT}_VALID` 与 DISPLACEMENT 路径 | `screen_native_pointer_uses_source_position`：`g_native_events[0].u.pointer.x != 13`（读到了全局 POSITION） | runtime 15/15 |

I5 的正确性依赖两点：其一，`begin_frame` 的 dirty 必须覆盖本帧修改的全部像素（`my_window_paint` 传并集并按 dirty 裁剪；已写入 `my_pal_screen.h`）；其二，Screen 在 buffer 重新 dequeue 时保留其上次内容。Qt 的 `qqnxrasterwindow.cpp` 同样依赖第二点（只把上一 buffer 的脏区 blit 到当前 buffer）。

#### NOT RUN 新增项

- **真实字节序**：RGBX8888 在目标机内存中是否确为 B,G,R,X（大端目标会不同；测试只在小端断言原始字节）。
- **SYM/CAP**：真实 libscreen 对 Shift/Ctrl/死键/IME 填充 SYM、CAP、KEY_CAP_VALID 的方式。
- **滚轮符号**：原始 MOUSE_WHEEL 正值是否为向下，以及每格的数值。
- **manager subtype**：标准窗口管理器是否以 `SCREEN_EVENT_MANAGER` + `SUBTYPE == SCREEN_EVENT_CLOSE` 请求关闭，以及 SCREEN_EVENT_CLOSE 后是否必须释放本 context 自建窗口之外的对象。
- **句柄同一性**：事件 `SCREEN_PROPERTY_WINDOW` 对本 context 创建的窗口是否返回原句柄（I1 与输入过滤都依赖它，同 §12.z 首要核对项）。
- **send_event 唤醒**：`screen_send_event(ctx, ev, getpid())` 是否可靠唤醒同一进程阻塞中的 `screen_get_event`。
- **vsync 下的 buffer 占用**：post 后 front buffer 何时可再 dequeue，以及重新 dequeue 的 buffer 是否保留内容（I5 前提）。

#### 命令与结果

- focused：`ctest -R "mypal_screen|myui_screen_e2e|vgcanvas_backend|myui_window_manager|screen_simulated"`，build-p7-normal/asan/ubsan/tsan 各 **10/10**（ASan `detect_leaks=1`，UBSan/TSan `halt_on_error=1`），0 个 sanitizer 报告。
- C1：`cmake -S engine -B /tmp/p7-wayland -DENGINE_BUILD_TESTS=ON -DMYUI_PAL=wayland`，六个 `*_sim` 修复前 0/6、修复后 6/6。
- 全量 normal：`ctest -j12` **524/524**，4 个既有 SKIP，186.8 秒。
- `zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror` 编译 `my_lcd_mem.c`、`my_vgcanvas_soft.c`、`my_window.c` 通过（前两者已恢复为 master 内容）；`window_screen.c` 不在 Windows 编译。

证据等级仍为 **HOST SIM PASS / COMPILED**。

### 13.7 原生 CI 修正（2026-12-05）

验证分支 run `47428466574` 中，macOS Cocoa + MoltenVK lane 的六个 `*_sim` 套件里 runtime、failures、present、e2e、stability 均通过，确认 C1（宿主模拟固定使用 Screen PAL）在 cocoa lane 生效。唯一失败是 `test_mypal_screen_concurrency_sim` 的 16 ms 档：该 runner 上 16 ms 定时等待实际耗时约 76 ms（p50 约 60 ms 延迟），超过 25 ms p99 预算；同一 run 的 macOS native Metal lane 在 1 ms 档即测得 p50 约 26 ms。延迟预算衡量的是宿主条件变量定时等待精度，不是 PAL 逻辑，因此改为仅在 Linux 强制；其他宿主仍打印延迟并强制计数、顺序、提前触发与唤醒合并检查，5 秒 watchdog 仍兜底挂死。真实 QNX 上的定时精度仍 NOT RUN。

修正后的重新验证 run `47431464166`：**25 success、3 skipped、0 failure**。macOS native Metal、Cocoa + MoltenVK、Redis、Snowflake、iOS build-only，Windows MSVC、Clang、Clang ASan、MinGW、win32 native surface 与全部 Linux lane 均 success；三个 skipped 与主线一致。一次性验证分支 `qnx-p7-validation` 只额外携带一条 workflow 触发提交，不进入主线。

## 14. 2026-12-05 追加：P8 引擎侧 Vulkan CPU readback→Screen post 与 present 恢复

### 14.1 范围与定位

设计规格 §P8 的引擎 RHI 部分。参考 `origin/feat/qnx-compat` 的 `rhi_vk_screen_post.{h,c}`、`rhi_vk.c` 中的 post 接线、`test_rhi_vk_screen_post.c`、`test_rhi_vk_present_recovery.c` 与 `678797648ae3` 选择性重实现，没有 merge 或 cherry-pick。提交：`78424755`（present 严重度纯逻辑）、`a07c93a1`（窗口 usage 开关）、`ddbaf8d7`（post 模块）、`ba440c4e`（`rhi_vk.c` 接线）。myui Vulkan canvas→Screen 挂载不在本项范围，仍为 PLANNED。

该路径是**兼容与正确性路径**：每帧把 GPU 图像拷到主机内存再写进 Screen buffer，不代表硬件呈现性能；历史分支的 CPU readback 帧率数据不在此引用。

### 14.2 开关与行为

- `BREAK_VK_SCREEN_POST=1` 只在 `BREAK_VK_HEADLESS_SURFACE=1` 同时设置时生效（判断函数 `platform_vk_screen_post_requested`，`platform_vk_surface.h`），其他值或单独设置都不生效；两者都只应在启动前设置。生效时 `window_screen.c` 的 `ENGINE_VULKAN` 窗口声明 `SCREEN_USAGE_NATIVE`（替代 `SCREEN_USAGE_VULKAN`），`vk_init` 初始化 post 状态；只设 post 开关时窗口仍为 `SCREEN_USAGE_VULKAN`。其他平台不读取这两个变量，Vulkan 仍是其余平台的默认后端，OpenGL 回退未改。
- **post 模块**（`engine/src/rhi/rhi_vk_screen_post.c`，仅 QNX+Screen 编译）：首帧 present 时才设置 `SCREEN_PROPERTY_BUFFER_SIZE` 并 `screen_create_window_buffers(2)`；尺寸变化时先销毁再按新尺寸重建，丢弃为旧尺寸保存的 damage 并整帧 post。顺序为：归还遗留 buffer → 准备 buffer 与 staging → readback → `screen_dequeue_window_render_buffer(SCREEN_DONT_BLOCK)` → 检查 pointer/stride/BUFFER_SIZE 与 drawable 一致 → 逐行拷贝 → `screen_post_window`。readback 在 dequeue 之前，因此 readback 超时或失败时不占用 Screen buffer。
- **首帧校验**：到第一次完整成功为止，post 用 `SCREEN_EXPLICIT_ENQUEUE | SCREEN_DONT_BLOCK`，随后用 RGBA8888 pixmap `screen_read_window` 读回窗口内容，与 readback 逐字节比较，再 `screen_enqueue_render_buffer` 归还；比较不一致返回 ERROR，下一帧重新校验。之后的帧只用 `SCREEN_DONT_BLOCK`。评审修复后：pixmap 或 `screen_read_window` 失败（QNX 虚拟显示上 `screen_read_window` 返回 ENOENT，见 `origin/feat/qnx-compat:docs/qnx_compat.md:165`）只记为“校验跳过”并警告一次，本帧照常成功；只有真实字节不一致返回 ERROR；校验最多尝试 `RHI_VK_SCREEN_POST_MAX_VERIFY_ATTEMPTS`（3）次，之后不再显式 enqueue/读回。
- **buffer 忙**：`SCREEN_DONT_BLOCK` dequeue 以 `EWOULDBLOCK`/`EAGAIN` 失败（两个 buffer 都还被 Screen 持有）时跳过本帧 post、不报 ERROR（与 `my_pal_screen.c` 的 PENDING 一致），damage 保存并与下一帧合并，计入 `skipped_count`。
- **日志**：post 失败日志只在失败阶段变化时打印一次（成功后复位）；errno 只针对失败的 Screen 调用打印，readback/OOM 失败不再打印陈旧 errno；`rhi_present` 只在 post 结果变化时打印。
- **damage**：`dev->frame_damage`（左上原点）裁剪到 drawable 后作为 dirty rects 传给 `screen_post_window`；无 damage 时 count 为 0（整帧）。任何失败都保存本帧合并后的 damage，下一次成功 post 时与新 damage 合并（超过 16 个矩形或保存的是整帧时退化为整帧）。
- **buffer 归还**：post 失败、尺寸检查失败或显式 enqueue 帧都会立即尝试归还；`screen_enqueue_render_buffer` 失败时记为 `outstanding_buffer`，下一帧在任何 dequeue 或重建 buffer 之前先归还，仍失败则本帧直接报 ERROR 且不 dequeue。shutdown 归还遗留 buffer 并销毁窗口 buffer。
- **readback 与等待**（`rhi_vk.c` 的 `vk_screen_readback`）：使用持久的 host-visible buffer、命令缓冲和 fence。拷贝在帧提交之后提交，在 TRANSFER 阶段等待该 image 的 render semaphore，完成后 signal 该 image 的 readback-done semaphore（`readback_semaphores[image_index]`，每个 swapchain image 一个，随交换链创建，重建时与 `render_semaphores` 一样经 `VK_RETIRE_PRESENT` 延迟销毁，readback 资源重建时不触碰它），`vkQueuePresentKHR` 改为等待它；等待哪一个由纯函数 `rhi_vk_present_wait_source` / `rhi_vk_present_wait_index` 决定（本帧 readback 未提交，如跳过、在提交前失败，则仍等 render semaphore）。布局屏障为 `TRANSFER → TRANSFER`、`srcAccessMask = 0`，与信号量等待阶段衔接；拷贝后加 `TRANSFER_WRITE → HOST_READ` buffer 屏障，再等 fence 并读映射内存。CPU 只等这个 fence，上限 `VK_SCREEN_READBACK_TIMEOUT_NS` = 1 秒；超时时这一帧不 post（返回 ERROR，damage 保留），fence 仍在途时资源保留，下一帧先 `vkGetFenceStatus` 检查，未完成则直接跳过。DEVICE_LOST 由 `vk_note_result` 锁存并返回 DEVICE_LOST。没有使用 `UINT64_MAX`、`vkDeviceWaitIdle` 或 `vkQueueWaitIdle`，也不经 `rhi_screenshot`（它会 `vkDeviceWaitIdle`）。swapchain 格式只接受 8 位四通道 BGRA（UNORM/SRGB）直接复制、RGBA（UNORM/SRGB）交换 R/B（`rhi_vk_screen_pixel_layout` / `rhi_vk_screen_convert_pixels`），其他格式本帧 readback 失败，使 Screen buffer 中为小端 `SCREEN_FORMAT_RGBA8888` 的 B,G,R,A 字节序（与 P7 记录的 Qt `0xAARRGGBB` 打包解读一致，**目标机未核对**）。
- **present 恢复**（`rhi_vk_present_recovery.h`）：Screen post 失败后仍调用 `vkQueuePresentKHR`；唯一例外是本帧 readback 锁存了 DEVICE_LOST（`vk->device_lost` 已置位），此时不调用 `vkQueuePresentKHR`，直接按 DEVICE_LOST 处理。两种情况都会推进 `current_frame` 并清理 damage 与 frame owner。结果按严重度合并：DEVICE_LOST > 交换链重建失败等其他错误 > ERROR > OUT_OF_DATE > OK，所以 post ERROR 与 present OUT_OF_DATE 同时出现时返回 ERROR，且照常重建交换链；DEVICE_LOST 不会被 post 错误覆盖。非 QNX 平台 `screen_post_result` 恒为 OK，按代码分析合并结果与原实现逐项相同（SUBOPTIMAL 仍报 OUT_OF_DATE 并重建）。既有缺口（本项未修）：`vkQueuePresentKHR` 返回的 DEVICE_LOST 不经 `vk_note_result` 锁存，原实现同样如此。
- 未改动：`rhi_frame_begin` 的 `vk_wait_fence`（10 秒 ×2 有界）、acquire 的 `UINT64_MAX` 与 `device_destroy` 中的 `UINT64_MAX` 等既有等待保持原样；本项新增的等待都有上限。
- **后续修正（2026-12-26，`d973b429`）**：上一项记录的 present 未锁存缺口现已修复，`vkQueuePresentKHR` 返回 DEVICE_LOST 会立即锁存。丢失后的 device/frame 等待直接短路，销毁跳过 fence wait 与 command-buffer reset；健康设备的等待和 reset 保持上述原行为。`test_rhi_vk_device_lost` 在真实 Windows Vulkan 上先红后绿，原生 QNX readback 仍按本节既有边界列为未运行。

### 14.3 RED/GREEN

| 任务 | RED（实现前实际输出） | GREEN |
|------|------|------|
| 1 present 严重度纯逻辑 | `test_rhi_vk_present_recovery_logic` 编译失败：`rhi/rhi_vk_present_recovery.h：没有那个文件或目录` | 8/8 |
| 2 窗口 usage 开关 | `test_platform_screen_simulated_vk`：`(g_last_usage & SCREEN_USAGE_NATIVE) != 0 is false`（后一例因遗留句柄连带失败） | 两个变体各 24/24 |
| 3 post 模块 | 对空实现 22/23 失败，如 `rhi_vk_screen_post_init(post, &g_win, &g_ctx, &g_ops) is false`、`rhi_vk_screen_post_present(...) != RHI_RESULT_INVALID_ARGUMENT` | `test_rhi_vk_screen_post` 23/23 |
| 4 `rhi_vk.c` 接线 | `test_rhi_vk_screen_post_contract`：`rhi_vk.c missing Screen post wiring: #include <rhi/rhi_vk_present_recovery.h>` | 合同通过；`test_rhi_vk_qnx_screen_compile`（QNX+Screen 宏下对假 SDK 编译 `rhi_vk.c` 与 post 模块）通过 |

`test_rhi_vk_screen_post` 覆盖：init 参数拒绝；buffer 延迟创建与 shutdown 销毁；首帧显式 enqueue 校验与像素不一致；dirty rect 裁剪；失败保存 damage 并在下次成功时合并、整帧 damage 优先、超过 16 个矩形退化为整帧；显式 enqueue 失败后下一帧先归还再 dequeue；post 与 enqueue 同时失败；buffer 一直无法归还时不 dequeue；dequeue 失败不 enqueue；resize 重建 buffer、整帧 post、丢弃旧尺寸 damage、先归还遗留 buffer；buffer 创建失败下一帧重试；原生尺寸不符；staging OOM 与重分配；readback 超时、DEVICE_LOST、一般失败；非法尺寸与 damage 参数。测试用事件序列（如 `CRDPVE`）断言调用顺序。

### 14.4 命令与结果

- 配置：`cmake -S engine -B build-p8-normal -DENGINE_BUILD_TESTS=ON`（宿主 Vulkan + shaderc，auto 解析为 vulkan）；`build-p8-asan` / `build-p8-ubsan` 加 `-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DENGINE_USE_ASAN=ON` / `-DENGINE_USE_UBSAN=ON`，只构建 focused 目标。
- focused：`ctest -R "screen|qnx|vk_surface|rhi_vk|wsi|present_recovery" -j12`。normal **39/39**；ASan、UBSan 各 **38/39**，无 sanitizer 报告，唯一未运行的是 `test_rhi_vk_alloc_fault`：clang 23 对未改动的第三方 `engine/external/glad.c` 报 `-Wunused-but-set-global`，`glad` 无法构建（origin/master 同样失败）。
- 真实 Linux Vulkan（lavapipe/宿主 ICD）：`ctest -L graphics` **12/12**，含 `test_vulkan`、`test_world_presentation_vk`、`rhi_swapchain_bench`，说明成功路径未回归；这些用例不触发 OUT_OF_DATE、SUBOPTIMAL 或交换链重建失败，非 QNX 平台在这些路径上与原实现等价的结论来自代码分析（`rhi_vk_present_classify` 与合并函数逐分支对照原 if 链，并有纯逻辑测试），不是运行证据。
- 全量 normal：见 `docs/Implementation_Status.md` 的 P8 条目。
- `zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Wpedantic -Werror -DENGINE_PLATFORM_WINDOWS=1 -DENGINE_VULKAN=1` 编译 `rhi_vk.c`、`platform_vk_surface.c`、`rhi_vk_screen_post.c` 通过（`rhi_vk.c` 用宿主 Vulkan/shaderc 头）。

### 14.5 NOT RUN

- QNX SDP / qcc 交叉编译，以及真实 `<screen/screen.h>` 中 `SCREEN_USAGE_NATIVE`、`SCREEN_EXPLICIT_ENQUEUE`、`SCREEN_DONT_BLOCK`、`SCREEN_PROPERTY_BUFFER_SIZE` / `POINTER` / `STRIDE` / `RENDER_BUFFERS` 的取值（假头数值为任意值）；
- **Vulkan readback 侧只编译、从未运行**：`vk_screen_readback`、`vk_screen_readback_prepare`、每 image readback semaphore 的创建/退役、屏障和 1 秒 fence 等待只由 `test_rhi_vk_qnx_screen_compile`（对假 SDK 编译）与 `test_rhi_vk_screen_post_contract`（源码文本合同）覆盖；纯函数部分（格式转换、等待信号量选择）有宿主单测。目标机 QNX Vulkan ICD 上的 `VK_EXT_headless_surface` 交换链与 Khronos validation 均未运行；
- 真实 screen 服务下 `SCREEN_USAGE_NATIVE` 窗口的 buffer 分配、`screen_post_window` 的 dirty rect 与 `SCREEN_EXPLICIT_ENQUEUE` 语义、`screen_read_window` 首帧像素比较、`screen_enqueue_render_buffer` 失败后的恢复、显示器上的实际字节序与颜色；
- 历史分支 `test_rhi_vk_present_recovery.c` 那类经 `--wrap` 驱动真实设备的端到端用例未移植：它需要 QNX 目标机上的 Vulkan 设备与 Screen；宿主改由纯逻辑测试、合同测试与 Linux 图形回归分担；
- myui Vulkan canvas→Screen 挂载（P8 的 myui 部分）。

证据等级仅为 **HOST SIM PASS / COMPILED**。

### 14.6 独立评审修复（2026-12-05）

评审确认非 QNX present 行为不变。修复在 `qnx-p8-vk-screen-post`（与 origin/master 的 merge `557975bb` 之后）分三组提交：`ff5b59a0`（semaphore/屏障/格式/纯函数）、`409021f1`（RESOURCE_LOCK）、`823dd034`（post 模块容错与日志）。

| 项 | RED（修复前实际输出） | GREEN |
|------|------|------|
| I1 单个 readback `done` 信号量被下一帧重复 signal、resize 时立即销毁 | 合同：`rhi_vk.c missing Screen post wiring: rhi_vk_screen_pixel_layout(`（扩展后的合同先在新纯函数处失败，随后的检查项为 `VK_RETIRE_PRESENT(vk, VK_OBJECT_TYPE_SEMAPHORE, vk->readback_semaphores[i])`、`vk->readback_semaphores[vk->image_index]`、release/prepare 内禁止 `vkCreateSemaphore`/`vkDestroySemaphore`） | 每 image 一个 readback-done semaphore，随交换链创建/`VK_RETIRE_PRESENT` 退役；合同通过 |
| I2 拷贝结果对 host 不可见 | 合同：`Screen readback barrier missing: VK_ACCESS_HOST_READ_BIT`；`rhi_screenshot readback barrier missing: VK_ACCESS_HOST_READ_BIT` | Screen readback 与共享的 `rhi_screenshot` 都加 `TRANSFER_WRITE → HOST_READ` buffer 屏障；合同通过，宿主真实 Vulkan `ctest -L graphics` 12/12 |
| I3 布局屏障源阶段未衔接信号量等待阶段 | 合同：`layout barrier must chain with the TRANSFER semaphore wait stage`（原为 `COLOR_ATTACHMENT_OUTPUT`/`COLOR_ATTACHMENT_WRITE`） | `TRANSFER → TRANSFER`，`srcAccessMask = 0` |
| I4 `screen_read_window` ENOENT 使每帧 ERROR | `read_window_failure_skips_verification_without_error`、`read_window_always_failing_stops_after_capped_attempts`、`pixel_mismatch_is_retried_only_up_to_the_cap`：`rhi_vk_screen_post_present(...) != RHI_RESULT_OK` | 读回失败只跳过校验并警告一次，字节不一致才 ERROR，最多 3 次；`test_rhi_vk_screen_post` 29/29 |
| I5 Vulkan readback 侧无测试 | `test_rhi_vk_present_recovery_logic` 编译失败：`隐式声明函数‘rhi_vk_screen_pixel_layout’`、`‘RHI_VK_SCREEN_PIXELS_BGRA’未声明` | 纯函数格式转换与等待信号量选择 13/13；文档注明 readback 只编译未运行 |
| M 非 RGBA/BGRA 格式 | 同 I5（`screen_layout_accepts_only_8bit_rgba_bgra`） | 只接受 44/50/37/43，其余拒绝 |
| M dequeue EAGAIN | `dequeue_would_block_skips_post_and_keeps_damage`、`..._merges_saved_damage_into_next_post`：`!= RHI_RESULT_OK` | 跳过 post、不报 ERROR，damage 合并到下一帧 |
| M 每帧错误日志与陈旧 errno | `repeated_identical_failures_log_once`：`post.logged_failures != 1u` | 失败阶段变化时才打印；errno 只用于失败的 Screen 调用；`rhi_present` 只在结果变化时打印（合同钉住） |
| M 嵌套 `cmake --build` 并发 | 无运行时 RED（竞态不可稳定复现），`ctest --show-only=json-v1` 修复前两项无 `RESOURCE_LOCK` | 两项共享 `RESOURCE_LOCK engine_nested_build_tree` |
| M 文档措辞 | — | §14.2 写明 readback 锁存 DEVICE_LOST 时不调用 `vkQueuePresentKHR`；§14.4 写明 graphics 12/12 不覆盖 OUT_OF_DATE/重建失败，等价性来自代码分析；present DEVICE_LOST 未经 `vk_note_result` 锁存记为既有缺口 |

### 14.7 原生 CI（2026-12-05）

评审修复后的分支经一次性验证分支 `qnx-p8-validation`（只额外一条 workflow 触发提交，不进入主线）运行 CI run `47459422337`：**25 success、3 skipped、0 failure**。Windows MSVC、Clang、Clang ASan、MinGW、win32 native surface，macOS native Metal、Cocoa + MoltenVK、Redis、Snowflake、iOS build-only，以及 Linux 全部 lane（含 Wayland + Vulkan GCC / lavapipe Clang 的真实 Vulkan present、ASan+UBSan、TSan、ARM64 QEMU）均 success；三个 skipped 与主线一致。共享 `rhi_screenshot` 新增的 host 可见性屏障因此在 Linux 真实 Vulkan 与 MoltenVK lane 上编译运行通过。QNX Vulkan 回读路径仍只有编译与源码契约证据，NOT RUN。

## 15. 2026-12-05 追加：P9a myui Screen PAL 软件 cursor

P9 的 cursor 一项（设计规格 `docs/superpowers/specs/2026-12-04-branch-completion-design.md` §P9）在 master 上选择性重实现 `origin/feat/qnx-compat` 的 `my_pal_screen_cursor.{h,c}` 与 `my_pal_screen.c` 中的软件 cursor 部分，未合并或 cherry-pick 历史分支。P9 其余项（GLES/ANGLE、IPC、shaderc 与工具链）仍为 PLANNED。

代码提交：`fcd7b8ee`（纯 cursor 模块）、`43c873ca`（PAL 集成）；评审修复见 §15.5。

### 15.1 范围

- **纯模块** `engine/src/myui/mypal/screen/my_pal_screen_cursor.{h,c}`：`MY_CURSOR_ARROW`/`TEXT`/`HAND` 三个 16x16 字形（黑色描边、白色填充，热点分别为 (0,0)、(7,7)、(5,0)）；`my_screen_cursor_rect` 返回裁剪到窗口内的覆盖矩形，负坐标、边缘与 `INT32_MIN/MAX` 用 64 位运算不溢出；`my_screen_cursor_composite` 只接受 `MY_PIXEL_FORMAT_BGRA8888`（其他格式 `MY_RET_NOT_SUPPORTED`），只写覆盖矩形，alpha 字节为 0xFF；未知形状 `MY_RET_INVALID_PARAMS` 且保持原形状。历史实现的合成假定 RGBA，黑白像素与字节序无关，但 alpha 位置按 BGRA 第 4 字节固定。
- **PAL 集成**：`my_pal_screen_software_cursor_set_enabled(win, enabled)` 显式开启，默认关闭。cursor 只合成到即将 post 的 Screen buffer，CPU shadow 永远不含 cursor 像素。每次 post 的 damage 为应用 damage ∪ 上次显示的 cursor 矩形 ∪ 当前 cursor 矩形；post 成功后把当前 cursor 矩形并入该 buffer slot 的 stale，下次 acquire 时由 master 的按缺失 damage 恢复逻辑从干净 shadow 修复，所以移动、换形或关闭都不留残影。指针事件更新位置，`set_cursor` 换形，开/关，三者只把窗口标为 cursor 待显示（§15.5 I2 之前是立即 post）；run loop 每轮在等待原生事件前统一 post 一次，两次只含 cursor 的 post 间隔至少 16 ms，应用帧也会显示 cursor 并清除该标记。没有空闲 buffer（`EWOULDBLOCK`）或 post 失败时标记保留，loop 等待原生事件的超时缩短到下次可重试时刻（§15.5 I1）。post 失败时从 shadow 擦掉仍持有 buffer 中的 cursor，并保留应用 damage 供下次合并；`posted_cursor` 不变，下次 post 仍包含旧矩形。resize 释放旧 buffer 时只重置“已显示 cursor”状态（posted 矩形与是否已有应用帧），enabled、形状与位置保留；新尺寸首帧之前不做 cursor-only post。post 只传一个包围盒：假服务支持多矩形，但按 buffer 的 stale 记账本身也只保存一个包围盒，拆成三个矩形只省少量显示拷贝，未做。
- **set_cursor 语义**：P7 中该槽位为 NULL（返回 `MY_RET_NOT_SUPPORTED`）。现在槽位非 NULL，但软件 cursor 关闭时只记录合法形状并仍返回 `MY_RET_NOT_SUPPORTED`，与 P7 对调用方可见的结果一致；开启后返回 OK 或 `MY_RET_INVALID_PARAMS`。
- **原生 cursor 未做**：历史分支用 `screen_create_session_type(SCREEN_EVENT_POINTER)` + `SCREEN_PROPERTY_CURSOR` 设置原生形状。master 的假 Screen 服务不模拟 session/cursor API，无法诚实测试，因此不实现，列为 deferred。
- **测试访问器**：`my_pal_screen_test_cursor_state` 返回 enabled/has_position/shape/x/y、上次被接受 post 显示的 cursor 矩形，以及 `pending`（有尚未显示的 cursor 变化）。

### 15.2 RED/GREEN

| 项 | RED | GREEN |
|------|------|------|
| 纯模块（`fcd7b8ee`） | `test_screen_cursor` 编译失败：`mypal/screen/my_pal_screen_cursor.h：没有那个文件或目录` | 7/7（形状/热点、BGRA 字节、负坐标与边缘裁剪、极值坐标、非法形状、非法目标） |
| PAL 集成（`43c873ca`） | `test_mypal_screen_cursor_sim` 编译失败：`unknown type name 'my_pal_screen_cursor_state_t'`、`implicit declaration of function 'my_pal_screen_test_cursor_state'` | 6/6 |

PAL 套件 `engine/tests/test_mypal_screen_cursor.c` 的 6 个用例：默认关闭且 `set_cursor` 仍 NOT_SUPPORTED、移动无残影且 post rect = 旧 ∪ 新（含负坐标部分可见）、应用帧覆盖/不覆盖 cursor 时都从干净 shadow 修复、换形原地重画、post 失败后 damage 保留、resize 后按新边界裁剪。每次都把假服务的整幅显示图像逐像素对比期望（干净内容 + 独立测试过的合成结果）。

实现首轮 GREEN 前的一次失败：测试复用了已 quit 的 loop（quit 标志不复位，第二次 `run` 立即返回、指针事件未处理），改为每次投递新建 loop 后 6/6。

另对 `my_pal_screen.c` 注入 7 个变异，全部被 cursor 套件捕获（源文件随后恢复，`cmp` 一致，未提交）：先合成后写 shadow（cursor 烤进 shadow）4 例失败；damage 不含旧 cursor 矩形 5 例；不把 cursor 记入 slot stale 4 例；post 失败不擦除 1 例；post 失败丢弃应用 damage 1 例；指针移动不刷新 4 例；resize 不清空 cursor 状态 1 例。

### 15.3 命令与结果

```bash
cmake -S engine -B build-p9 -DCMAKE_BUILD_TYPE=Debug
for s in ASAN UBSAN TSAN; do CC=clang CXX=clang++ cmake -S engine -B build-p9-${s,,} \
  -DCMAKE_BUILD_TYPE=Debug -DENGINE_USE_$s=ON; done
CC=clang cmake -S engine -B /tmp/p9-wayland -DCMAKE_BUILD_TYPE=Debug -DMYUI_PAL=wayland
t=$(ctest -N -R "mypal_screen|myui_screen_e2e|screen_cursor" | awk '/Test +#/{print $3}')
cmake --build . --target $t && ctest -R "mypal_screen|myui_screen_e2e|screen_cursor"
```

- focused（`test_screen_cursor` + 七个 `*_sim`）：normal、Clang ASan、Clang UBSan、Clang TSan、`-DMYUI_PAL=wayland` 宿主树各 **8/8**，无 sanitizer 报告；已确认 cursor 目标的 `flags.make` 分别含 `-fsanitize=address`/`undefined`/`thread`。
- 全量 normal：`ctest -j12` **526/526**，4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），182.6 秒，含 `test_repo_naming_contract`。
- 注册：`test_screen_cursor` 在所有非 Windows 宿主注册；`test_mypal_screen_cursor_sim` 随 `MYUI_SCREEN_PAL_TESTS` 列表注册，条件与 P7 的 sim 相同（非 QNX、非 Windows、GCC/Clang，与 `MYUI_PAL` 无关）。它依赖假服务 hook，不在 `MYUI_SCREEN_PAL_REAL_TESTS` 中，并在 `MYUI_SCREEN_PAL_REAL_SERVICE` 下 `#error`。`MYUI_PAL=screen` 时 `my_pal_screen_cursor.c` 一并编入 `myui_core`。

### 15.4 NOT RUN / deferred

- **原生 Screen cursor / pointer session**（deferred）：`screen_create_session_type`、`SCREEN_PROPERTY_CURSOR`、`SCREEN_CURSOR_SHAPE_*` 均未实现；假服务不模拟这些 API。
- 真实 Screen 上软件 cursor 的显示：cursor-only post 的频率与 vsync 下 buffer 占用（指针洪泛时多半落到下一帧）、重新 dequeue 的 buffer 是否保留内容（与 §13.6 I5 同一前提）、`SOURCE_POSITION` 与显示坐标是否一致。
- QNX SDP/qcc 交叉编译 `my_pal_screen_cursor.c` 与真实服务下的 runtime/E2E；QNX 上的 sanitizer。
- 系统 cursor 与软件 cursor 同时可见的问题：开启软件 cursor 不会隐藏系统指针（没有原生 API）。
- HiDPI：scale 固定 1.0，字形不缩放。

证据等级：**HOST SIM PASS / COMPILED**。

### 15.5 独立评审修复（2026-12-05）

评审前控制器已把 origin/master 合入本分支（`0d61815f`）。提交：`62ce3dd2`（C1）、`1f5494ec`（I1）、`45e78ae6`（I2）、`a2d29311`（I3）、`f9acaebe`（Minor 注释）、`f84f66fe`（I2 节流计时修正）。

| 项 | 修复 | RED（实现前实际输出） | GREEN |
|------|------|------|------|
| C1 myui 子项目漏编 cursor | `engine/src/myui/mypal/CMakeLists.txt` 的 `MYUI_PAL=screen` 源列表加入 `screen/my_pal_screen_cursor.c`；`test_myr_dependency_config.cmake` 截取该分支的 `set(MYUI_PAL_SOURCES …)`，要求同时含 `my_pal_screen.c` 与 `my_pal_screen_cursor.c` | `mypal Screen source list missing: screen/my_pal_screen_cursor.c`（第一版正则停在 `find_path(...)` 的右括号，报 `source list not found`，属错误原因，已改写后再取 RED） | 契约通过；`cmake -S engine/src/myui -DCMAKE_SYSTEM_NAME=QNX -DMYUI_PAL=screen`（`/tmp` 下用假 `screen.h`/`sys/keycodes.h` 与空 `libscreen.a` 占位）生成的 `mypal/CMakeFiles/mypal.dir/build.make` 含该源，`libmypal.a` 中 `my_pal_screen.c.o` 的 `U my_screen_cursor_rect/composite` 由 `my_pal_screen_cursor.c.o` 的 `T` 提供 |
| I1 忙 buffer 时丢最后一次移动 | 每窗口 `cursor_dirty`，任何成功 post 清除；loop 每轮重试，待重试时 `screen_get_event` 超时取下次可重试时刻（最多 16 ms）而非无限 | `cursor_lands_after_busy_buffer_without_app_frames`：dequeue 注入一次 `EWOULDBLOCK` 后 5 次空闲 loop，`rect_equal(state.posted, arrow_at(60, 40)) is false` | 12/12；I3 后该用例改为单次 200 ms loop 内必须在 150 ms 内落地 |
| I2 cursor-only post 未合并 | 指针、`set_cursor`、开关只置脏；loop 每轮（原生批次之后、下次等待之前）每窗口最多 post 一次，cursor-only post 间隔 ≥16 ms（`time_microseconds`，post 被接受后计时）；应用帧清除标记；hover 中移动+换形合为一次 | 对 `1f5494ec` 的 PAL 运行新用例 5/11 失败：200 次排队移动 `g_post_count != posts + 1`；两次 post 间隔 `1091 us`，`>= 16000u is false`；`set_cursor` 后立即 post（`g_post_count != posts`）；hover `g_post_count != posts + 1`；关闭后应用帧的 rect 不含旧 cursor | 11/11 |
| I2 计时修正 | 间隔起点改为 post 被接受之后的时刻（之前用本轮开始前读取的时间，早于 dequeue/合成/post） | TSan 树在全量构建并发负载下 `cursor posts 15997 us apart`，`>= 16000u is false` | TSan 树 15 次连跑与负载下 focused 8/8 |
| I3 测试缺口 | 新增 `cursor_post_carries_damage_of_a_failed_app_post`：应用 post 失败后指针移动，post rect 含应用 damage，显示逐像素一致 | 删除 `if (x->has_unposted) pending = x->unposted;` 后原套件全过（评审复现）；加入用例后该变异：`posted_rect_is( UNION_OF(app, arrow_at(20, 20), arrow_at(60, 40))) is false` | 12/12 |
| Minor | `my_pal.h` 注明非 NULL 槽位在 Screen 软件 cursor 关闭时也返回 NOT_SUPPORTED；slot 注释注明 stale 含本 buffer 自己 post 的 cursor；post 注释说明只传一个包围盒的原因；文档改正 resize 只重置已显示状态 | — | — |

变异门（12 个用例，每个变异后恢复，`cmp` 一致，未提交），全部被捕获：cursor 烤进 shadow 10 例失败；damage 不含旧 cursor 10 例；不记 slot stale 4 例；post 失败不擦除 1 例；post 失败丢应用 damage 2 例；指针不置脏 8 例；resize 不重置 1 例；cursor-only post 丢弃未显示应用 damage 1 例（I3 用例）；去掉 16 ms 节流 1 例（间隔用例）；loop 不 flush 12 例；loop 不缩短等待 1 例（busy buffer 用例 150 ms 上限）；成功 post 不清标记 1 例（应用帧清除用例）。

实现中的一次测试修改：I1 前的 `cursor_damage_survives_failed_post` 依赖“失败的 cursor-only post 之后不再重试”，I1 后 loop 会立即重试，改为两次移动一次 loop 投递后断言最终 post；之后 I2 把开/关与换形改为由 loop 显示，相关用例在断言前加 `settle_cursor()`（循环运行 loop 直到 `pending` 为 false，至多 20 次）。

命令与结果见下：

- focused（`test_screen_cursor` + 七个 `*_sim`，共 8 项）：normal、Clang ASan、Clang UBSan、Clang TSan、`/tmp/p9-wayland`（`-DMYUI_PAL=wayland`）各 **8/8**，0 个 sanitizer 报告（sanitizer 与 wayland 树在全量 ctest 并发负载下运行）。
- `test_myr_dependency_config`、`test_repo_naming_contract` 通过。
- 全量 normal（含 `f84f66fe`）：`ctest -j12` **526/526**，4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），195.2 秒。

NOT RUN 不变（§15.4）；另：myui 子项目 QNX 配置只用宿主编译器与占位 SDK 检查生成的源列表与符号解析，不是 qcc 交叉编译。


### 15.6 原生 CI（2026-12-05）

评审修复并合入最新 master 后的分支，经一次性验证分支 `qnx-p9a-validation`（只额外一条 workflow 触发提交，不进入主线）运行 CI run `47463355319`：**25 success、3 skipped、0 failure**。Windows MSVC、Clang、Clang ASan、MinGW、win32 native surface，macOS native Metal、Cocoa + MoltenVK、Redis、Snowflake、iOS build-only，以及 Linux 全部 lane 均 success；三个 skipped 与主线一致。macOS 两条 lane 运行了 `test_screen_cursor` 与 Screen `*_sim` 套件。本地合入后 normal 全量 530/530（4 个既有 SKIP），ASan/UBSan/TSan focused 各 8/8。真实 QNX、原生 pointer session 光标仍 NOT RUN/deferred。

### 15.7 间隔用例的宿主调度修复（2026-12-05）

`cursor_posts_are_spaced_and_late_motion_still_lands` 在 Linux + GCC (TSan) lane 间歇失败（master run `47534029651`、验证 run `47535702896`，断言 `first != 1`）。原因在测试：发出指针事件后只跑一个 1 ms 定时的 loop，主机繁忙时 quit 定时器先到期，loop 还没读到事件就退出；第二次 post 也只给 60 ms。本机把 TSan 版本测试与 3 个忙循环绑定在同一 CPU（`taskset -c 0`）可 **30/30** 复现。

修复只改测试：新增 `wait_for_posts(count)`，反复运行 1 ms loop 直到 post 数达到目标（上限约 2 s），之后再跑一次 10 ms loop 断言没有多余 post；16 ms 最小间隔断言不变。PAL 未修改。同一绑核负载下 TSan 版本 **0/30** 失败，普通构建空闲 30 次 0 失败。
原生 CI：验证分支 `screen-cursor-timing-validation` 的 run `47538409143` 为 **25 success、3 skipped、0 failure**，含 Linux + GCC (TSan) lane；本机普通全套 536/536（4 个既有 SKIP）。单次 GREEN 不能证明 flake 消失，只说明修复后未复现；绑核复现是主要证据。

## 16. 2026-12-05 追加：P9b 应用级 Unix-socket clipboard/IME 测试服务

设计规格 §P9 的“应用级 Unix-socket clipboard/IME 测试服务”一项。参考 `origin/feat/qnx-compat` 的 `my_pal_screen_ipc.{h,c}` 与 `test_mypal_screen_ipc.c` 选择性重实现，没有 merge 或 cherry-pick。代码提交：`ef800952`。

### 16.1 范围与非目标

- **定位**：显式 opt-in 的应用内测试服务，用于同一主机、同一应用的多个进程之间交换剪贴板文本和 IME preedit/commit，供测试模拟“另一个进程的剪贴板/输入法”。
- **非目标**：**不是** OS 剪贴板或系统 IME 端点，不接入 QNX Screen 的剪贴板/输入法服务；**只用 AF_UNIX**，从不监听网络；**不承诺认证、加密或访问控制**。不得把它升级为公网或系统级服务。
- **威胁模型**：信任边界是“同一 uid”。调用者必须提供私有目录（§16.7 R3）；能以同一 uid 运行的进程都可以连接、读写剪贴板、冒充其他客户端发 IME 事件，也能占满 8 个槽位（每个连接最多空占约 1 秒，未发 HELLO 即断开）。不同 uid 由私有父目录挡住；Linux 的 `SO_PEERCRED` 与 Apple/BSD 的 `getpeereid` 再核对一次对端 uid。
- **与 PAL 的关系**：历史分支的 `my_pal_screen.c` 从未引用 IPC 模块（`git show origin/feat/qnx-compat:engine/src/myui/mypal/screen/my_pal_screen.c | grep -n ipc` 无输出），本切片也不接入 PAL。P7 的进程内剪贴板（`my_pal_screen_clipboard_is_process_local()` 为 true）与非原生 IME（`my_pal_screen_has_native_ime()` 为 false）保持不变。模块不进入 `mypal`/`myui_core` 源列表，`test_myr_dependency_config` 对两处都做了反向断言。
- **API**（`engine/src/myui/mypal/screen/my_pal_screen_ipc.h`）：`server_start/destroy`、`client_open/destroy/set_timeout`、`clipboard_set/get/clear`、`ime_set_subscribed/preedit/commit/next_event`。返回 `my_ret_t`；任何传输或协议错误返回 `MY_RET_FAIL` 并关闭该客户端。

### 16.2 协议与安全约束

- 帧头 16 字节：`MYIP` 魔数、版本 1（大端 u16）、kind、flags（必须为 0）、请求 id（非 0）、payload 长度。payload 上限 4096 字节文本 + 4 字节（cursor 或 status）。kind：请求 HELLO/SET/GET/CLEAR/SUBSCRIBE/PREEDIT/COMMIT，服务端发 RESPONSE 与 PREEDIT/COMMIT 事件。
- **双向校验**：服务端对每个请求检查魔数、版本、flags、长度上限、kind、id、按 kind 的精确长度（GET/CLEAR/HELLO 为 0，SUBSCRIBE 为 1 且值 0/1）、UTF-8（拒绝过长编码、代理区、>U+10FFFF、截断与 NUL）和 cursor 范围（preedit 为 [0, 码点数]，commit 必须为 0）；任何违规都直接断开该连接，不回错误帧。客户端对每个响应检查相同的帧头、请求 id 匹配、按请求 kind 的 status 集合与 body 长度、GET 文本 UTF-8；事件帧检查 kind、来源 id 非 0、cursor 与 UTF-8。客户端 open 时先做 HELLO 握手，握手失败 open 返回 FAIL。
- **socket 文件**：路径必须为绝对路径且 `strlen < sizeof(sun_path)`，父目录必须是本 uid 拥有、无 group/other 权限的真实目录（评审修复 R3）；`bind` 后 `chmod 0600` 并复核 inode、uid 与权限，然后才 `listen`。已存在的路径：非 socket（普通文件、目录、符号链接）或属于其他 uid 时 FAIL 且不改动；是本 uid 的 socket 时先 connect 探测，仍有人监听时 FAIL，只有 `ECONNREFUSED`（无人监听）时才在复核 inode 后 unlink 回收。destroy 只在路径仍是自己 bind 的那个 inode 时 unlink。
- **有界**：最多 8 个客户端（`MY_PAL_SCREEN_IPC_MAX_CLIENTS`），满员时新连接被关闭，客户端 open 在握手阶段失败；每连接输入缓冲 1 帧、输出缓冲 8 个最大帧，订阅者输出溢出即断开（不静默丢事件）；客户端事件队列 8 条，溢出断开；半帧停留超过 1 秒断开，空闲连接保持。
- **等待**：服务端单线程 `poll`（唤醒 pipe + 监听 + 全部连接，最长 1 秒或下一个半帧期限），不阻塞在单个客户端上。客户端每次调用用一个绝对 deadline（默认 2000 ms，`client_set_timeout` 可设 1..60000 ms，`ime_next_event` 的 timeout 上限 60000 ms），`EINTR` 后按剩余时间继续等待，不延长也不提前返回；connect 同样有 deadline。
- **SIGPIPE**：Linux/QNX 用 `MSG_NOSIGNAL`；Apple 平台即使头文件定义了 `MSG_NOSIGNAL` 也改用每个 socket 的 `SO_NOSIGPIPE`（zig 的 macOS 头文件定义了该宏，旧 Darwin 内核不认）；两者都没有时 `#error`。
- **FD_CLOEXEC**：有 `SOCK_CLOEXEC` 时 socket 创建即为 close-on-exec，Linux 上 accept 用 `accept4`、唤醒 pipe 用 `pipe2`；其他系统在创建后立即 `fcntl` 设 `FD_CLOEXEC`，这一窗口内另一线程并发 fork+exec 仍可能继承该描述符（头文件如实说明）。所有描述符都是 `O_NONBLOCK`。
- **线程**：server start/destroy 在同一线程调用，服务在自己的线程上运行，剪贴板状态只由该线程访问，所以 server 与调用者分配器之间没有并发。同一客户端的调用由内部 mutex 串行，可来自任意线程；destroy 必须在该客户端所有调用返回之后。deadline 从拿到 mutex 后开始计时：共享客户端上的调用可能先等另一线程的 `ime_next_event`（最长 60 s）。
- 与历史实现的主要差异：每客户端一个线程 + 50 ms 轮询改为单线程 poll；剪贴板改为固定 4097 字节缓冲，不在服务线程分配；增加 HELLO 握手、0600 权限、拒绝覆盖、inode 校验 unlink、半帧超时、订阅者溢出断开、可配置有界超时与 macOS `SO_NOSIGPIPE`；fork 用例改为 `posix_spawn` 子进程（同时检查子进程没有继承模块的描述符）。

### 16.3 构建与注册

- `test_mypal_screen_ipc` 在非 Windows 的 GCC/Clang/QCC 编译器上注册（`engine/CMakeLists.txt`，与 `MYUI_PAL` 无关；qcc 的 `CMAKE_C_COMPILER_ID` 为 `QCC`，评审修复前漏掉，真实 QNX 构建不会注册），直接编译 `my_pal_screen_ipc.c` 与 `my_mem.c`，链接 Threads；QNX 上 `ENGINE_HAVE_LIBSOCKET` 时再链接 `socket`。标签 `headless;platform_contract;myui_screen`，TIMEOUT 120，`SKIP_RETURN_CODE 77`。另注册 `test_mypal_screen_ipc_spawn`（同一可执行文件加 `--spawn`，只跑 spawn 子进程用例），TSan 构建下以 77 退出，ctest 显示 Skipped。Windows 构建不编译该模块。
- `test_myr_dependency_config`（`-DENGINE_CMAKE`）：`engine/CMakeLists.txt` 中 `my_pal_screen_ipc.c` 只能出现一次，且在 `add_executable(test_mypal_screen_ipc …)` 内；`engine/src/myui/` 下所有 `CMakeLists.txt`/`*.cmake` 都不得提到 `my_pal_screen_ipc`；注册守卫的 `if(` 行必须含 `QCC`（评审修复 R1、R2）。

### 16.4 RED/GREEN

| 项 | RED（实现前实际输出） | GREEN |
|------|------|------|
| 模块与 19 个用例 | 以只含头文件 include 的 `my_pal_screen_ipc.c` 构建：链接失败 `undefined reference to 'my_pal_screen_ipc_server_start'`、`'my_pal_screen_ipc_client_open'` 等 | `test_mypal_screen_ipc` 19/19 |
| 不进入 PAL 源列表 | 临时把 `screen/my_pal_screen_ipc.c` 加入 mypal 源列表：`mypal must not compile the Screen test IPC: my_pal_screen_ipc.c`；加入 engine `MYUI_CORE_SOURCES`：`myui_core must not compile the Screen test IPC` | 契约通过（临时改动已恢复） |

模块与测试同批编写，另做变异门：对 `my_pal_screen_ipc.c` 逐一注入 22 个变异，每个都被套件捕获，之后源文件与变异前 `cmp` 一致，变异均未提交。

| 要求 | 变异 | 捕获用例与失败 |
|------|------|------|
| 0600 | 去掉 `chmod` | 16 例失败，如 `server_start(NULL, longest, &server) != MY_RET_OK`（权限复核失败） |
| 不覆盖非 socket | 探测前先 `unlink` | `start_refuses_to_clobber…`：`server_start(NULL, path, &other) != MY_RET_FAIL` |
| 不抢占活 socket | 跳过 connect 探测 | 同上，第二个 server 启动成功 |
| 只 unlink 自己的 inode | 不比较 inode | `file_has(fixture.path, "replaced") is false` |
| shutdown unlink | 不 unlink | 3 例：`access(longest, F_OK) != -1` 等 |
| sun_path 上限 | `>=` 改 `>` | `server_start(NULL, too_long, &server) != MY_RET_INVALID_PARAMS` |
| 4096 上限 | 去掉服务端文本长度检查 | `raw_expect_closed(… MAX_TEXT_BYTES + 1u …) is false` |
| 版本 | 不检查版本 | 2 例：`raw_expect_closed(fixture.path, frame, TEST_HEADER_SIZE, false) is false` |
| 类型 | 未知 kind 不断开 | `raw_reject(fixture.path, bad_kinds[i], …) is false` |
| 长度 | GET 允许 body | `raw_reject(… TEST_REQ_CLIPBOARD_GET, 7u, "x", 1u) is false` |
| UTF-8 | 接受代理区 | 2 例：`clipboard_set(first, invalid[i]) != MY_RET_INVALID_PARAMS` 与线上拒绝 |
| 客户端校验响应 | 任意 status/body 都接受 | `client_rejects_malformed…`：`call_result != MY_RET_FAIL` |
| 客户端校验事件 | 不检查事件 cursor | 同上（坏 cursor 事件先于响应到达） |
| EINTR 不中断 | `EINTR` 返回错误 | 2 例：`result != MY_RET_PENDING`（1 ms 即返回） |
| EINTR 不延长 | 每次 `EINTR` 延长 5 ms | 2 例：`(10043 ms, 2000 signals)`、`(5005 ms, …)`，`elapsed … < 1000u is false` |
| SIGPIPE | send 不带 `MSG_NOSIGNAL` | 进程被 SIGPIPE 杀死（退出码 -13） |
| FD_CLOEXEC | 不设 `FD_CLOEXEC` | 2 例：子进程报继承描述符、`(flags & FD_CLOEXEC) != 0 is false` |
| 客户端上限 | 只用 7 个槽 | `client_open(…, &clients[i]) != MY_RET_OK` |
| 半帧超时 | 期限放大 1000 倍 | `wait_closed(fd, 4000) is false` |
| 订阅者溢出 | 溢出时静默丢弃 | `result != MY_RET_FAIL`（慢订阅者未被断开） |
| IME 不回送自己 | 广播包含发送者 | 2 例：`ime_next_event(first, &event, 0u) != MY_RET_PENDING` |
| 客户端串行 | 去掉客户端 mutex | `concurrent_clients_and_shared_client…`：`atomic_load(&failures) != 0` |

首轮变异门中 4 个变异无法编译（替换文本写错）、`client: event cursor unchecked` 未被捕获：fake server 的坏 cursor 事件替换了响应帧，客户端随后因收不到响应超时失败，与事件校验无关。修正测试使坏事件先于正常响应发送后，该变异被捕获；重写后的 4 个变异均被捕获。

### 16.5 命令与结果

```bash
cmake -S engine -B build-p9b -DCMAKE_BUILD_TYPE=Debug
for s in ASAN UBSAN TSAN; do cmake -S engine -B build-p9b-${s,,} -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DENGINE_USE_$s=ON; done
t=$(ctest -N -R "screen_ipc|mypal_screen|screen_cursor|myr_dependency" | awk '/Test +#/{print $3}')
cmake --build . --target $(echo "$t" | grep -v myr_dependency)
ctest -R "screen_ipc|mypal_screen|screen_cursor|myr_dependency"
```

- focused（`test_mypal_screen_ipc`、`test_screen_cursor`、七个 `*_sim`、`test_myr_dependency_config`，共 9 项）：normal、Clang ASan（`detect_leaks=1`）、Clang UBSan（`halt_on_error=1`）、Clang TSan（`halt_on_error=1`）各 **9/9**，0 个 sanitizer 报告；三个 sanitizer 树的 `flags.make` 分别含 `-fsanitize=address`/`undefined`/`thread`。（`test_myr_dependency_config` 是 cmake 脚本，没有构建目标，所以从 `--target` 列表中去掉。）
- TSan 重复：`test_mypal_screen_ipc` 整个套件（含并发、共享客户端、debug 分配器、两个 EINTR 用例）连跑 **20/20**，0 个 `WARNING: ThreadSanitizer`。
- **TSan 下的显式 SKIP**：`spawned_process_shares_clipboard_and_ime_without_inheriting_fds` 在 `__SANITIZE_THREAD__`/`__has_feature(thread_sanitizer)` 下打印 `SKIP under ThreadSanitizer …` 并计为通过；normal/ASan/UBSan 树实际运行。本机临时去掉该条件在 TSan 下连跑 5 次也通过，跳过是为了让 TSan 下不出现多线程进程 spawn 子进程的情况，不是已观察到的失败。评审修复后改为独立 ctest 项 `test_mypal_screen_ipc_spawn`，TSan 下报告真正的 Skipped（§16.7）。
- 全量 normal：`ctest -j12` **531/531**，4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），182.1 秒，含 `test_repo_naming_contract` 与 `test_myr_dependency_config`。
- 可移植性（只是编译证据）：`zig cc -std=c11 -Wall -Wextra -Werror -pedantic -c -o /dev/null` 对模块与测试，目标 `aarch64-macos`、`x86_64-macos`、`x86_64-linux-musl`、`aarch64-linux-gnu` 全部通过；`aarch64-macos` 预处理确认 `IPC_SEND_FLAGS` 展开为 `0`（走 `SO_NOSIGPIPE`）。zig 0.16 的 `-fsyntax-only` 对任何输入都报 `FileNotFound`（工具问题），所以改为编译到 `/dev/null`。

### 16.6 NOT RUN / deferred

- 真实 QNX：qcc 交叉编译与目标机运行均 NOT RUN；QNX 上 `MSG_NOSIGNAL`、`SOCK_CLOEXEC`、`sun_len`、socket 文件权限是否在 connect 时生效、libsocket 链接均未核对。
- macOS 只有 zig 编译证据，原生运行 NOT RUN（预计由 CI macOS lane 覆盖）；`SO_NOSIGPIPE` 的运行时行为未在 Apple 上验证。
- PAL 集成 deferred：Screen PAL 不使用本服务；若以后要让 PAL 剪贴板/IME 走 IPC，需要另行设计 opt-in 开关并在 host-sim 中覆盖。
- 认证、加密、跨 uid 访问控制、系统 IME 均为明确的非目标，不是待办。

证据等级：**HOST SIM**（Linux 宿主实际运行真实 AF_UNIX socket，无假 SDK）+ **COMPILED**（macOS、musl、arm64 Linux），与 §0 一致。

### 16.7 独立评审修复（2026-12-05）

评审结论：无 Critical；线上解析、UTF-8（穷举 4.31e9 个序列 0 不一致）、边界与描述符清理确认正确。修复前先合入 origin/master（`a33c65c8`，P10 重写了 §0）。提交：`0dad5f36`（R1）、`0c57e805`（R2）、`84a7edb9`（R3）、`37a35c80`（R4）、`a33f35b9` + `6b88ebdb` + `ab367859`（Minor）。

| 项 | 修复 | RED（修复前实际输出） | GREEN |
|------|------|------|------|
| R1 qcc 不注册 | 守卫改为 `MATCHES "GNU\|Clang\|QCC"`（`engine/toolchain-qnx.cmake` 下 qcc 的 ID 为 `QCC`，原 libsocket 分支是死代码）；契约要求守卫 `if(` 行含 `QCC` | `test_mypal_screen_ipc guard must accept qcc (QCC): if(NOT WIN32 AND` | 契约通过 |
| R2 契约漏洞 | 只扫 `list(APPEND …)` 改为：engine 中 `my_pal_screen_ipc.c` 只许出现在 `add_executable(test_mypal_screen_ipc …)` 内一次；扫描 `engine/src/myui/` 下全部构建文件 | 临时把源加进 `set(MYUI_CORE_SOURCES`：原契约 `100% tests passed`（漏检） | 同一注入：`may appear only in add_executable(test_mypal_screen_ipc ...); engine/CMakeLists.txt names it 2 time(s)`；注入 myc、mypal 子项目：`myui must not compile the Screen test IPC`；还原后通过 |
| R3 路径信任 | server_start 与 client_open 都 `lstat` 父目录：必须是真实目录、`st_uid == geteuid()`、`(mode & 077) == 0`，否则 `INVALID_PARAMS`；堵住 chmod 跟随符号链接、回收探测 connect 跟随符号链接、lstat→unlink 竞态与连接到他人抢占的 socket。另加对端 uid 检查：Linux `SO_PEERCRED`、Apple/BSD `getpeereid`，其他平台（含 QNX，未核对）跳过。测试改用 `mkdtemp` 的 0700 目录 | `socket_parent_directory_must_be_private`：`start_and_open(path) != MY_RET_INVALID_PARAMS`（0770 父目录被接受） | 0770/0701/0750 父目录、`/tmp` 与 `/` 直接放 socket、符号链接父目录、0755 下的 client_open 均被拒；0700 私有目录接受；非 root 运行，外 uid 用例实际在 root 拥有的 0700 `/var/cache/ldconfig` 上执行 |
| R4 SO_NOSIGPIPE | 只有 `IPC_SEND_FLAGS == 0`（Apple）时 setsockopt 失败才致命，其他平台尽力而为 | 探针（同时定义 `MSG_NOSIGNAL` 与 `SO_NOSIGPIPE`，桩 setsockopt 对 `SO_NOSIGPIPE` 返回 -1）：`configure=FAILED` | 同一探针 `configure=ok`；Linux 无 `SO_NOSIGPIPE`，此项不能由套件覆盖，探针未入库 |
| 槽位锁定 | 1 秒内未发 HELLO 即断开；HELLO 前的请求与重复 HELLO 断开 | `connections_without_hello_are_dropped_after_grace`：`wait_closed(fd, 3000) is false`（HELLO 前的 GET 被受理） | 8 个空闲连接约 900 ms 后被断开，真实客户端随后 open 成功 |
| 半关闭 | EOF 只标记读端关闭，排空待发回复后才关闭；处理请求前要求输出队列能容纳一个最大回复，否则停止读，靠 socket 反压限速 | 首版用例未能触发（排队前已发完）；用例改为排队超过 socket 缓冲 + 回复队列的 48 个 4 KiB 回复后，变异“EOF 立即关闭”报 `received is false` | 48/48 回复在半关闭后送达；另加 240 个流水线回复用例（无反压变异：`received is false`） |
| 服务端静默死亡 | 非 EINTR 的 poll 错误置 `failed`，关闭全部连接并 `shutdown` 监听 socket | `server_failure_fails_client_calls_fast`（`RLIMIT_NOFILE=1` 注入 poll 失败）：`(failed call took 3003 ms)`，`elapsed < 1000u is false` | 后续调用 0 ms 内 FAIL，新 open 也立即 FAIL。TSan 连跑时 1/20 出现第一次调用先遇到失败（`first != MY_RET_OK`），属合法竞态，`ab367859` 改为接受 OK 或 FAIL 并要求两者都不等到 deadline |
| close-on-exec 窗口 | Linux 用 `accept4(SOCK_CLOEXEC\|SOCK_NONBLOCK)` 与 `pipe2(O_CLOEXEC\|O_NONBLOCK)`；头文件改为如实描述 fcntl 窗口 | —（窗口无法稳定复现） | `module_descriptors_are_close_on_exec` 与 spawn 用例通过；去掉 cloexec 的变异仍被捕获 |
| 头文件 | 写明调用者必须提供私有目录、同 uid 信任、deadline 不含等待客户端 mutex（共享客户端上最长 60 s） | — | — |
| bind 后 lstat 失败 | 立即 unlink，不留 socket 文件 | —（无法注入 lstat 失败） | 代码审阅 |
| TSan SKIP | spawn 用例拆为 `test_mypal_screen_ipc_spawn`（`--spawn`，`SKIP_RETURN_CODE 77`） | 原为打印 SKIP 并计为通过 | TSan 树 ctest 显示 `test_mypal_screen_ipc_spawn (Skipped)`；其余树实际运行 |
| 流水线与尾随垃圾 | 新用例：一次写入 4 个请求依次得到 4 个回复；合法帧后跟 16 字节垃圾，先回复再断开 | 修复前即通过（行为原本正确，用例为补覆盖） | 通过；变异“尾随垃圾不断开”被捕获 |

变异门重跑：原 22 项（按新代码调整匹配文本）加 10 项新检查（父目录权限位、属主、符号链接、去掉 HELLO 宽限、HELLO 前受理请求、EOF 立即关闭、去掉反压、poll 失败静默、poll 失败不关连接、尾随垃圾不断开），**32/32 全部捕获**，主套件与 `--spawn` 都运行，源文件随后 `cmp` 一致，变异未提交。

结果（评审修复后）：

- focused（`screen_ipc|mypal_screen|screen_cursor|myr_dependency`，含新的 `test_mypal_screen_ipc_spawn`，共 10 项）：normal、Clang ASan（`detect_leaks=1`）、UBSan（`halt_on_error=1`）、TSan（`halt_on_error=1`）各 **10/10**，0 个 sanitizer 报告；TSan 树中 `test_mypal_screen_ipc_spawn` 为 ctest Skipped。
- `test_mypal_screen_ipc` 24 个用例；TSan 整套连跑 **20/20**（`ab367859` 之后；之前一轮 19/20，失败即上表的合法竞态）。
- 全量 normal：`ctest -j12` **532/532**，4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），165.5 秒。该轮在 `ab367859` 之前运行（只差该测试的断言放宽），之后 normal/ASan/UBSan/TSan focused 重跑通过。
- `test_repo_naming_contract` 2303 个文件通过，本分支提交说明无禁用词；zig 对 aarch64-macos、x86_64-macos、x86_64-linux-musl、aarch64-linux-gnu 编译模块与测试通过。

- 补充（评审修复后）：QNX 上是否提供 `SO_PEERCRED`/`getpeereid` 未核对，代码在 QNX 上不做对端 uid 检查，只依赖私有父目录；`accept4`/`pipe2` 只在 Linux 使用。

### 16.8 原生 CI（2026-12-05）

评审修复后的分支经一次性验证分支 `qnx-p9b-validation`（只额外一条 workflow 触发提交，不进入主线）运行 CI run `47512826601`：**25 success、3 skipped、0 failure**。macOS native Metal 与 Cocoa + MoltenVK lane 在原生 macOS 上运行了 `test_mypal_screen_ipc`（`SO_NOSIGPIPE` 路径与 `getpeereid` 对端校验），Linux ASan+UBSan、TSan 等全部 lane 与 Windows 各 lane（该测试在 Windows 不注册）均 success；三个 skipped 与主线一致。最终提交上本地 normal 全量 532/532（4 个既有 SKIP）。真实 QNX 仍 NOT RUN。

## 17. 2026-12-05 追加：P9c offscreen Vulkan canvas→Screen LCD

设计规格 §P9 的“offscreen Vulkan canvas→LCD”一项，即 P8 留下的“myui Vulkan canvas→Screen 挂载”。参考 `678797648ae3` 的 `my_window.c`/`my_pal_screen.c`/`my_pal.h`/`my_vgcanvas_vulkan.h` 与 `origin/feat/qnx-compat:engine/tests/test_mypal_screen_vulkan.c` 选择性重实现，没有 merge 或 cherry-pick。分支 `qnx-p9c-vk-lcd`（基于 `8cc40a67`），未 push/merge。

代码提交：`af21adc8`（纯逻辑 helper）、`436170da`（offscreen 有界等待）、`0218aad9`（Screen 无 surface Vulkan provider）、`f7322365`（窗口挂载与 graphics 套件）。

### 17.1 范围与开关

- **开关**：沿用主线其他 PAL 选 Vulkan canvas 的 API `my_window_enable_gpu(win, MY_GPU_VULKAN)`，没有新增环境变量。不调用 `my_window_enable_gpu` 时仍是软件 canvas。行为变化：`MY_GPU_AUTO`（GLES2→OPENGL→VULKAN）在 Screen 上原先因 `vk_create_surface` 为 NULL 必然停在软件 canvas，现在有 Vulkan 设备时会挂上 offscreen Vulkan canvas（与 AUTO 在其他 PAL 上“先试 GPU”的语义一致）；无设备时打印同一条回退日志、返回 OK 并留在软件 canvas（`auto_backend_without_a_device_stays_on_software`）。主线没有调用方在 Screen 上使用 AUTO。
- **无 surface 判定**：主线已有版本化 `my_pal_vulkan_provider_t`（`my_pal_register_vulkan_provider`），本项未新增 API。Screen PAL 注册一个对本 PAL 窗口返回 **0 个实例扩展** 的 provider（外来或已销毁窗口返回 `MY_RET_INVALID_PARAMS`，PAL destroy 时注销）；`my_window` 把“provider 查询成功且扩展数为 0”判定为无原生 surface，改走 `my_vgcanvas_vulkan_create_offscreen`（纯函数 `my_window_vk_lcd_wants_offscreen`）。历史实现用 `VK_KHR_surface + VK_EXT_headless_surface` 这对扩展名作为暗号，且会要求加载器提供这两个实例扩展；0 扩展不依赖任何 WSI 扩展，所以没有 headless surface 扩展的 QNX ICD 也能挂载。其他 PAL（无 provider 或扩展数非 0）走原有 WSI 路径，未改。
- **present**：挂载为 `vk_present_adapter_t` 的 offscreen 变体。`my_window_paint` 把本帧 dirty 包围盒记入 adapter；swap 时 `my_vgcanvas_vulkan_readback` 到按尺寸复用的 staging（`my_window_vk_lcd_staging_reserve`），`my_lcd_begin_frame(lcd, &damage)` 后只把 damage 区域从 R,G,B,A 换成 B,G,R,A 写入 lcd（`my_window_vk_lcd_copy_rgba_to_bgra`），再 `my_lcd_end_frame`。因此 P7 的 CPU shadow、按缺失 damage 的 buffer-age 恢复、post 失败合并 damage、P9a 软件 cursor 合成全部照常由 PAL 完成。挂载只接受 `MY_PIXEL_FORMAT_BGRA8888` lcd。
- **字节序**：readback 为 R,G,B,A（offscreen 目标 `VK_FORMAT_R8G8B8A8_UNORM`，头文件注明）；Screen lcd 为 `MY_PIXEL_FORMAT_BGRA8888`（§13.6 C3，小端 `0xXXRRGGBB`）。交换 R/B 的纯函数有单测（矩形裁剪、NULL=整幅、参数拒绝）。
- **damage**：Vulkan canvas 本身不报告 damage，使用 `my_window_paint` 的 dirty 包围盒（与软件 canvas 传给 PAL 的同一个矩形，逻辑像素，§17.7 起缩放到 drawable 像素）；首帧挂载时整窗失效。offscreen 目标是持久的单采样图像（MSAA 时每帧整幅 resolve 到它），所以 damage 外的像素保持上一帧内容，只读写 damage 区域是安全的。readback 本身仍拷整幅（`vkCmdCopyImageToBuffer` 全尺寸），只是写 lcd 时裁剪。
- **失败与回退**：lcd 缺失/非 BGRA，或 `my_vgcanvas_vulkan_create_offscreen` 返回 NULL（无 ICD、无设备、实例/设备创建失败），打印一条 `MY_LOGW`（“…falling back to the software canvas”），返回 `MY_RET_NOT_SUPPORTED`，窗口保持原 canvas（软件）继续绘制，不会黑屏。帧内 lcd begin（如 `EWOULDBLOCK`）或拷贝失败时保留 adapter damage 并把窗口 dirty 恢复，下一次 paint 重试；lcd 帧已结束（post 失败）时 damage 由 PAL 的 unposted 合并负责。GPU 超时与设备失败的处理见 §17.7（超时不恢复 dirty、由后续 paint 完成；设备失败回退软件 canvas）。
- **resize**：`MY_EVENT_RESIZE` 沿用主线 `my_vgcanvas_vulkan_resize`（offscreen 目标在下一帧 begin 时重建，失败不提交），staging 在下一次 swap 时按新尺寸重分配；尺寸与 lcd 不一致时本帧失败并保留 dirty。
- **有界等待**：主线 offscreen 路径原有 `vkWaitForFences(..., UINT64_MAX)`（begin_frame、end_frame、readback）与 readback 的 `vkQueueWaitIdle`（经 `vk_oneshot_submit`）。现在 offscreen 的三处 fence 等待都经 `vk_offscreen_wait`，上限 `VKC_OFFSCREEN_WAIT_NS` = 1 秒（与 P8 引擎侧相同），超时返回 `MY_RET_PENDING`；readback 改用持久 host-visible buffer、命令缓冲与 fence，拷贝后加 `TRANSFER_WRITE → HOST_READ` 屏障，超时后 buffer 保持在途，下次 readback 先等它。窗口化（swapchain）路径的 `UINT64_MAX` 等待、resize/AA 重建与 destroy 中的 `vkDeviceWaitIdle` 未改（**已知限制**：offscreen resize 或改 AA 等级时的资源重建仍 `vkDeviceWaitIdle`，只在尺寸/质量变化时发生，不在每帧路径上）。

### 17.2 RED/GREEN

| 项 | RED（实现前实际输出） | GREEN |
|------|------|------|
| 纯逻辑 helper（`af21adc8`） | `test_myui_window_vk_lcd` 编译失败：`myui/my_window_vk_lcd.h：没有那个文件或目录`；加头文件后链接失败 `undefined reference to 'my_window_vk_lcd_wants_offscreen'` | 8/8（挂载判定、BGRA 格式、swizzle 矩形/裁剪/拒绝、staging 复用/拒绝/OOM 保留旧 buffer） |
| myui 子项目源列表 | `test_myr_dependency_config`：`myui dependency contract missing: my_window_vk_lcd.c` | `engine/src/myui/myui/CMakeLists.txt` 与引擎 `MYUI_CORE_SOURCES` 均加入；契约通过 |
| 有界等待（`436170da`） | `test_myr_dependency_config`：`offscreen wait must be bounded: vk_begin_body lacks vk_offscreen_wait(` | 契约通过（三处必须经 `vk_offscreen_wait`，end_frame/readback 禁止 `UINT64_MAX`、`vkQueueWaitIdle`、`vk_oneshot_submit`，必须定义 `VKC_OFFSCREEN_WAIT_NS`）；`test_myui_vgcanvas_backend` 51/51 |
| Screen provider（`0218aad9`） | `test_mypal_screen_vulkan_fallback_sim`：`my_pal_get_vulkan_instance_extensions(pal, window, &extensions) != MY_RET_OK`、外来窗口 `!= MY_RET_INVALID_PARAMS`、`logs != 1`（1/4） | provider 两例通过（3/4，回退日志例待挂载） |
| 窗口挂载（`f7322365`） | `test_mypal_screen_vulkan_sim`：7 例全部 `Vulkan lcd mount failed: -5`（0/7） | 8/8；fallback 4/4 |

实现首轮 GREEN 前的测试修正：两处断言写错（首帧 dirty 是窗口整矩形，PAL 因此 post 一个整窗矩形而不是 count 0；resize 后 PAL 重建 buffer 时已有一次 acquire，post 计数改为相对值），回退用例的期望色改为与同 PAL 下另一软件窗口逐像素一致（窗口 bg 受主题覆盖，硬编码颜色是错误期望）。

变异门（对 `f7322365` 的实现逐一注入后恢复，`cmp` 一致，未提交）：去掉 R/B 交换 5/7 失败；damage 改为整窗 2/7 失败（post rect 断言）；resize 不调用 `my_vgcanvas_vulkan_resize` 1/7 失败；lcd 帧失败不恢复 dirty 最初 **未被捕获**，为此新增 `vulkan_busy_lcd_keeps_the_window_dirty_for_a_retry`（dequeue 注入 `EWOULDBLOCK`，下一次无新失效的 paint 必须 post），该变异随即 1/8 失败。

### 17.3 像素比较度量

`test_mypal_screen_vulkan_sim` 让真实 Screen PAL（假 Screen 服务）分别以软件 canvas 与真实 Vulkan offscreen canvas 绘制同一场景（96x64 背景、矩形、圆角矩形、三角形路径），读取假服务的显示图像比较：

- 软件图像中 3x3 邻域同色的像素为“内部”，每通道差必须 ≤2（两者都是精确填充，只允许 GPU unorm 舍入）；
- 其余像素为抗锯齿边缘：软件 canvas 的覆盖率光栅化与 GPU MSAA 采样位置合法地不同，因此只要求边缘每通道平均差 <48，并且边缘像素占比 <25%（防止空白或错位帧以“全是边缘”通过）；
- 测试还断言内部像素多于一半。

宿主实测（Intel Mesa、NVIDIA RTX A5000、lavapipe 三个 ICD 分别用 `VK_DRIVER_FILES` 强制）：内部 5208 像素 0 不一致、最大差 0；边缘 936 像素（15%）平均差 5；resize 后 128x80 内部 9304 像素 0 不一致。

套件 8 例：挂载状态；整帧与软件一致；局部重绘只 post damage 且结果与软件一致；交替 buffer 3 帧后无历史丢失；post 失败后下一帧 rect 为两次 damage 并集；lcd 忙（dequeue `EWOULDBLOCK`）时窗口保持 dirty 并在下一次 paint 落地；resize 重建 offscreen 目标并与软件一致；开启软件 cursor 后显示 = Vulkan 内容 + 独立测试过的 cursor 合成（逐字节一致）。

### 17.4 注册与标签

- `test_mypal_screen_vulkan_sim`：与 P7 `*_sim` 相同注册条件（非 QNX、非 Windows、GCC/Clang、与 `MYUI_PAL` 无关，链接 `myui_screen_pal_sim`），另要求 `MYUI_VULKAN_ENABLED`；标签 `graphics;platform_runtime;myui_screen`，`SKIP_RETURN_CODE 77`（启动时探测 `my_vgcanvas_vulkan_create_offscreen`，无设备或设置了 `BREAK_MYUI_SKIP_VK_SENSITIVE` 时退出 77）。CI 的 headless lane 以 `-LE graphics` 排除它。
- `test_mypal_screen_vulkan_fallback_sim`：`MYUI_SCREEN_PAL_TESTS` 列表新成员（`headless;platform_contract;myui_screen`），启动时把 `VK_DRIVER_FILES`/`VK_ICD_FILENAMES` 指向不存在的文件模拟无 ICD；若加载器仍能建出设备或设置了 `BREAK_MYUI_SKIP_VK_SENSITIVE` 则退出 77（`SKIP_RETURN_CODE 77`）。4 例：provider 0 扩展且无原生 surface、外来窗口被拒、无 ICD 时一次日志回退且软件帧照常 post、无设备时 AUTO 留在软件 canvas。
- `test_myui_window_vk_lcd`：所有宿主（`headless;myui_screen`）。
- 两个 Screen Vulkan 套件依赖假服务，不在 `MYUI_SCREEN_PAL_REAL_TESTS` 中，并在 `MYUI_SCREEN_PAL_REAL_SERVICE` 下 `#error`。Linux ASan 树为它们设置 `VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1`（与 `test_myui_vgcanvas_backend` 相同），并包含 `test_vulkan_lsan.h`。

### 17.5 命令与结果

```bash
cmake -S engine -B build-p9c-normal -DENGINE_BUILD_TESTS=ON
for s in ASAN UBSAN; do CC=clang CXX=clang++ cmake -S engine -B build-p9c-${s,,} \
  -DENGINE_BUILD_TESTS=ON -DCMAKE_BUILD_TYPE=Debug -DENGINE_USE_$s=ON; done
CC=clang cmake -S engine -B /tmp/p9c-wayland -DENGINE_BUILD_TESTS=ON -DMYUI_PAL=wayland
t=$(ctest -N -R "mypal_screen|myui_screen_e2e|screen_cursor|vgcanvas|myr_dependency|window_vk_lcd" | awk '/Test +#/{print $3}')
cmake --build . --target $t && ctest -R "mypal_screen|myui_screen_e2e|screen_cursor|vgcanvas|myr_dependency|window_vk_lcd"
```

- focused：normal **13/13**、Clang ASan（`detect_leaks=1`）**13/13**、Clang UBSan（`halt_on_error=1`）**13/13**，0 个 sanitizer 报告，`flags.make` 含 `-fsanitize`；两个 sanitizer 树中 `test_mypal_screen_vulkan_sim` 均真实运行（非 SKIP，8/8）。`/tmp/p9c-wayland`（`MYUI_PAL=wayland`，不含 vgcanvas/myr_dependency 两项）**11/11**，两个新 Screen Vulkan 套件在该树中通过。
- 宿主真实 Vulkan：`ctest -L graphics` **13/13**（原 12 项 + `test_mypal_screen_vulkan_sim`）。
- 全量 normal：`ctest -j12` **533/533**，4 个既有 SKIP（`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`），169.1 秒，含 `test_repo_naming_contract`。
- `zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror` 编译 `my_window_vk_lcd.c`、`my_window.c`、`my_vgcanvas_vulkan.c` 通过；后两者另以 `-DMYUI_HAS_VULKAN=1`（宿主 Vulkan 头）编译通过。只是编译证据。

### 17.7 独立评审修复（2026-12-05）

评审结论：无 Critical；窗口化/swapchain 与非 Screen PAL 经代码阅读确认未变，Intel/NVIDIA/lavapipe 上 validation layer 无报错。控制器已把 origin/master（`02f082c4`，P9b IPC）合入本分支为 `486ac29b`。修复提交：`0942a99b`（Important 1、2 与 flake 风险）、`4f37d666`（Important 3 与其余 Minor）。

| 项 | 修复 | RED（实现前实际输出） | GREEN |
|------|------|------|------|
| I1 运行时设备丢失无回退 | offscreen begin_frame、end_frame 或 readback 返回 `MY_RET_FAIL`（非 PENDING）时 `window_release_gpu_resources`，回到软件 canvas，整窗失效，打印一次 `…Vulkan device failed; falling back to the software canvas`；之后的 paint 由软件 canvas 完成 | 新增三例（begin/end/readback 各注入 1000 次 `MY_RET_FAIL`）：`logs != 1`，窗口一直停在 Vulkan、每次 paint 都失败 | 三例通过：一次日志、`gpu_backend == MY_GPU_SOFT`、dirty 清空、显示与软件场景一致 |
| I2 超时路径从未运行 | 测试专用 `my_vgcanvas_vulkan_test_set_offscreen_wait_ns`（替换 1 秒上限，0 = 只轮询一次）与 `my_vgcanvas_vulkan_test_inject_offscreen_wait`（让某类等待的下 N 次直接报 PENDING/FAIL，GPU 工作照常提交），所有构建都编入，头文件注明仅供测试。语义修正：超时帧已提交，paint 不再恢复 dirty（否则会重新渲染、重新提交并再次等待，GPU 比上限慢时永远不收敛），damage 留在 adapter，下一次 paint（即使没有新失效）只完成 readback 并 post；readback 超时后，若其后没有提交新帧（`target_serial` 未变）则直接复用已完成的拷贝 | end 超时：`my_dirty_rects_count(&f.win->dirty) != 0u`（dirty 被恢复）；readback 超时同上；0 ns 上限：200 次 paint 后 `posts=1`，从未收敛 | end 超时同一 paint 内完成并 post（readback 的 fence 覆盖先提交的帧）且不重渲染；end+readback 都超时时下一次 paint post；readback 超时后下一帧恢复；readback 在途时销毁与 resize；0 ns 上限经真实 `VK_TIMEOUT` 收敛（Intel/NVIDIA/lavapipe 各 2 次 paint、2 次 post） |
| I3 provider 契约 | `my_pal.h` 说明：`MY_RET_OK` 且 count 0 表示“无 surface：挂载 offscreen canvas 并经 lcd present”，不是 WSI surface；无 provider（NOT_SUPPORTED）保持原 WSI 扩展集 | —（文档） | — |
| M Screen PAL 注册失败 | provider 注册失败（64 槽满或 PENDING）只打印一次警告，PAL 照常创建，窗口只有软件 canvas | `screen_pal_survives_a_full_vulkan_provider_table`：`pal is NULL` | 通过：一次警告，`my_window_enable_gpu(MY_GPU_VULKAN)` 返回 NOT_SUPPORTED，软件帧照常 post |
| M lcd 拷贝失败 | `my_lcd_begin_frame` 之后拷贝失败时保留 adapter damage（只有 lcd 帧成功结束后才清除，之后未显示部分归 PAL 的 unposted 合并）；测试专用 `my_window_test_fail_next_vk_lcd_copy` 注入 | `vulkan_failed_lcd_copy_keeps_the_damage` 对清除 damage 的实现：`display_matches_soft_scene(&f, kWidth, kHeight) is false` | 通过 |
| M 坐标系 | damage 为逻辑像素，readback/lcd 为 drawable 像素：`my_window_vk_lcd_scale_damage` 按 drawable/逻辑宽度比放大、向外取整并裁剪 | helper：`implicit declaration of function 'my_window_vk_lcd_scale_damage'`；挂载：dummy PAL scale 2 下 `vulkan_lcd_mount_scales_logical_damage_to_drawable_pixels` 对未缩放实现 `compare_ok(...) is false` | helper 2 例（含 1.5 倍向外取整、负坐标裁剪、窗外 NOT_FOUND）；scale 2 下 192x128 内部 0 不一致、边缘平均差 4 |
| M flake 风险 | `test_myui_vgcanvas_backend`、两个 Screen Vulkan 套件启动时把上限设为 30 秒，sanitizer 下的慢软件 ICD 不会把一帧变成 PENDING；超时用例自行注入或缩短上限 | —（无法稳定复现；CI 上 1 秒上限此前未触发） | 三个套件通过 |
| M 容差与弱测试 | 边缘平均差上限 48→16（三个驱动实测 4–5）；删除两个近乎同义反复的判定测试（`wants_offscreen`/`format_supported`，它们分别由 fallback 套件的 provider 与挂载路径覆盖），换成上面的缩放映射测试 | — | `test_myui_window_vk_lcd` 8/8 |
| 可选 perf | 未做：readback 仍拷整幅，只在写 lcd 时裁剪（§17.1 已记录） | — | — |

变异门（注入后恢复，`cmp` 一致，未提交）：回退时不释放 GPU 资源 3/17 失败；PENDING 时恢复 dirty 3/17 失败；readback 超时后不复用已完成拷贝 1/17 失败（0 ns 用例）；缩放比固定为 1 失败 HiDPI 例；拷贝失败时清除 damage 失败拷贝例。曾尝试的“target rebuild 时 bump `target_serial`”被变异证明没有用例约束（rebuild 只发生在 begin_frame 内，随后必有新提交 bump），已删去。

实现中的偏差：
- **评审要求的“end_frame PENDING 保留 dirty 且不 post”未按字面实现**。超时帧已经提交，保留 dirty 会让下一次 paint 重新渲染、再次提交并再次等待；GPU 若比上限慢就永远不会收敛（0 ns 用例实测 200 次 paint 后仍只有 1 次 post）。改为：dirty 清空，damage 留在 adapter，readback 的 fence 覆盖之前提交的帧，所以同一 paint 内 readback 成功就会 post；readback 也超时时本 paint 不 post，下一次 paint 完成。
- **HiDPI 用例的三角形路径**：最初该用例去掉了三角形，因为路径填充在 GPU canvas 上不是 scale 正确的（`my_vggeometry_fill` 在设备行上扫描未缩放的点）。该缺陷已于 2026-12-05 修复（§17.9），用例现在包含三角形。

命令与结果（合入 `486ac29b` 之后，`4f37d666`）：
- focused（同 §17.5 正则；P9b 新增的 `test_mypal_screen_ipc_spawn` 只是 ctest 项、没有同名目标，从 `--target` 列表中排除）：normal **17/17**（另含 `test_myui_window_manager`、`test_myui_break_pal`），Clang ASan（`detect_leaks=1`）**15/15**、Clang UBSan（`halt_on_error=1`）**15/15**，0 个 sanitizer 报告；两个 sanitizer 树中 `test_mypal_screen_vulkan_sim` 均真实运行 **19/19**。`/tmp/p9c-wayland`（`MYUI_PAL=wayland`）**13/13**。
- 宿主真实 Vulkan + `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation VK_LAYER_VALIDATE_SYNC=1`（loader 日志确认层已插入）：`VK_DRIVER_FILES` 分别为 Intel、NVIDIA、lavapipe 时 `ctest -L graphics` 各 **13/13**，`test_mypal_screen_vulkan_sim` 各 **19/19**，0 个 VUID、0 个 SYNC-HAZARD。
- 全量 normal：`ctest -j12` **535/535**，4 个既有 SKIP，187.7 秒，含 `test_repo_naming_contract`。
- `zig cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror` 编译 `my_window_vk_lcd.c`、`my_window.c`、`my_vgcanvas_vulkan.c`（各含/不含 `-DMYUI_HAS_VULKAN=1`）通过；`my_pal_screen.c` 只在 QNX 与宿主 sim 编译，不在 Windows 编译。

### 17.6 NOT RUN / deferred

- **真实 QNX Vulkan ICD**：QNX 上 `vkCreateInstance` 不带任何实例扩展、选择图形队列、offscreen 渲染与 readback 均未运行；QNX ICD 是否提供 `VK_FORMAT_R8G8B8A8_UNORM` 的 COLOR_ATTACHMENT|TRANSFER_SRC 支持与 4x MSAA 未核对。
- 真实 screen 服务下的整条路径（`MYUI_PAL=screen` 的 runtime/E2E 不含 Vulkan 用例；两个新套件依赖假服务）；显示器上的实际字节序与颜色（同 §13.6 首要核对项）。
- QNX SDP/qcc 交叉编译 `my_window_vk_lcd.c` 与改动后的 `my_vgcanvas_vulkan.c`；QNX 上 sanitizer；TSan 树本项未构建（改动不引入新线程）。
- 性能：每帧整幅 GPU→主机拷贝加 damage 区域 CPU swizzle，是兼容路径，未测帧率。
- 已知限制：offscreen resize/改 AA 时的 `vkDeviceWaitIdle`（重建路径，非每帧）与窗口化 swapchain 路径的 `UINT64_MAX` 等待未改。超时路径（§17.7）用注入与 0 ns 上限在真实 GPU 上运行，但宿主 GPU 从未真正卡住 1 秒；真实设备丢失（`VK_ERROR_DEVICE_LOST`）只经注入覆盖。
- GPU canvas 路径填充在 scale≠1 时不正确的既有缺陷已修复，见 §17.9。

证据等级：**HOST SIM（宿主真实 Vulkan）/ COMPILED**。

### 17.8 原生 CI（2026-12-05）

评审修复并合入最新 master 后的分支，经一次性验证分支 `qnx-p9c-validation`（只额外一条 workflow 触发提交，不进入主线）运行 CI run `47522269079`：**25 success、3 skipped、0 failure**。共享 `my_vgcanvas_vulkan.c` 与 `my_window.c` 的改动在 Linux Wayland + Vulkan（GCC 与 lavapipe Clang 的真实 Vulkan）、macOS Cocoa + MoltenVK 与 native Metal、Windows MSVC/Clang/Clang ASan/MinGW、Linux ASan+UBSan 与 TSan 等全部 lane 上编译运行通过；三个 skipped 与主线一致。本地合入后 normal 全量 535/535（4 个既有 SKIP），宿主 Intel/NVIDIA/lavapipe 开启 Khronos 同步验证 0 VUID、0 SYNC-HAZARD。真实 QNX Vulkan ICD 与 Screen 显示仍 NOT RUN。

### 17.9 GPU canvas 路径填充的缩放修复（2026-12-05）

`my_vggeometry_fill`（Vulkan、GLES2、break_rhi 三个 GPU canvas 共用）按设备空间的 clip 行扫描，却用未乘缩放的 `point + translate` 求多边形边的交点。clip 偏移为 0 时恰好能填出来；canvas 实际传入的设备空间 clip 偏移不为 0 且 scale≠1 时，扫描行与多边形不相交，填充为空。修复后交点与 span 都在设备空间计算，再除以 scale 换回 `my_vggeometry_rect` 需要的用户空间；scale 1 的输出与修复前逐像素一致。

| 验证 | RED（修复前） | GREEN |
|---|---|---|
| `test_myui_vggeometry`：translate (50,50)、scale 2、设备 clip `{100,100,40,40}` 的 10×10 方形 | `geo.vert_count > 0u is false`（填充为空） | 覆盖设备像素 [100,120)²、面积 400；scale 1 用例覆盖不变 |
| `test_mypal_screen_vulkan_sim` HiDPI（scale 2）恢复三角形路径 | `interior mismatch at (79,71): soft 29,77,219 vulkan 245,245,245`（Vulkan 侧三角形缺失） | Intel Mesa、NVIDIA、lavapipe 均 interior 0 mismatch、max_delta 0、edge_mean 6 |

normal 全量 535/535（4 个既有 SKIP），宿主真实 Vulkan `ctest -L graphics` 13/13；原生 CI run `47525487765` 25 success、3 skipped、0 failure（含 Linux Wayland OpenGL/Vulkan、macOS MoltenVK 与 Metal、Windows 各 lane）。GLES2 与 break_rhi 共用同一函数，宿主无对应 scale≠1 的像素对比测试，修复对二者为代码推导，未单独运行验证。
