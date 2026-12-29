# 跨平台测试矩阵与实机验证计划

状态：2026-11-22 起执行。本文件列出所有构建组合与测试场景、每个组合在哪里验证（GitHub CI 或实机），以及实机上的步骤、测试内容和方法。结果记录在文末「执行记录」，每次执行追加一节。

## 1. 访问约定（脱敏）

- 通过 SSH 管理的实机有两台：一台 macOS（Apple Silicon，arm64），一台 Windows 11（x86-64，带独立 GPU）；W9 另在 Windows 11 ARM64 本机直接执行，不使用以下 SSH 约定。账号、口令和地址只保存在执行者本机的环境变量里：macOS 用 `MACOS_USERNAME`、`MACOS_KEY`，Windows 用 `WINDOWS_USERNAME`、`WINDOWS_KEY`、`WINDOWS_IP`。本仓库、日志和提交信息中不得出现它们的值。
- 连接通过 SSH 口令认证（`sshpass -e`，口令经 `SSHPASS` 环境变量传入，不出现在命令行参数中）。所有远程输出在显示前把用户名和地址替换为 `<user>`、`<windows-ip>`。
- Windows 主机访问 GitHub 超时，所以源码用 `git archive HEAD` 打包后经 `scp` 复制过去（解压到 `E:\break`）。macOS 主机可以访问 GitHub，直接 `git fetch` 后对齐到 `origin/master`。
- 远程命令：macOS 用 zsh；Windows 用 PowerShell 的 `-EncodedCommand`（UTF-16LE + base64），避免引号转义问题。长时间构建在远程后台运行，日志写到 macOS 的 `/tmp/break-mac-*.log`、Windows 的 `E:\break-logs\*.log`。

## 2. 组合矩阵

维度：操作系统 × CPU 架构 × 编译器 × 构建类型 × RHI 后端 × 窗口/平台层 × 检测工具（sanitizer）× 可选特性（crypto、snowflake/QUIC、Redis、fuzz）。下表每行是一个实际验证的组合；“CI”列给出 `.github/workflows/ci.yml` 中的作业名，“实机”列说明是否在实机上复现。

| # | OS / 架构 | 编译器 | 构建类型 | RHI / 平台层 | 检测 / 特性 | CI 作业 | 实机 |
|---|---|---|---|---|---|---|---|
| L1 | Linux x86-64 | Clang + LLD | Release + IPO | OpenGL，headless | — | lane-headless-linux-clang | 开发机（Fedora，Wayland） |
| L2 | Linux x86-64 | GCC | Debug | OpenGL，headless | ASan + UBSan，fuzz smoke | lane-headless-linux-gcc-asan | 开发机 |
| L3 | Linux x86-64 | GCC | Debug | OpenGL，headless | TSan | lane-headless-linux-gcc-tsan | 开发机（聚焦测试） |
| L4 | Linux x86-64 | Clang-18 | Debug | — | libFuzzer + ASan/UBSan | lane-libfuzzer-linux-clang | — |
| L5 | Linux x86-64 | GCC | Debug | OpenGL / Vulkan | Redis 原生提供者 | lane-rule-engine-redis（Linux） | — |
| L6 | Linux arm64（QEMU） | GCC 交叉 | Debug | OpenGL | crypto，275 项选择 | lane-cross-aarch64-linux | macOS 主机 arm64 原生对照（§4.3） |
| L7 | Linux x86-64 | GCC / Clang | Debug | Wayland + OpenGL | — | wayland-gl、lane-gpu-runtime-linux-gl | 开发机（真实 Wayland 桌面） |
| L8 | Linux x86-64 | GCC / Clang | Debug | Wayland + Vulkan（lavapipe） | 校验层 | lane-native-surface-wayland、lane-gpu-runtime-linux-vk、lane-validation-linux-vk | 开发机（真实 GPU） |
| L9 | Linux x86-64 | Clang | RelWithDebInfo | Wayland + Vulkan | 基准 | lane-benchmark-linux-vk | — |
| L10 | Linux（Steam Deck） | — | — | Vulkan 真实 GPU | 基准 | lane-benchmark-steam-deck-vk（需 `ENABLE_GPU_LANES`，默认不运行） | 无设备，见 §5 |
| M1 | macOS arm64 | Apple Clang | Debug | Metal | crypto | lane-gpu-runtime-macos-metal | macOS 主机（§4.1） |
| M2 | macOS arm64 | Apple Clang | Debug | Cocoa + MoltenVK | — | lane-native-surface-cocoa | macOS 主机（§4.2，需 Vulkan SDK） |
| M3 | macOS arm64 | Apple Clang | Debug | — | Redis 原生提供者 | lane-rule-engine-redis（macOS） | — |
| M4 | iOS 模拟器 | Xcode | — | Metal | 仅构建 | ios-metal-build | macOS 主机（完整 Xcode，iOS Simulator 27.1 SDK） |
| W1 | Windows x86-64 | MSVC（cl） | Debug | headless（无 Vulkan） | `/W4 /WX`，fuzz smoke | lane-headless-windows-msvc | Windows 主机（§4.4） |
| W2 | Windows x86-64 | Clang | Debug | Vulkan，headless | — | lane-headless-windows-clang | Windows 主机（§4.5） |
| W3 | Windows x86-64 | Clang | Debug | headless | ASan | lane-headless-windows-asan | Windows 主机（§4.5） |
| W4 | Windows x86-64 | MinGW GCC | Debug | headless | fuzz smoke | lane-headless-windows-mingw | Windows 主机，便携 WinLibs GCC（§4.5） |
| W5 | Windows x86-64 | Clang | Debug | Win32 原生窗口 + Vulkan | — | lane-native-surface-win32 | Windows 主机（§4.6） |
| W6 | Windows x86-64 | Clang | Release | D3D12（WARP 软件实现） | Debug layer | windows-d3d12.yml | Windows 主机（§4.6） |
| W7 | Windows x86-64 | Clang | Release | D3D12 真实 GPU | — | lane-gpu-runtime-windows-d3d12（需 `ENABLE_GPU_LANES`，默认不运行） | Windows 主机真实 GPU（§4.6），CI 不覆盖，只能实机 |
| W8 | Linux + Proton | — | — | D3D12 → vkd3d | — | lane-proton、proton-d3d12.yml | — |
| W9 | Windows arm64 | MSVC（cl，HostARM64 原生） | Debug | headless（无 Vulkan） | `/W4 /WX`，fuzz smoke | 无（CI 尚无 arm64 Windows runner） | Windows ARM64 本机（§4.7） |
| X1 | 任意 | — | — | — | 无源码依赖的干净检出 | clean-room | — |

## 3. 场景清单

每个组合都运行 ctest 的 headless 选择（`-LE "graphics|fuzz|gpu|audio_device"`，W1 不排除 fuzz）。下列场景必须出现在至少一个组合的结果中，实机执行时逐项核对：

1. **构建**：全部目标编译、链接无警告（MSVC `/W4 /WX`、GCC/Clang `-Wall -Wextra`）。
2. **确定性**：`test_physics_replay` 与 `test_animation` 的金标准哈希（物理 3 组、动画混合 3 帧、两骨骼 IK 64 目标）在 x86-64、arm64、MSVC、Clang、GCC 上相同；`test_physics_determinism_contract` 通过。
3. **网络与安全**：cell 交接、分区、负载分配、跨进程 UDP link（真实回环套接字）、密钥轮换、崩溃恢复、可见性与路由；`test_break_crypto`、`test_break_integrity`、`test_break_authority`、`test_break_replay_window`。
4. **运行时总线**：`test_runtime_bus`（含并发发布与退订）、`test_core_app_voice`（设备事件经总线送达、worker 不被慢订阅者阻塞）。
5. **平台层**：窗口模式、触摸（Win32、Wayland）、手柄反馈、平台配置与空指针安全。
6. **渲染**：RHI 选择、错误契约、帧生命周期、黄金图像对照（OpenGL 与 Vulkan/Metal/D3D12）。需要窗口或 GPU 的测试只在 W5/W6/W7、M1/M2、L7/L8 上运行。
7. **编辑器**：i18n、字体、插件、shell、Lua、远程会话。
8. **崩溃与更新**：符号化、聚类、HTTP 上传、更新清单签名、断点续传、A/B 激活。

## 4. 实机步骤

### 4.1 macOS：Metal（M1）

1. `cd ~/break && git fetch origin && git reset --hard origin/master`（该检出只用于验证，不在其中开发）。
2. `PATH=$HOME/tools/cmake/bin:$HOME/tools/ninja/bin:$PATH`，`DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`，`SDKROOT=$(xcrun --show-sdk-path)`（`metal` 着色器编译器只在完整 Xcode 中）。配置：`cmake -S engine -B build-m1-metal -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=$(xcrun -f clang) -DCMAKE_CXX_COMPILER=$(xcrun -f clang++) -DOPENSSL_ROOT_DIR=~/ossl-4.0.1-install -DENGINE_RHI_BACKEND=metal`，然后 `cmake --build build-m1-metal --parallel 8`。
3. `ctest --test-dir build-metal -LE "graphics|fuzz|gpu|audio_device" -j8 --output-on-failure`。
4. 单独运行带 GPU 的 Metal 测试：`ctest --test-dir build-metal -L "graphics|gpu" --output-on-failure`（实机有 GPU，CI 的 macOS runner 也有）。
5. 核对：失败数为 0；`test_animation`、`test_physics_replay` 的金标准用例为 OK。

### 4.2 macOS：Cocoa + MoltenVK（M2）

1. 主机已有 `~/VulkanSDK`（1.4.357）。设 `S=~/VulkanSDK/macOS`，配置新目录：`cmake -S engine -B build-m2-cocoa-vk -G Ninja -DCMAKE_BUILD_TYPE=Debug -DENGINE_VULKAN=ON -DVulkan_LIBRARY=$S/lib/libvulkan.1.dylib -DVulkan_INCLUDE_DIR=$S/include -DSHADERC_LIB=$S/lib/libshaderc_shared.dylib -DSHADERC_INCLUDE_DIR=$S/include`。`Vulkan_LIBRARY` 必须是 loader（`libvulkan`），不能是 `libMoltenVK.dylib`，否则缺少 `VK_KHR_portability_enumeration`（执行记录问题 3）。
2. 运行测试前设置 `DYLD_LIBRARY_PATH=$S/lib`、`VK_ICD_FILENAMES=$S/share/vulkan/icd.d/MoltenVK_icd.json`，并保持 Ninja 在 `PATH` 中（若干契约测试会配置嵌套工程）。
3. 运行 headless 选择、`-R '^(test_platform_config|test_platform_null_safety|test_platform_cocoa_runtime)$'`，以及 `-L "graphics|gpu"`。

### 4.3 arm64 原生对照（L6 的补充）

CI 的 arm64 是 QEMU 用户态模拟。macOS 主机是真实的 arm64 CPU，§4.1 中 `test_physics_replay`、`test_animation` 的金标准结果即为 arm64 原生证据（macOS libm 与 glibc 不同，正好检验这些测试不依赖平台数学库）。

### 4.4 Windows：MSVC（W1）

1. 在开发机执行 `git archive --format=tar.gz -o break-src.tar.gz HEAD`，经 `scp` 复制到 Windows 主机的 `E:\`，解压到 `E:\break`（先删除旧目录）。
2. 在 `vcvars64.bat`（Visual Studio 18 Community）环境中，配置命令与 CI 完全相同：`cmake -S engine -B build-msvc -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_BUILD_TYPE=Debug -DENGINE_VULKAN=OFF -DENGINE_ENABLE_IPO=OFF -DENGINE_BUILD_FUZZ_SMOKE=ON`。
3. `cmake --build build-msvc --parallel 24`，再构建 fuzz 目标（列表同 CI）。
4. `ctest --test-dir build-msvc -LE "graphics|gpu|audio_device" --output-on-failure`，设置 `ENGINE_LOCKED_DEPS_ALLOW_ABSENT=1`。
5. 核对：没有 `warning C` 被当作错误（重点是 C4701，`41703704` 与 `4c61b7c1` 的 CI 曾因此失败，`093d0336` 修复）；失败数为 0。

### 4.5 Windows：Clang、Clang ASan、MinGW（W2–W4）

- W2：`cmake -S engine -B build-clang -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_BUILD_TYPE=Debug -DENGINE_VULKAN=ON`（需要 Vulkan SDK，按 `engine/tools/fetch_vulkan_sdk_windows.cmake`）。
- W3：同 W2，加 `-DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer"`（C++ 同），测试前把 ASan 运行库 DLL 复制到测试目录（同 CI 步骤）。
- W4：主机没有安装 MinGW-w64，也无法访问 GitHub。在开发机下载 WinLibs 发布的 `winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip`，核对其 SHA-256 与同一发布附带的 `.sha256` 文件一致后，复制到 Windows 主机解压（`F:\winlibs\mingw64`），只在构建脚本的 `PATH` 中加入，不修改系统环境。配置命令与 CI 相同：`-DCMAKE_C_COMPILER=gcc -DCMAKE_BUILD_TYPE=Debug -DENGINE_VULKAN=OFF -DENGINE_ENABLE_IPO=OFF -DENGINE_BUILD_FUZZ_SMOKE=ON`，并构建同样的 11 个 fuzz 目标。
- 经 SSH 启动的进程在 session 0，且随 SSH 连接结束而终止。实机上用计划任务运行：`New-ScheduledTaskPrincipal -LogonType Interactive` 使任务进入已登录的桌面会话（session 1），构建脚本 `win-build.cmd <name>` 从 `E:\break-args\<name>.txt` 读取配置参数（cmd 会在 `=` 处拆分命令行参数，所以参数放在文件中）。
- 每个组合都运行 headless ctest 选择，核对失败数为 0。

### 4.5.1 iOS 模拟器（M4）

macOS 主机：`DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer`，`cmake -S engine -B build-m4-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator -DENGINE_RHI_BACKEND=metal -DENGINE_BUILD_TESTS=OFF -DBREAK_ENABLE_CRYPTO=OFF`，然后 `xcodebuild -project build-m4-ios/PureCEngine.xcodeproj -scheme engine_demo -destination 'generic/platform=iOS Simulator' build`。只验证构建，与 CI 一致。

### 4.6 Windows：Win32 窗口、D3D12 WARP 与真实 GPU（W5–W7）

- W5：`-DENGINE_VULKAN=ON` 的 Clang 构建，运行 `test_platform_win32_runtime`、`test_platform_config`、`test_platform_null_safety` 和 Win32 原生窗口测试。
- W6：按 `windows-d3d12.yml`：先 `cmake -P engine/tools/fetch_d3d12_agility_sdk.cmake`，把 Windows SDK 的 `dxc.exe` 加入 PATH，`-DENGINE_RHI_BACKEND=d3d12` 的 Release 构建，强制 WARP 运行 D3D12 测试。
- W7：同 W6，但使用真实 GPU（不强制 WARP），运行 `-L "graphics|gpu"` 的 D3D12 测试和 `test_rhi_golden_parity`。CI 的这个作业需要自托管 GPU runner，默认不运行，所以实机是唯一的验证途径。
- 注意：这些测试需要交互式桌面会话。经 SSH 启动的进程在服务会话（session 0）中，可能无法创建窗口或访问 GPU。若出现这种情况，记录为“需在 Windows 主机的桌面会话中执行”，并在该主机上按本节命令手动运行。
- 剪贴板持续失败时，记录 `OpenClipboard` 失败后的 `GetLastError`，再用 `GetOpenClipboardWindow` 查询持有者；句柄非零时可通过 `GetWindowThreadProcessId` 找到进程。句柄为零只能说明当时没有可查询的持有窗口，不能据此指认某个远程控制程序。核对 `cbdhsvc` 和远程剪贴板同步状态后，在确认不会中断工作的维护窗口暂停对应同步并复测。2026-12-26 的实测中，ToDesk 进程仍在运行，`ctest --test-dir build-vk --repeat until-fail:5 -R '^test_platform_win32_runtime$'` 全部通过，因此不能沿用“运行 ToDesk 就必然占用剪贴板”的判断。测试仍保持真实系统剪贴板断言，持续不可用应报告失败。

### 4.7 Windows：ARM64 原生（W9）

主机为 Windows 11 ARM64（Snapdragon X Elite 级），Visual Studio 18 Community 带 HostARM64
原生 MSVC 工具链，无需 x64 模拟交叉。配置命令与 W1（§4.4）相同，只是先调 `vcvarsall.bat
arm64`（不是 `vcvars64.bat`），Ninja 用 VS 自带的
`Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe`：

以下命令从仓库根目录执行。`<python-dir>` 是 ARM64 CPython 的安装目录；测试工程的
configure 需要 `python3`，本机用 uv 安装 CPython 3.13 ARM64。`OPENSSL_PREFIX` 可换成其他
用户可写的 OpenSSL 前缀：

```cmd
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" arm64
set "OPENSSL_PREFIX=%CD%\build-openssl\slpro"
set "PATH=%OPENSSL_PREFIX%\bin;<python-dir>;C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set ENGINE_LOCKED_DEPS_ALLOW_ABSENT=1
cmake -S engine -B build-arm64 -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_BUILD_TYPE=Debug -DENGINE_VULKAN=OFF -DENGINE_ENABLE_IPO=OFF -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_CRYPTO=ON "-DOPENSSL_ROOT_DIR=%OPENSSL_PREFIX%"
cmake --build build-arm64 --parallel
ctest --test-dir build-arm64 -LE "graphics|gpu|audio_device" --output-on-failure
```

构建与 CTest 必须在同一个已初始化 MSVC 的 cmd 会话中执行，因为嵌套契约还要使用其
`INCLUDE`、`LIB`、`PATH` 和编译器；只让最外层 configure 找到 `cl.exe` 不够。Visual Studio
自动更新期间可能暂时移除工具链，更新后旧缓存里的版本化编译器绝对路径也会失效；若报
`cl.exe is not a full path to an existing compiler tool`，确认更新结束后用 `cmake --fresh`
重新配置（本机从 14.51 升到 14.52 后以此恢复），不要继续复用旧编译器缓存。

OpenSSL 必须是 ARM64 构建（`find_package(OpenSSL)` 在 MSVC 分支按 `lib/VC/arm64/<CRT>`
布局探测，CMake 3.27+ 起支持该后缀；x64 安装包对 ARM64 构建不可见）。可用
ShiningLight 的 `Win64ARMOpenSSL` 安装器（winget id `ShiningLight.OpenSSL.Dev`）。机器级
安装需要 UAC；非提权会话可对 MSI 执行 `msiexec /a`（`TARGETDIR` 用带末尾 `\` 的绝对
路径）取出内嵌 Inno 安装程序，再以 `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART
/CURRENTUSER /DIR="<prefix>"` 做每用户安装。此方式直接运行安装程序而不提权，不把
`/a` 误解为会生成可用文件树。安装后的 `<prefix>\bin`（含 `libcrypto-4-arm64.dll`）须在
运行测试前加入 `PATH`。其余筛选与核对项同 §4.4。

## 5. 无法在实机覆盖的组合

| 组合 | 原因 | 现有证据 |
|---|---|---|
| L10 Steam Deck | 没有设备 | 无；CI 作业需要自托管 runner |
| W8 Proton | 需要 Linux + Steam Proton 环境 | CI 的 lane-proton |
| L4、L5、M3 | 与实机无关的工具链特性 | CI |
| W1/W2/W6 的剪贴板用例（持续失败时） | 需确认系统剪贴板持续不可用；远程同步进程仍在运行不能单独证明占用 | 2026-12-26 同机 ToDesk 仍在运行时连续复测通过；持续失败按 §4.6 检查错误码、持有者和同步状态 |

## 6. 执行记录

（每次执行追加：日期、源码提交、组合编号、命令、结果、失败项与处理。）

### 2026-11-22，源码 `093d0336`

| 组合 | 主机 | 结果 | 说明 |
|---|---|---|---|
| M1 Metal | macOS 26.7.1，Apple M2（arm64） | headless 418/418，graphics/gpu 6/6 | 金标准：`test_physics_replay` 3 组、`test_animation` 混合与 IK 均 OK，即 arm64 原生 + macOS libm 与 x86-64 glibc 的哈希一致 |
| M2 Cocoa + MoltenVK | 同上 | headless 421/421，graphics/gpu 6/6（含 `test_vulkan`），`test_platform_cocoa_runtime` 等 3/3 | 见下文问题 2、3 |
| W1 MSVC | Windows 11（10.0.26300），Ryzen 9 7945HX，VS 18 Community | 构建通过（`/W4 /WX`，含 11 个 fuzz 目标）；423/424 | C4701 修复在实机上确认；唯一失败见问题 1 |
| W2/W5 Clang + Vulkan | 同上，LLVM 22.1.6 | headless 411/412；graphics/gpu 7/7（`test_vulkan`、`test_core_app_gpu_vulkan`、`rhi_swapchain_bench` 等，真实 GPU） | 唯一失败见问题 1 |
| W6/W7 D3D12 | 同上，Agility SDK 1.619.6（nupkg 与 DLL 的 SHA-512 与 `agility_sdk_lock.txt` 一致） | headless 415/416；graphics/gpu 10/10（设备、交换链、管线、着色器、DXR、UI canvas、WARP 运行时，真实 GPU） | CI 的真实 GPU 作业默认不运行，这是 W7 的首份实机证据；唯一失败见问题 1 |
| W3 Clang ASan | 同上，OpenGL，`ASAN_OPTIONS=detect_leaks=0` | headless 409/410，无 AddressSanitizer 报告 | 唯一失败见问题 1 |
| W4 MinGW | Windows 主机，WinLibs GCC 16.2.0（UCRT，posix-seh） | 构建与 11 个 fuzz 目标 0 警告；headless 427/428（含 fuzz smoke） | 源码 `4d849f88`；唯一失败见问题 1 |
| M4 iOS 模拟器 | macOS 主机，Xcode，iOS Simulator 27.1 SDK | `engine_demo` 构建成功（`** BUILD SUCCEEDED **`） | 源码 `4d849f88`；命令与 CI 的 ios-metal-build 相同 |

问题与处理：

1. **`test_platform_win32_runtime` 的 `clipboard_read_bounds_unterminated_unicode_text` 在 Windows 主机上失败（OpenClipboard failed）**。在桌面会话（session 1）中用独立脚本连续尝试 100 次 `OpenClipboard`，全部失败，`GetOpenClipboardWindow` 也取不到持有者。主机上运行着 ToDesk，它同步远程剪贴板时会占用剪贴板。这是主机环境问题，不是代码缺陷：其余 25 例通过，CI 的 Windows 作业中该用例通过。处理：不停止 ToDesk（会断开远程连接）。需要在 Windows 主机上退出 ToDesk 后，在桌面会话中手动执行 `ctest --test-dir build-msvc -R test_platform_win32_runtime --output-on-failure`，以及 build-clang、build-d3d12 中的同一测试。2026-12-26 同机复测时 ToDesk 仍在运行，剪贴板用例连续通过，故撤回“运行 ToDesk 即证明其为占用者”的固定归因；历史失败保留，后续按 §4.6 的错误码与持有者证据排查。
2. **macOS 主机上 Xcode 工具链链接 `c++` 失败，`metal` 编译器只在完整 Xcode 中**。已有的 `build-metal` 缓存使用 `xcode-select` 指向的命令行工具，链接时报 `library 'c++' not found`。处理：设置 `DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer` 和 `SDKROOT=$(xcrun --show-sdk-path)`，编译器取 `xcrun -f clang`，在新目录 `build-m1-metal` 中配置。三个 target contract 测试（crypto、update、crash）在没有 `SDKROOT` 时报 `library 'System' not found`，设置后 13/13 通过。
3. **M2 中 `test_vulkan` 报 `VK_KHR_portability_enumeration` 不可用，这是代码缺陷，已修复**。CI 的 Cocoa 作业把 `Vulkan_LIBRARY` 指向 `libMoltenVK.dylib`，即不经 Vulkan loader 直接链接驱动。这个扩展由 loader 提供，用来让 loader 枚举 portability 驱动；直接链接 MoltenVK 时既没有它，也不需要它。但 `vk_init` 把它当作必需扩展，于是 Vulkan 初始化失败。CI 不运行 `graphics` 标签的测试，所以一直没有暴露。修复：新增 `platform_vk_resolve_instance_extensions`（`engine/src/platform/platform_vk_surface.h`），可选扩展缺失时把它移除，并同时清除 `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`（不启用扩展却设置这个位，`vkCreateInstance` 会失败）；其余扩展仍为必需。测试 `test_platform_vk_instance_extensions`（5 例，纯逻辑，所有平台运行）。实机红绿：同一个直接链接 MoltenVK 的构建，修复前 `test_vulkan` 失败，修复后通过，graphics/gpu 6/6。经 loader 链接（`libvulkan.1.dylib` + `VK_ICD_FILENAMES`）的方式在修复前后都能通过。
4. **CI：`093d0336` 的 Linux + Clang/LLD 作业失败于 `Docker login for 'ghcr.io' failed`**，发生在任何构建步骤之前，属于基础设施问题；同一 run 的其余 23 个作业成功，其中包括此前因 C4701 失败的 Windows + MSVC。当前令牌没有重跑或手动触发工作流的权限，下一次推送会重新运行该作业。

### CI 复核（2026-11-22）

`4d849f88` 的主 CI run 44979952499 全部作业成功，包括此前因 ghcr.io 登录失败的 Linux + Clang/LLD（Release）作业，以及 Windows + MSVC。arm64 QEMU 作业 275/275 通过，其中 `blending_matches_the_cross_architecture_golden_hashes` 与 `two_bone_ik_matches_the_cross_platform_golden_hash` 均为 OK。因此动画混合与两骨骼 IK 的金标准哈希在 x86-64（GCC、Clang、MSVC、MinGW）、arm64 Linux（QEMU）与 arm64 macOS（实机）上一致。


### W9：Windows ARM64 本机，源码 `728f700f`（2026-11-22）

- **验证范围**：仅 `origin/master`；其他远程分支未构建或测试。主机为 Windows 11
  26100 ARM64、Snapdragon X Elite X1E78100；工具链为 VS 18.12.1 / MSVC 14.52.37025
  （HostARM64 原生 `cl.exe`）、CMake 4.5.0-rc2、OpenSSL 4.1.0 ARM64、CPython 3.13
  ARM64。Ninja Debug、OpenGL/headless、`ENGINE_VULKAN=OFF`、`BREAK_ENABLE_CRYPTO=ON`。
- **构建**：`cmake --fresh` 全量构建与 11 个 fuzz 目标成功。日志记录 6 条既有
  D9025（`/w` 覆盖 `/W4`、`/EHs-`/`/EHc-` 覆盖 `/EHs`/`/EHc`）选项覆盖警告，不写成
  “零警告”；没有编译或链接错误。
- **环境处理**：最初缺少 ARM64 Python/OpenSSL，按 §4.7 用 uv 和每用户 Inno 安装补齐。
  无 `vcvarsall` 环境的 CTest 会让嵌套 configure 找不到 MSVC 环境，必须构建与测试
  同会话。验证期间 VS 自动更新暂时移除 14.51 工具链，更新到 14.52 后旧缓存的编译器
  绝对路径失效，`--fresh` 重新配置后恢复；这些是环境处理，不计为产品修复。
- **缺陷修复**：① `test_rhi_backend_selection` 的 metal/d3d12 fail-closed 分支复用旧
  构建目录，会让上次中断的缓存掩盖预期选择器诊断；现在与成功分支一样先清理。
  ② `core_app` target/nested/nm/compat 多层契约只传编译器、未传外层 generator，导致
  Ninja 外层误选默认 Visual Studio；现在全链路传 `NESTED_CMAKE_GENERATOR`，实际 configure
  使用 `-G`，并断言缓存值、清理 target 嵌套目录。③ 直接 `cl` 链接的
  `update_link_check.exe` 没有 manifest，名称中的 `update` 触发 Windows 安装器检测，
  CMake 启动报 `permission denied`；同一二进制只改名为 `archive_link_check.exe` 即成功，
  契约因此改名，更新产品逻辑不变。④ `test_async_loader` 的 burst 用例自身启动 8 个
  I/O worker，在 `-j8`、`-j4` 全量中均因其他测试争用而超过既有 5 秒等待预算，单跑
  1.00 秒即通过；现在该 CTest 设为 `RUN_SERIAL`，17 项功能断言和等待预算均不变。
  ⑤ `CMAKE_NM` 原先到 crypto 契约前才探测，fresh 首次 configure 会漏掉前面的
  `test_release_config_contract`，第二次 configure 才由缓存补出；现在在任何 NM 门控
  注册之前探测，避免首轮少测一项。
- **聚焦复测**：`test_platform_win32_runtime` 26/26；`test_rhi_backend_selection` 通过；
  `test_core_app_ctest_config_contract` 1/1；`test_break_update_target_contract` 连续
  2/2。MSVC 下 `test_core_app_target_contract`、`test_core_app_nm_missing`、
  `test_core_app_nm_unsupported` 按既有 NM 能力合同跳过，不再于 skip 前误配失败。
- **最终全量**：fresh 首次 configure 即选择完整的 428 项，`-j4` 运行 headless，结果
  **422 PASS + 6 个既有 SKIP + 0 FAIL**，耗时 443.81 秒。跳过项为 D3D12 依赖闸门、
  三个 core_app target/NM 用例、悬空检出属性和离线网络用例；`test_async_loader`
  在 `RUN_SERIAL` 下 0.90 秒通过，fresh 首轮注册的 `test_release_config_contract`
  0.56 秒通过。
- **覆盖边界**：本机未安装 Vulkan SDK，本记录不宣称 Vulkan、GPU、native surface 或
  present 证据；仅运行 fuzz smoke/语料用例，不运行覆盖率引导的长时 fuzz。


### 2026-11-22 framework 总线接入的矩阵补充

- §3 的“运行时总线”场景新增 `test_framework_runtime_bus`：9 个 C++20 行为用例，覆盖真实 IO notice ABI、所有权、失败重试、畸形消息、背压和并发发布/Tick。默认 `empty` 仍不链接运行时；`BREAK_FRAMEWORK_ENABLE_RUNTIME=ON` 才生成 `common_runtime`。
- L6 的 arm64 显式构建清单与 QEMU CTest 选择各新增该目标，选择数由上文的 275 项变为 **276 项**。本机没有 arm64 交叉 C++ 编译器，本次不提前写成 arm64 通过，须以 L6 实际作业收据确认。
- L1/L2/L3、W1–W6、M1/M2 的完整构建会自动包含新目标；Windows 的测试链接把数学库限制在 UNIX 分支，避免请求不存在的 `m.lib`。各平台的实际结果仍以本次对应作业或实机记录为准。
- 根 `test_framework_runtime_build_contract` 已在 Unix Makefiles 与 **Ninja Multi-Config 1.13** 各通过 1/1；每次均检查 default、显式引擎测试 OFF、未定义引擎测试开关、显式 ON 四个子树。该契约实际配置和构建目标，并用 CMake File API 核对目标与链接片段，不是源码文本匹配。

### 2026-11-22 framework 总线的 Linux 全量记录

- 源码：`aa89d48f`（已 rebase 到当时远端 `bdb9aaa4`）。标准 Fedora Wayland Vulkan **453/453**、OpenGL **451/451**，均零失败、4 项平台条件跳过。
- ASan+UBSan 非图形 **438/438**，零失败、4 项条件跳过；fuzz **14/14**。TSan 的 framework bus、runtime bus/io、async loader、mipmap stream、hotreload **6/6**，无诊断。
- 这些结果覆盖 L1/L2/L3 的本地实现与 L7/L8 的标准构建回归，不替代 L6、Windows 或 macOS 的实际收据。arm64 的 276 项选择与各远端作业结果待实际运行后追加。

### 2026-11-22 framework 总线的远端执行记录

- 首批源码 `77878229`：CI run `45016241068` **24 成功 + 3 条件跳过 + 0 失败**；windows-d3d12 run `45016241029`、QUIC run `45016241045` 成功。L6 的 arm64 作业 `137189044127` 为 **276/276**，新 C++ 测试在 QEMU 下实际通过；W1 的 MSVC 作业 `137189044139` 构建新测试可执行文件并通过 headless 套件。
- M1 实机 Metal headless **422/422**、graphics/gpu **6/6**；M2 实机 MoltenVK headless **425/425**、graphics/gpu **6/6**，各 4 项条件跳过。新测试在两个构建中均实际运行，macOS 根构建契约 **1/1**（四个子树）。
- Proton run `45017384077` 成功，日志中的上游 artifact run-id 为 `45016241029`。device/pipeline 均按无 GPU 约定返回 77 跳过，只记录兼容通道成功，不写成 GPU 或原生 D3D12 通过。
- 后续同步 `c8990472`：根契约在 Makefiles 与 Ninja Multi-Config 各 1/1，网络与框架交集 3/3。最终收据文档提交的工作流结果继续追加。

### 2026-11-22 core_app crash-context：focused 证据与待执行矩阵

本节只汇总 Task 1–3 已执行证据，不表示 Task 4 的全量或远端验收已经完成。`core_app` 捕获运行时默认 OFF，只有显式 `--crash-context DIR` 才安装处理器并写本地 spool；`BREAK_ENABLE_CRASH=OFF` 时选项明确 unavailable。没有上传接线，Windows install stub 与非 Linux full-process 均不声称捕获成功。

| 验证组 | 当前实际结果 | 范围/限制 |
|---|---|---|
| focused CTest | **7/7 PASS，0 FAIL** | diagnostics、target、nested、crash_context、独立 crash build OFF、lifecycle_load_unload、runtime |
| diagnostics 可执行测试 | **7/7 PASS** | 严格 blob schema、逐字段零值负例、真实记录验证器与错误码 |
| compat/NM/config | **3 PASS + 3 expected SKIP + 0 FAIL** | compat、`nm_symbol_missing`、ctest config 通过；`nm_missing`、`nm_unsupported`、`nm_symbol_missing_unsupported` 按 NM 能力合同跳过 |

原生 Linux/LD_PRELOAD full-process 的真实进程结果：

| 场景 | 严格断言 |
|---|---|
| 第 2 帧 SIGABRT | 唯一 `CORE_APP_TEST_ABORT_ON_FRAME=2` 标记、真实 `Subprocess aborted`、BCR `signo: 00000006`；最后完整快照为 `backend=record`, `gpu=none`, `live=false`, `tick=1`, `seen=0`, `dropped=0`, `keys=1`, `pads=0`, `touches=0`, `gestures=0`, `touch_status=0`, `haptic_status=0` |
| `runtime_running` 前 initial SIGABRT | `backend=record`, `gpu=pending`, `live=false`, `tick=0`, `keys=0`，其余计数全部 0；没有已转发的 `runtime_running` |
| 正常成功 / 运行时失败 stop | 原退出码保持 0 / 2；sigaction 总计均为 10；pending 均为 0；失败仍报告 `runtime returned FAILED` |

七个零计数字段都逐一以真实非零记录验证 contract exit 5。初始 `gpu=pending keys=0` 合法，错误 gpu/keys 返回 5。上述 GPU 字段是 record 快照，不是 Vulkan/OpenGL 设备或画面证据。

| 强制 sanitizer/preload 场景 | 直接脚本结果 | 证据解释 |
|---|---:|---|
| ASan=TRUE，runtime preload 为空 | 77 | 工作目录和进程创建前明确 UNVERIFIED/skip |
| TSan=TRUE，runtime preload 为空 | 77 | 同上 |
| UBSan=TRUE，runtime preload 为空 | 0 | 实际执行 SIGABRT、initial、成功 stop、运行时失败 stop 四类用例 |
| `FAULT_SUPPORTED=FALSE` / 非 Linux 无原生 preload | 77 | 明确 native LD_PRELOAD unavailable，不记作捕获通过 |

当前完整执行的是非 sanitizer 原生 Linux 构建；没有运行 ASan/TSan 插桩后的 full-process 序列。Windows 的 `break_crash_install` 仍返回 false，macOS 及其他非 Linux 平台没有真实 `core_app` 崩溃记录证据。

**尚待 Task 4 Step 3/4 执行**：完整默认 Wayland+Vulkan 套件、OpenGL 最终降级/画面对照套件、ASan/UBSan 非图形与 fuzz、相关 TSan、root/default 构建契约、可用 Windows/macOS/arm64 通道及远端 CI。此处没有这些项目的预写成功计数或 run-id。

### 2026-11-23 core_app crash-context：最终本地验收补充

本节追加于上一节“待执行/非 sanitizer”时点之后，只记录已经确定的结果，不把 rebase 后交集写成全套。

| rebase 前 `acc3c5d2` 全套 | 结果 |
|---|---|
| Vulkan / OpenGL | **470/470** / **468/468**，各另有 4 项条件 skip |
| ASan+UBSan 非图形 / fuzz | **443/443**（4 项条件 skip）/ **14/14** |
| TSan 相关 | **8/8** |
| 根 Makefiles / Ninja Multi-Config 契约 | 各 **1/1** |

rebase 到 `33cc4be4` 后的实现 HEAD 为 `321cf4f9`。两处追加文档冲突均保留双方内容，无冲突标记。

| `321cf4f9` 受影响交集 | 结果 |
|---|---|
| Vulkan / OpenGL 资源交集 | 各 **3/3** |
| core_app focused | **7/7** |
| ASan 资源/崩溃交集 / fuzz | **7/7** / **14/14** |
| TSan 资源与并发交集 | **9/9** |
| 两种根契约 | 各 **1/1** |

| sanitizer / runtime 场景 | 当前证据 |
|---|---|
| ASan 真实 full-process | 使用真实 `libasan.so.8`，现已通过 |
| TSan 真实 full-process | 使用真实 `libtsan.so.2`；本机 Fedora GCC 16/glibc 2.44 仍在 Lua longjmp CHECK 退出 **66**，未验证通过，等待 Ubuntu CI |
| ASCII ASan/TSan runtime | 在创建工作目录/进程前返回 **77** |
| 空 ASan/TSan runtime | 返回 **77** |
| UBSan | 不需要额外 runtime |

ASan 早期 sigaction 懒解析与 TSan helper 去插桩只修复测试基础设施，`core_app` 本身保持插桩。TSan 的退出 66 不记为 skip 或成功。

| macOS ARM64 | 中间全量（含各 5 项条件 skip，含 crash_context） | 最终 `321cf4f9` 交集 |
|---|---|---|
| Metal | `0ddd`：**435/435** | 资源/diagnostics/lifecycle **7/7**（crash_context 明确 skip）；graphics/gpu **6/6** |
| MoltenVK | 修正 SDK 前缀后：**438/438** | 资源/diagnostics/lifecycle **7/7**（crash_context 明确 skip）；graphics/gpu **6/6** |

MoltenVK 初轮 staging 因 Homebrew 顶层 include 符号链接失败，改用实际 `vulkan-headers`/`shaderc` 前缀后才通过，不能抹成一次全绿。macOS 的 crash_context skip 与其他非 Linux 结果仍不构成捕获证据。

**仍待后续结果**：Windows 实机、主 CI、windows-d3d12、由 `engine/CMakeLists.txt` 变更触发的 QUIC，以及 Proton。此处不预写 run-id 或成功；Windows install=false stub 不变。

#### Windows 实机（`321cf4f9`）

上述 Windows 实机待办现已执行；结果明确不是全套通过。

| 项目 | Windows Clang / D3D12 树实际结果 |
|---|---|
| 构建与完整非图形 CTest | D3D12 树构建成功；共 **425 项，4 失败、5 项条件 skip** |
| core_app | diagnostics **7/7**（POSIX 用例只是占位，install=false stub 不是捕获证据）；runtime **65/65**；crash_build OFF、nested 契约通过；target、crash_context 按平台 skip |
| 资源与 IO | `test_vfs`、`test_async_loader`、`test_runtime_io` 分别通过 |
| `test_locked_dependencies` | 首轮缺 `ENGINE_LOCKED_DEPS_ALLOW_ABSENT=1` 失败；使用与 CI 一致的环境后通过 |
| `test_platform_win32_runtime` | **20/26**；远程桌面下窗口样式、最大化、全屏恢复失败 |
| D3D12 runtime | `test_d3d12_uav_matrix` 交换链创建 `0x887a0022` 失败；`ENGINE_D3D12_WARP=1` 亦失败；`test_d3d12_warp_runtime` 按条件 skip。不声称 GPU 或交互桌面通过 |

`test_scene_serial` 为 **121/122**：`failed_load_keeps_previous_scene` 中 `scene_load_binary(wd,&dst,pa)` 失败。`engine/src/scene/scene_serial.c` 与 `tests/test_scene_serial.c` 从 `0ddd`、rebase base 到当前均无变化，因此不是本分支改动引入；根因尚未关闭，列为独立既有/平台问题，不声称环境原因已经证明。Windows CI 待运行并交叉核验。

**仍待远端**：主 CI、windows-d3d12、QUIC（因 `engine/CMakeLists.txt` 变更会触发）和 Proton，不预写 run-id 或成功。Windows install=false stub 与非 Linux 捕获边界不变。

#### 远端验收收据（提交 `7fdcdfe318f43ce4f8620f0e455be795bb66e87b`）

| 工作流 / 作业 | 实际结果与证据边界 |
|---|---|
| [主 CI 45101195431](https://github.com/konyka/break/actions/runs/45101195431) | 27 个矩阵作业：**24 success、3 conditional skipped、0 failure** |
| Linux arm64 job `137452184436` | QEMU 选择套件 **276/276**，含 `test_vfs`、`test_async_loader`、`test_runtime_io`、`test_core_app_runtime` |
| Ubuntu 24.04 TSan job `137452533153` | Configure/Build/Test (headless suite) 全成功；CTest 输出重定向，无逐项 crash-context/BCR 日志，只称 **TSan headless suite 通过**，不伪造独立 SIGABRT/BCR artifact；Fedora longjmp 边界不变 |
| [windows-d3d12 45101195116](https://github.com/konyka/break/actions/runs/45101195116) | 成功；Headless+contract、WARP floor、push-constant gate、Agility deployment、artifact upload 均成功；托管主 CI 的 Windows Clang 也成功 |
| [QUIC 45101195104](https://github.com/konyka/break/actions/runs/45101195104) | conclusion=success，但 `SNOWFLAKE_READ_TOKEN` 未配置，日志 **UNAVAILABLE、No test ran**，四个场景没有执行，不能写成 QUIC 测试通过 |
| [Proton 45102712864](https://github.com/konyka/break/actions/runs/45102712864) | 成功；上游 run-id=`45101195116`，下载 `windows-d3d12-artifact` ID `14785842612`；`device_contract=77`、`pipeline_contract=77`，仅兼容通道，不是 GPU 或原生 D3D12 通过 |

托管 Windows 成功与本机 `test_scene_serial` 单例失败并存；本机根因仍未定位，本机全套不称通过。

以上结果全部属于 `7fdcdfe318f43ce4f8620f0e455be795bb66e87b`。**本收据文档提交本身还会触发新的主 CI、windows-d3d12 和 Proton**，待实际核验后再记录，不预写成功或 run-id。

### 2026-11-27 Windows fuzz 构建列表修复（W1 实机）

- **问题**：主 CI 从 `58aaa364` 起每次都失败在 Windows + MSVC 和 Windows + MinGW GCC 的「Build fuzz targets」步骤，报 `ninja: error: unknown target 'fuzz_crash_symbols'`。原因是两处 Windows 构建列表加入了只在 Linux 定义的目标：`break_crash_symbolize` 只在 `UNIX AND NOT APPLE` 下构建，因此 `fuzz_crash_symbols`、依赖它的 `fuzz_crash_cluster` 在 Windows 上都不存在；`break_http` 只在 `NOT WIN32` 下构建，因此 `fuzz_http_head` 也不存在。其余 Linux 作业不受影响。
- **修复**：两处 Windows 单行列表去掉这三个目标，Linux ASan 作业的多行列表保持不变。目标清单以 Windows 主机上 `ninja -t targets all` 的实际输出核对：修复后的 17 个目标全部存在。
- **W1 实机结果**（源码 `2ab9674e` 加本修复，`vcvars64` + Ninja + `cl`，配置同 CI）：构建 0 错误，17 个 fuzz 目标构建通过，`ctest -L fuzz` 20/20。headless 选择 445 项中 443 项通过，两项失败都来自主机环境：
  - `test_platform_win32_runtime`：`OpenClipboard failed`，与问题 1 相同（ToDesk 占用剪贴板）。
  - `test_rhi_backend_selection`：解压后的新源码树里没有 Agility SDK（`D3D12Core.dll missing`）。主机不能访问 nuget.org，把已有的 `E:\d3d12-agility-1.619.6.nupkg` 解压到 `engine/external/d3d12/agility` 后单独复跑，1/1 通过。CI 作业先执行 `fetch_d3d12_agility_sdk.cmake`，不受影响。
- 本提交自身的远端工作流结果不在此预写。

### 2026-11-27 `break_http` Winsock 移植（W1 实机）

- **源码**：`7e8c08c1` 加本次 Winsock 移植（`break_http.c`、`break_http.h`、`engine/CMakeLists.txt`、`test_runtime_metrics_push_http.c`、`runtime_metrics_push_http.h`），以覆盖方式同步到 `E:\break`，构建目录删除后重建。配置同 CI（MSVC、Debug、`ENGINE_VULKAN=OFF`、`ENGINE_BUILD_FUZZ_SMOKE=ON`），PATH 中加入 `C:\Program Files\OpenSSL-Win64\bin` 以加载 OpenSSL 4.0.1 的 DLL。
- **结果**：构建 0 错误、0 `warning C`；CI 列表中的 18 个 fuzz 目标全部构建（`fuzz_http_head` 已加回）；headless 选择 448 项中 447 项通过，`-L fuzz` 21/21。新进入 Windows 构建的测试 `test_runtime_metrics_push_http` 13/13（含仅 Windows 的 Winsock 自启动用例），`test_break_http_target_contract` 通过，`fuzz_http_head_smoke` 通过。
- **唯一失败**：`test_platform_win32_runtime`，`OpenClipboard failed`，与问题 1 相同（ToDesk 占用剪贴板），与本改动无关。
- **中途发现并修复**：第一轮实机全量中 `test_break_http_target_contract` 判红，导出表多出 `IN6_IS_ADDR_LOOPBACK`、`IN6_IS_ADDR_V4MAPPED`（Windows SDK 把它们定义成 extern inline 函数）。回环判断改为逐字节比较后，第二轮通过。
- **变异（实机）**：去掉 `ioctlsocket(FIONBIO)` 后 `a_silent_collector_is_cut_off_at_the_io_timeout` 判红；让 `http_net_init` 不启动 Winsock 后 `the_transport_starts_winsock_by_itself` 判红；恢复原代码后 13/13。
- **未覆盖**：MinGW（W4）与 Clang（W2/W3）这次没有在实机上重跑，留给 CI 的 MinGW 作业和后续实机轮次。本提交自身的远端工作流结果不在此预写。


### 2026-11-29 keyring Windows 独占锁与注册持久化验收步骤

本节只给出后续 Windows 主机的执行计划与当前证据边界，不声称已运行。实现者在 Fedora Linux 上运行了共享锁、core_app、keygen 和 POSIX fault/interleaving 测试；本机没有 MinGW GCC、Windows SDK headers 或可用 Windows CI runner。`clang --target=x86_64-w64-windows-gnu` 的探测在 `windows.h` 缺失处停止，未安装工具链，未执行 Windows 实机或交叉编译。

**Windows 主机上的共享锁构建与测试。** 在已有 Snowflake、OpenSSL 和构建依赖的 checkout 中执行（MSVC 可换 `toolchain-clang-win.cmake`）：

```powershell
cmake -S engine -B build-enroll-win -G Ninja `
  -DCMAKE_BUILD_TYPE=Debug `
  -DCMAKE_TOOLCHAIN_FILE=engine/toolchain-msvc.cmake `
  -DBREAK_ENABLE_SNOWFLAKE=ON `
  -DBREAK_ENABLE_CRYPTO=ON `
  -DCORE_APP_ENABLE_NETWORK=ON `
  -DSNOWFLAKE_SOURCE_DIR=<已钉版 Snowflake 路径>
cmake --build build-enroll-win --target test_keyring_lock break_keygen test_break_enroll test_break_session
ctest --test-dir build-enroll-win --output-on-failure `
  -R '^(test_keyring_lock|test_keyring_lock_windows_contract|test_break_enroll|test_break_session|test_break_keygen)$'
```

`test_keyring_lock` 在 Windows 使用 `CreateThread` 与 CRT I/O，预期 2/2：第二线程在首个锁释放前不得 acquire，释放后成功。（2026-11-29 补充：远端 Windows CI 编译该测试失败，线程入口原为 `unsigned __stdcall`，与 `CreateThread` 要求的 `DWORD WINAPI` 不符，MinGW、Clang、MSVC 在 -Werror 或 /WX 下都报错；现改用 `core/platform_thread.h` 的 `PLATFORM_THREAD_RET` 与 `platform_thread_create`。）`test_keyring_lock_windows_contract` 只是源码级 API/范围合同，不是运行证据。MinGW 交叉配置可在具备 GCC 与 SDK 的主机改用 `engine/toolchain-mingw.cmake`，但本次没有执行该路径。

**需要在 Windows 主机继续执行的 ENROLL 场景。** 当前 `test_core_app_net_transport` 及其 TLS client 是 POSIX-only，以下验收序列不能直接写成现有 Windows CTest 命令。需要在该主机以同一生产 `core_app_net_transport.c` 和 testing-only seam 运行等价格式，不能用 Linux 结果替代：

1. 两个 writer 同时启动，writer A/B 各按共享 `LockFileEx` 协议追加 16 行，主线程穿插一次真实 ENROLL。预期文件含初始 key、32 个外部 key 和签发 key 共 34 行，签发行位于外部行之间，无截断、重复或丢失。若模拟 Win32 lock acquisition 被移除，`lock_held` 断言必须失败。
2. 成功 ENROLL 后，在 cancel 已核对 EOF、尚未 truncate 时由另一 writer 追加一行。预期外部行保留，cancel/rollback 不得返回 OK 恢复 code；应为 UNKNOWN 并 latch 禁止后续注册。第二次 EOF 复核检测到长度变化时同样为 UNKNOWN，绝不能误删新外部行。
3. 短写：只写部分记录后，truncate+`_commit` 成功时才允许 `FAILED_ROLLED_BACK` 和 code 重试；若恢复失败则 UNKNOWN，code/issued key 保留且后续注册禁用。
4. 首次 `_commit` 失败：恢复成功才可重试。第二次 `_commit` 失败：即使截断已执行，也为 UNKNOWN，不得按普通失败恢复 code。truncate 失败：部分或完整记录可能保留，必须为 UNKNOWN 并保留签发记录；运维检查/修复并重启后才允许后续注册。
5. 两个 fault 与 writer 交错时分别检查 code count、ring count、实际文件每行、`persist_unknown`、`disabled`、`rollback_failed` 和 `lock_held`，不能只检查日志或退出码。
6. 用驱动级 fault injection 分别让真实 `LockFileEx` acquire 与 `UnlockFileEx` release 返回失败。acquire 失败必须在任何 validate/write 之前拒绝事务，code/ring/file 不变且不能误清 UNKNOWN latch；release 失败必须使结果 UNKNOWN，不得按 OK 恢复 code。检查 fd 仍按预期关闭、OVERLAPPED 生命周期有效且 unlock 在 close 前执行，不能把 `lock_held=false` 的观测 mutation 当成这项 OS fault 覆盖。

若要在 Windows CTest 中自动化第 1–6 项，应先为现有 POSIX TLS/fault 夹具提供原生 socket/线程移植，再把对应 target 纳入该主机的构建；在此之前，本文件不声称这些 ENROLL 场景已在 Windows 执行。POSIX 的 `flock` 行为与现有测试保持通过，Windows 的独占锁正确性目前只有共享实现、源码合同和 Linux 状态机证据。


### 2026-12-01 共享身份目录：Windows 补验计划（PLANNED / NOT RUN）

本节是后续 Windows 主机的执行计划、测试内容和取证方法，**不是执行记录**。当前只有 Linux 普通/ASan+UBSan/TSan 库级结果、POSIX 独立进程与真实 TLS 场景，以及 Win32 源码级锁合同；没有 Windows 多写者、rename 后失败、真实 OS lock fault 或真实 TLS 运行证据，以下任何项目都不得预先标记 PASS。

#### 前置移植与构建步骤

1. 在 Windows 11 主机准备已钉版 Snowflake、匹配架构的 OpenSSL、MSVC 或 Clang 环境和测试证书；按 §4 的 Windows core_app/network 配置构建 `core_app`、`test_keyring_lock`、`test_core_app_identity_shared` 及所需测试驱动。先运行已有锁行为与源码合同，确认实际进入 Win32 分支。
2. 当前 `test_core_app_identity_shared_process` 与真实网络客户端/驱动含 UNIX 专用进程、socket 或线程路径，不能直接当成 Windows 测试。先提供使用同一生产 `core_app_identity_shared.c`、`core_app_net_transport.c` 和 `PlatformAtomicWriter` 的原生 Windows helper/driver，并保留独立进程、原子 READY/RELEASE、真实退出码、超时终止和子进程回收语义。源码合同或单进程两个对象不能替代独立进程证据。
3. 每组用例使用独立临时目录、独立端口和逐设备 keyring；保存数据/lock/temp 文件、客户端报告、服务端 trace、真实进程退出码和清理结果。失败也必须终止并回收 server/client/helper，不能只记录驱动自身退出。

#### A. 多写者与 rename 计划

1. 两个独立写进程同时从空目录登记不同身份，受控交错到一方持锁、另一方得到 BUSY；释放后重试。逐步检查 BUSY 路径未读未写、每次写在锁内重读、最终规范文件保留双方身份且没有重复或截断。
2. 两个写进程对同一身份使用不同候选槽，要求 first-commit-wins；后提交者采用文件中的偏好，最终只有一条该身份记录。不同身份使用同一候选槽时必须都保留，防止把偏好误当独占槽。
3. 在已有快照后引入第三写者并叠加原子 rename，核对新写者合并的是最新磁盘并集而非旧内存快照；每个写者随后 refresh，得到相同的严格排序视图。检查临时文件不残留、数据文件始终为完整 header+records。
4. 分别注入 atomic open、write、NOT_COMMITTED、rename 后 durability unknown、unlock 和 close 故障。提交前三类必须保持目标与最后确认快照不变、`changed=false`；rename 后状态必须保留 `changed=true` 并区分 durability unknown 与 unlock/close FAILED，后续写入先重读，不得回滚成“rename 未发生”或盲目重复写。
5. 第 1025 个身份必须 OVERLOAD 且原文件逐字节不变；有效前缀后的垃圾、删除或修改已知记录必须拒绝刷新并保留最后确认快照。取证以文件字节、规范重读和公开 outcome 为准，不只看日志。

#### B. 真实 OS lock fault 计划

1. 在 Windows 原生驱动层让真实 `LockFileEx` 获取分别返回锁竞争和其他 OS 错误，验证只有竞争映射 BUSY，其余为 FAILED/LOCK；失败发生在任何数据读取或写入之前，sidecar 描述符和 OVERLAPPED 生命周期仍正确清理。
2. 让真实 `UnlockFileEx` 在 rename 前和 rename 后分别失败。前者按既有结果传播，后者必须体现已 rename 的三态与 `changed=true`；close 仍须执行，后续周期只能经重读恢复，不得把 `locked=false` 的内存观测当作 OS unlock 成功证据。
3. 让 close 在 rename 后失败，并叠加另一写者新增记录；下一次写入必须在锁内吸收该新增记录。每项同时断言目标字节、最后确认快照、pending/preferred 输出、故障阶段和后续恢复。
4. 若只能修改测试布尔值或匹配源码 token，而没有驱动级 OS 故障注入，就在结果中明确写“未覆盖真实 OS fault”，不能用 `test_keyring_lock_windows_contract` 的 PASS 替代。

#### C. 两个真实 TLS 服务端实例计划

1. 启动两个独立 `core_app` 进程，使用不同端口、同一共享目录和同一逐设备 keyring，启用真实 TLS、AUTH v2、World replication 与 prediction；客户端只能经原生 TLS 接入。trace 可作为故障/统计证据，槽结论必须来自客户端重建 World 的组件 9 占用位与组件 10 身份。
2. 场景 A 保持 B=0、C=1、A=2，要求所有客户端自然释放、服务端自然退出、共享文件恰有一条 A→2，且所有真实退出码为 0。
3. 场景 B 保持 D=0、B=1、C=2；A 的首个完整 World 必须显示初始槽 3。驱动只有在 A 的 progress 仍为槽 3、身份匹配且 `packets>=72` 后才释放 C，再要求 A 在 **15 秒 migration deadline** 内迁到槽 2；不得恢复旧 64 包上限。偏好被占用期间不得抢占，最终仍恰有一条 A→2。
4. 另起故障序列覆盖 sidecar 持锁后释放、父目录 rename 离线后恢复、`garbage\n` 损坏刷新后原子恢复，以及独立写者新增身份。检查认证/World 在目录故障期间继续、最后确认偏好不被损坏文件替换、恢复事件与 stop stats 一致，且 port 文件和全部进程清理完成。
5. 普通构建与 ASan 可用时分别执行；真实 core_app/Lua 的 TSan 若仍受既有 longjmp 限制，应记录实际失败/未执行原因，不记 skip 或 PASS。最终记录须附源码 SHA、Windows 版本、编译器、OpenSSL 架构、命令、逐项结果及证据文件路径；在此之前本节全部保持 NOT RUN。


### 2026-12-01 共享身份目录终审修正：POSIX 实测与 Windows 未运行边界

本节追加最终评审修复的实际证据，不改变上一节的 Windows 补验计划，也不把源码实现写成 Windows 运行结果。

#### Linux 已执行

- 共享目录普通直接测试 26/26：首次缺失文件在 BUSY/原子 write 故障后可恢复；header-only 和非空确认文件删除均为 FAILED/READ 且不重建；符号链接与目录 `.lock` 的 create/refresh/resolve 都在数据访问前返回 FAILED/OPEN，数据与符号链接目标字节不变；有效双记录后的 malformed tail 保留旧快照。相同测试在 ASan+UBSan（detect_leaks=1）与 TSan focused CTest 中通过。
- transport 普通直接测试 135/135：两项首次使用恢复走真实 RingClient；零 key_id 延长 120 tick 后 failed 总数为 1。锁普通直接测试 5/5，含 BUSY/FAILED 后 `locked == false` 和有效后关闭 fd。三项在 ASan+UBSan 与 TSan focused 中也通过。
- 两个真实共享身份进程场景在普通与 ASan+UBSan/detect_leaks=1 下均通过；对应普通 focused 为 6/6（21.50 秒），ASan focused 为 6/6（52.01 秒），TSan 库级为 3/3（6.32 秒）。ASan 显式 fuzz 为 20,000 次、accepted=815、退出 0。
- 完整 `build-aoi-net` 构建通过；529 项 CTest 中 525 项执行通过、0 失败、4 项既有条件 skip，424.40 秒。Windows 源码合同通过只是源码级证据。

#### Windows 原生 sidecar 与 ENOENT 补验（PLANNED / NOT RUN）

当前 Win32 代码使用 `_O_NOINHERIT`，在 `_get_osfhandle` 的同一 handle 上要求 `FILE_TYPE_DISK`，并以 `GetFileInformationByHandleEx(FileAttributeTagInfo)` 拒绝目录、reparse point 和 device；这些分支**没有 Windows 编译或运行收据**。后续 Windows 主机除上一节 A–C 外，必须执行：

1. 构建并运行共享目录与锁测试，另以原生驱动分别把 `.lock` 制成目录和指向已知 regular target 的 reparse point/symlink。对 create、refresh、resolve 逐项要求 FAILED/OPEN，断言在锁获取与数据读写前失败、数据文件和 target 字节不变；不能只运行 POSIX 测试或匹配源码 token。
2. 启动一个需要继承句柄的子进程，确认 sidecar CRT/OS handle 未继承；用同一共享目录的两个独立写进程验证实际锁到同一 regular disk sidecar，而不是不同 reparse target。记录 OS/API 错误、退出码和文件字节。
3. 在无数据文件时分别注入首次 BUSY 和 rename 前 write 失败，修复条件后要求下一合格 60 tick 周期保存；对 header-only 与非空确认文件分别删除，要求 refresh/resolve FAILED/READ、旧快照保留且不重建。零 key_id 在 120 tick 后仍只能有一次失败诊断。
4. 保存源码 SHA、Windows 版本、编译器、OpenSSL 架构、命令和逐项结果。未实际完成前，以上项目保持 NOT RUN；Linux 普通/ASan/TSan 结果不得转写为 Windows PASS。


### 2026-12-01 共享身份目录：Win32 sidecar 编译修正与未运行边界

上一节“Win32 分支没有 Windows 编译或运行收据”由本节更新为：**已有 Linux 主机上的真实 Win32 源交叉编译收据，仍没有 Windows 原生运行收据**。原 Windows 补验计划继续保持 NOT RUN。

| 通道 | 实际结果 |
|---|---|
| 新 Win32 源码合同 TDD | 旧 HEAD 因 CRT `_open`/`_get_osfhandle` 与缺少 `CreateFileW`、open-time reparse flag、`_open_osfhandle` 等预期 RED；实现后 GREEN。合同只抽取 `shared_open_sidecar` 的 Win32 分支，不扫描无关数据文件 open。 |
| Zig 0.16.0 编译 | `/usr/bin/zig cc --target=x86_64-windows-gnu -std=c11 -D_WIN32=1 -DCORE_APP_IDENTITY_SHARED_TESTING=1 -Wall -Wextra -Wpedantic -Werror` 加仓库 include paths 编译真实 `core_app_identity_shared.c` 成功，无诊断；CTest 注册合同也实际调用 Zig 并通过。 |
| 普通 focused | 7/7，20.79 秒；目录、transport、锁、两个真实共享身份场景、fuzz smoke、新 Win32 源码+编译合同。 |
| ASan+UBSan | 6/6，52.25 秒，detect_leaks=1，含两个真实场景；显式 fuzz 20,000 次、accepted=815；无 sanitizer 报告。 |
| TSan | 库级目录/transport/锁 3/3，6.05 秒；真实 core_app/Lua 未运行。 |
| 普通合同 | 命名、目标、兼容、CTest 配置、网络回归及两个 Win32 源码合同共 10/10，235.30 秒。 |
| 普通全量 | 完整构建成功；530 项注册，526 项执行通过、0 失败、4 项既有条件 skip，421.78 秒。skip 不计为执行通过。 |

实现改为严格 UTF-8 转换、`CreateFileW` + `FILE_FLAG_OPEN_REPARSE_POINT`、同一 HANDLE 属性验证及 `_open_osfhandle` 所有权转移，关闭 CRT `_open` 跟随 regular target 后仅靠 post-open 属性判断的缺口；POSIX 行为不变。

Windows 原生验收仍必须执行上一节目录、锁、rename、独立写进程及真实 TLS 计划，并用原生 reparse point/symlink 指向已知 regular target，逐项验证 create/refresh/resolve 在锁和数据 I/O 前 FAILED/OPEN、target 与数据字节不变。当前 Zig object 未在 Windows 执行；Windows CI 等独立 focused review 和获授权 push 后再核验，此处不预写结果。


### 2026-12-01 共享身份目录：Windows CI 编译失败修复（未做 Windows runtime）

本节记录 `bf148cc4` 的实际远端失败和本地交叉编译修复，不改变前述 Windows 原生补验计划，也不预写修复提交 push 后的 CI 结果。

| 远端通道 | 实际 ID 与失败原因 |
|---|---|
| 主 CI，Windows + MSVC (headless) | run [46670155844](https://github.com/konyka/break/actions/runs/46670155844)，job [142722848765](https://github.com/konyka/break/actions/runs/46670155844/job/142722848765)：Build 在 `core_app_identity_shared.c:250` 失败，`C2220` / `C4267`，即 `/WX` 下 `size_t` 到 Win32 `_read` 的 `unsigned int` 长度参数可能丢失数据。 |
| 主 CI，Windows + Clang / Clang ASan / MinGW GCC | 同一 run 的 jobs [142722848945](https://github.com/konyka/break/actions/runs/46670155844/job/142722848945)、[142722848841](https://github.com/konyka/break/actions/runs/46670155844/job/142722848841)、[142722849070](https://github.com/konyka/break/actions/runs/46670155844/job/142722849070)：`test_core_app_identity_shared.c:50` 的 `k_valid_union` 在排除 POSIX fork 用例后未使用，`-Werror` 将 unused-const-variable 提升为错误。 |
| windows-d3d12，Windows + D3D12 | run [46670154714](https://github.com/konyka/break/actions/runs/46670154714)，job [142722845368](https://github.com/konyka/break/actions/runs/46670154714/job/142722845368)：Clang 在同一行因 `-Werror,-Wunused-const-variable` 失败。 |

本地 Zig 0.16.0 在修改前用 `--target=x86_64-windows-gnu -std=c11 -D_WIN32=1 -DCORE_APP_IDENTITY_SHARED_TESTING=1 -Wall -Wextra -Wpedantic -Wconversion -Werror` 直接编译真实 production/test 源，分别稳定复现 `-Wshorten-64-to-32` 和 `-Wunused-const-variable`。最小修复是只对 `k_valid_union` 声明加非 Windows guard，以及把读取字节数显式转为 `unsigned int`；19,496 字节缓冲区上界保证转换不截断。`test_core_app_identity_shared_windows.cmake` 现用同一参数集直接编译两个源并要求两个 object 均生成，加入 `-Wconversion` 作为持续回归门。修改后两个独立 Zig 命令均退出 0、无诊断。

| 本地实际验证 | 结果 |
|---|---|
| 普通 / ASan+UBSan+leak / TSan 库级直接测试 | 三种树均为共享目录 26/26、transport 141/141、锁 5/5；无 sanitizer 报告。真实 core_app/Lua 未在 TSan 下运行。 |
| 两个真实共享身份 TLS 场景 | 普通 2/2（12.11 秒）；ASan+UBSan+leak 2/2（23.33 秒）。 |
| Windows 源码与命名/target 合同 | 共享目录 Windows 合同、Win32 锁合同、core_app/repo 命名合同、core_app target 合同共 5/5。 |
| 普通全量 | 完整构建成功；530 项注册，526 项执行通过、0 失败、4 项条件 skip，423.52 秒。实际 skip：`test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。 |

这些结果不是 Windows runtime 证据。原生 Windows 的目录/锁行为、reparse point、多写者、rename、真实 OS lock fault 和 TLS 场景仍为 NOT RUN，须按前述计划验收；新的 Windows CI 也只能在获授权 push 后核验。完整命令与 RED/GREEN 原文见 `.superpowers/sdd/2026-12-01-shared-identity-directory/windows-ci-fix-report.md`。


### 2026-12-01 共享身份 fuzz smoke 注册：Linux 实测与 Windows 待验

| 通道 | 实际证据与边界 |
|---|---|
| Linux + GCC（ASan + UBSan）远端 RED | CI job `142745066531` 明确报告 `436 - fuzz_core_app_identity_shared_smoke (Not Run)`。目标是 `EXCLUDE_FROM_ALL`，但 smoke 原在普通测试区注册，且三个显式 fuzz 构建列表均未构建该目标。 |
| 本地注册与执行验证 | 执行语义合同在原 HEAD 因两项注册位置和三项构建列表缺失得到预期 RED；修复后 GREEN。普通树不再注册该 smoke；独立 `ENGINE_BUILD_FUZZ_SMOKE=ON` 树显式构建 `fuzz_core_app_identity_shared` 后，目标 smoke 1/1 通过，未禁用或跳过。 |
| Windows D3D12 | Headless + contract tests 失败，但公开日志未指出失败测试名，确切原因尚未证实。不能把它写成已由本次 Linux 注册修复解决，也不能预写 Windows PASS；必须等待包含本修复的新 CI。 |

上述 Windows 结论仅是证据边界，不是 Windows runtime 验收；原生 Windows 目录、锁、reparse point、多写者、rename、真实 OS lock fault 与 TLS 场景仍按既有补验计划执行。


### 2026-12-02 keyring 无效句柄测试：`0xc0000409` 根因与可移植夹具

[Windows D3D12 run 46687495225](https://github.com/konyka/break/actions/runs/46687495225)（源码 `3c4d9e84`，job `142785391018`）的完整日志记录：`test_keyring_lock` 前三例通过，在第四例 `keyring_lock_try_acquire_closed_fd_fails_without_locked_state` 以 **exit code `0xc0000409`** 中止。根因是测试把已经关闭的 fd 传给 Win32 锁实现，CRT `_get_osfhandle` 对该 fd 触发 invalid-parameter abort；因此这不是返回 `BREAK_KEYRING_LOCK_TRY_FAILED` 的可移植 generic-failure 测试方法，也不能据此判定生产锁逻辑失败。

测试现改名为 `keyring_lock_try_acquire_invalid_handle_fails_without_locked_state`，且 `RUN_TEST` 注册仍恰有一次。Windows 分支用 `_O_RDWR | _O_BINARY` 打开标准 `NUL` 设备：描述符和 OS handle 保持有效，但该设备不是有效的 regular-file 锁目标，try-acquire 应返回 `FAILED` 而非 abort；保留 `BREAK_KEYRING_LOCK_TRY_FAILED` 和 `lock.locked == false` 断言后关闭描述符。POSIX 分支保留有效文件打开后关闭 fd 的 `EBADF` 场景及临时路径删除。未修改生产锁代码，未抑制 CRT abort，未跳过该测试。

本地 Zig `--target=x86_64-windows-gnu` 编译和 Linux 测试均不构成 Windows runtime 证据；原生 `NUL`/`LockFileEx` 行为仍待包含本修复的 Windows CI 或 Windows 主机实际执行确认。


### 2026-12-02 `NUL -> BUSY` 实据与非磁盘目标显式拒绝

[Windows D3D12 run 46693744047](https://github.com/konyka/break/actions/runs/46693744047)（源码 `84b3a465`，job `142807915921`）确认上一夹具已避免 CRT abort：`test_keyring_lock` 不再以 `0xc0000409` 中止，而是完整执行到 4 passed、1 failed。剩余失败仍位于 `test_keyring_lock.c:166`：有效 Windows `NUL` 描述符经 `break_keyring_lock_try_acquire` 实际得到 `BREAK_KEYRING_LOCK_TRY_BUSY`，不是 `FAILED`。根因是非磁盘目标的 `LockFileEx` 也报告 `ERROR_LOCK_VIOLATION`，旧映射无法把它与磁盘文件 contention 区分；只把 closed fd 换成设备并没有建立通用失败语义。

现仅在 try-acquire 内、`_get_osfhandle` 成功后和 `LockFileEx` 前要求 `GetFileType(handle) == FILE_TYPE_DISK`。非磁盘或未知类型直接返回 `FAILED` 且不设置 `locked`；普通磁盘锁、BUSY contention 与 blocking acquire 保持原行为。`test_keyring_lock_windows.cmake` 对该函数体增加 API/顺序要求且不削弱既有 token 检查。Windows `NUL` 和 POSIX closed-fd 两个可移植分支、FAILED 与 `lock.locked == false` 断言均保留，未跳过或删除覆盖。

旧 run 的 BUSY 是实际 Windows RED，不是本次修复后的 PASS。本地交叉编译、源码合同和 Linux sanitizer 结果均不替代原生验收；新实现的 `NUL -> FAILED` 仍须由后续包含本提交的 Windows CI 确认。

## 2026-12-02：Windows CI 锁测试通过与 macOS 取消作业记录

- `windows-d3d12` run `46700059961`：success。CTest 中 `test_keyring_lock` 及其 `NUL` 用例通过，证明 Win32 `FILE_TYPE_DISK` 校验使非磁盘句柄按 FAILED 返回；普通磁盘文件的锁冲突仍按 BUSY 返回。此前的 fuzz smoke 未注册、MSVC C4267、Clang/MinGW unused const variable、CRT closed-fd abort 均未再现。
- 主 CI run `46700060268`：`macOS native Metal (Clang)` 与 `macOS Cocoa + MoltenVK (Clang)` 在无步骤日志时被 cancelled。该状态没有构建或测试结论，不能替代 macOS 验收。重跑与手动派发均因当前令牌权限返回 403，未伪称可重试。
- 后续计划：用本次文档提交触发的全新主 CI 重新取得 macOS 结论；若再次取消，先读取作业级事件和 runner 状态，不将其计为代码失败或通过。proton-d3d12 按 windows-d3d12 成功事件另行核对。

本节不声明 macOS、Windows 原生多写者、网络文件系统或真实 TLS 的新增验证结果。

## 2026-12-02：macOS 原生执行与 Windows/proton 收据

- Metal：在独立临时 worktree 以 `c69b709a` 配置 `metal + cocoa`，非图形 **462/462**、Metal 设备 **6/6**，均 0 失败；metallib 及 `xcrun metal-nm` 检查通过。
- Cocoa/MoltenVK：Cocoa 原生三项 **3/3**，完整非图形 **465/465**，均 0 失败。
- Snowflake：以 git bundle 保留 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，真实网络/复制 **14/14**，0 失败。
- Windows：`windows-d3d12` run `46704449352` success；`proton-d3d12` run `46707188542` success，另有兼容 run `46703397913` success。
- 主 CI 的 macOS queued/cancelled 发生在步骤日志产生前，没有代码失败证据；上述 SSH 原生运行是实际执行证据，不把其改写成 CI success。Rerun/dispatch 因令牌 403 不可用时，以真实主机结果为准，不反复制造验证提交。
- 未扩展声明：Windows 原生多写者/reparse 故障、网络文件系统、真实 TLS 和真实 core_app/Lua TSan 仍按各自计划执行，未在本节标记完成。

后续矩阵若再次出现 macOS 无步骤日志取消，保留本节原生证据并单独记录 runner 状态，不把取消原因归为测试失败或通过。


## 2026-12-03：远程身份目录的 Fedora↔macOS / Windows 验收记录

### 实际结果与边界

| 通道 | 状态 | 实际证据或精确阻塞 |
|---|---|---|
| Fedora Linux x86-64 | PASS（仅本机 loopback） | `build-aoi-net` 两个真实场景 2/2，cache fuzz seed 97/20000 退出 0；直接相关回归 20/20。真实目录 mTLS、设备 TLS+AUTH v2 和 World 均执行。 |
| 工具门槛 | PASS | `which ssh sshpass rsync cmake ctest` 五项均找到；本机 CMake/CTest 4.3.0。 |
| macOS 原生 Snowflake+headless | NOT RUN | 环境门槛中 `MACOS_HOST` 未设置；未发起 SSH、未传输文件、未执行构建或测试。`MACOS_USERNAME`/`MACOS_KEY` 是否存在不替代缺失主机。 |
| Fedora 目录/core + macOS 第二 core | NOT RUN | 同上；没有跨机器偏好、设备或 trace 结论。 |
| macOS 目录宿主 + 客户端/持久化 | NOT RUN | 同上；不能从 Fedora loopback 推断。 |
| Windows 原生构建/wire/cache/client | NOT RUN | 首次 SSH 到既有 Windows 环境执行 `exit 0` 返回 255；原始诊断未记录以避免泄露地址/账户。未传输 archive，未执行原生构建。 |
| Windows → POSIX 目录 mTLS | NOT RUN | 同一 SSH 阻塞；没有 mTLS 握手或目录记录结果。Windows 仍只作为客户端，不声明服务端强持久性。 |

任何环境变量值、远端原始路径、账户、主机和凭据均未写入本节或证据日志。SSH 保持用户既有 known_hosts 和默认 `StrictHostKeyChecking`，没有设置 `no`、删除主机密钥或绕过认证。Windows 的失败步骤等价于：

```sh
SSHPASS="$WINDOWS_KEY" sshpass -e ssh -o ConnectTimeout=10 \
  "$WINDOWS_USERNAME@$WINDOWS_IP" "exit 0"
```

其退出码为 255；未进行破坏性重试或关闭检查后重试。

### macOS 可达时必须执行的完整步骤

以下均为待执行步骤，不是本次结果。只在三个 `MACOS_*` 变量均已由既有环境提供时执行：

1. 用 `git archive --format=tar --prefix=identity-directory-acceptance/ -o <临时目录>/source.tar <已验收提交>` 生成归档（在主仓库对该提交执行，无需本地 `remote-identity-directory` 分支，该分支已于 2026-12-05 退役），不传构建目录、keyring、证书私钥或本地凭据。传输命令为 `SSHPASS="$MACOS_KEY" sshpass -e rsync -az -e ssh <临时目录>/source.tar "$MACOS_USERNAME@$MACOS_HOST":<远端临时目录>/source.tar`；远端命令均用 `SSHPASS="$MACOS_KEY" sshpass -e ssh "$MACOS_USERNAME@$MACOS_HOST" ...`。
2. 在远端临时目录解包归档，使用已有钉版 Snowflake，并沿用 CI 的原生配置：

   ```sh
   cmake -S engine -B build-task9-macos -G Ninja \
     -DCMAKE_BUILD_TYPE=Debug -DENGINE_RHI_BACKEND=metal -DENGINE_VULKAN=OFF \
     -DBREAK_ENABLE_SNOWFLAKE=ON -DBREAK_ENABLE_CRYPTO=ON \
     -DCORE_APP_ENABLE_NETWORK=ON \
     -DSNOWFLAKE_SOURCE_DIR=<远端既有钉版 Snowflake 路径> \
     -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
   cmake --build build-task9-macos -j2 --target \
     core_app_identity_directory_test_certs core_app_identity_directory \
     core_app_identity_directory_test core_app test_core_app_net_client \
     test_core_app_identity_directory_store test_core_app_identity_directory_store_process \
     test_core_app_identity_directory_server test_break_identity_directory_wire \
     test_break_identity_directory_cache test_break_identity_directory_client \
     test_core_app_identity_remote test_core_app_net_transport \
     fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache
   ctest --test-dir build-task9-macos --output-on-failure --no-tests=error -j2 \
     -R '^(test_break_identity_directory_wire|test_break_identity_directory_cache|test_break_identity_directory_client|test_core_app_identity_directory_store|test_core_app_identity_directory_store_process|test_core_app_identity_directory_server|test_core_app_identity_remote|test_core_app_net_transport|test_core_app_network_identity_directory_remote|test_core_app_network_identity_directory_recovery)$'
   ./build-task9-macos/fuzz_break_identity_directory_wire --seed 97 --iterations 20000
   ./build-task9-macos/fuzz_break_identity_directory_cache --seed 97 --iterations 20000
   ```

   这些目标必须实际注册、构建和执行；零匹配或缺目标不是 PASS。
3. **Fedora 宿主目录方向**：Fedora 启动一个正式目录和 core A，macOS 启动 core B；两者使用各自 core 端口和逐设备 keyring。目录地址使用 Fedora 实际测试网卡 IPv4，临时服务证书的 `subjectAltName` 必须含该 `IP:<Fedora 测试地址>`，core 的 `--identity-directory-address` 使用该地址。设备分别连接本机 core，复现 remote 的 A/B/C/D 顺序：A 实例 B=0/C=1/A=2；B 实例 D=0/B=1/C=2，A initial=3、progress≥72、C 退出后 final=2。保存两端脱敏 trace、报告和退出码，比较非网络 trace 与各自离线运行。
4. **macOS 宿主目录方向**：停止并完整回收上述目录/core/设备后，在 macOS 以临时存储 `--initialize` 启动目录，Fedora 与 macOS 各运行 core 和独立设备；证书 SAN 改含 macOS 实际测试接口 IP。重复客户端偏好、revision、正常运行、目录停止期间 World 进度和恢复 FULL。随后优雅停止目录，以同一存储重启，再用真实 mTLS RESOLVE/FULL 验证记录仍在、revision 不重复增加。两个方向分别记账，不能只执行其一就写 Fedora↔macOS PASS。

### Windows 恢复后必须执行的原生步骤

先在 Windows 原生环境使用同一 Git archive 和既有 Snowflake/OpenSSL，不传本地凭据。Clang 示例沿用 CI 的 Ninja/headless 参数；MSVC 可换 `engine/toolchain-msvc.cmake`：

```powershell
cmake -S engine -B build-task9-win -G Ninja `
  -DCMAKE_C_COMPILER=clang -DCMAKE_BUILD_TYPE=Debug `
  -DBREAK_ENABLE_SNOWFLAKE=ON -DBREAK_ENABLE_CRYPTO=ON `
  -DCORE_APP_ENABLE_NETWORK=ON -DENGINE_VULKAN=OFF `
  -DSNOWFLAKE_SOURCE_DIR=<Windows 上既有钉版 Snowflake 路径>
cmake --build build-task9-win --parallel 2 --target break_net test_break_identity_directory_wire
ctest --test-dir build-task9-win --output-on-failure --no-tests=error `
  -R '^test_break_identity_directory_wire$'
```

`break_net` 原生构建必须实际包含 Win32 socket、cipher、cache 和 client 源；只构建 wire 不能称为客户端覆盖。当前 cache/client/server 的行为测试含 POSIX 服务夹具，不能把 Linux 结果或源码扫描写成 Windows runtime PASS。若相应 CTest 未注册，必须明确标 NOT RUN，而不是以 `--no-tests=error` 之外的方式掩盖。

随后在 Fedora 启动带实际测试接口 IP SAN 的 POSIX 目录，Windows 原生客户端用同一临时 CA/client 证书执行 mTLS bootstrap、已知/未知 RESOLVE、FULL、目录重启后的持久化与容量终态。应保存脱敏的协议状态、revision、hash 检查和进程退出码。Windows 不作为该目录的 durable server，也不从客户端成功推断服务端在 Windows 的 fsync/锁语义。

Fedora 的提交前完整 `ctest --test-dir build-aoi-net --output-on-failure -j2` 另取得 567 registered、563 执行通过、0 failed、4 个既有条件 skip、0 个意外 Not Run（448.00 秒）。这仍只属于本机 Linux 证据，不改变上表 macOS/Windows 的 NOT RUN 状态。


### 2026-12-03 Task 9 fix round 1：请求级证据补强（仅 Fedora）

远程目录 recovery 现已按每个测试目录进程的独立 journal 核对原始/重试 key+candidate，并要求 post-crash resolve_ok 的字节偏移早于 recovered；容量普通重启的初始 D RESOLVE 与重启后零 RESOLVE 合计恰为 1。正式目录不包含或接受该测试选项。两场景 2/2、cache fuzz seed 97/20000、相关回归 12/12 均通过。

这项补强仅提高前述 Fedora loopback 证据的请求级可信度。macOS 缺 `MACOS_HOST`、Windows SSH 退出 255 的阻塞和所有外部 NOT RUN 状态完全不变，未执行新的跨机器命令，也未形成 Windows 服务端强持久性声明。


### 2026-12-03 终审修复波次（仅 Fedora loopback）

`build-aoi-net` 新增 `test_core_app_network_identity_directory_concurrent`，沿用 `network;snowflake;core_app;identity_directory` 标签和 180 秒超时。remote、recovery、concurrent 与其他直接相关测试合计 15/15 通过；`test_core_app_target_contract`、`test_core_app_nm_symbol_missing`、`test_release_config_contract` 通过，缺工具负例 `test_core_app_nm_missing`、`test_core_app_nm_unsupported` 按条件 skip。

并发场景实际运行两个同时存活的正式 core_app 和独立目录，目录 mTLS、设备 TLS+AUTH v2 与 World 报告均执行；同一未知身份的本地 candidate 为 1/2，基线 revision 3 到最终 4 只增加一次，记录数从三条到四条且该身份唯一。正确运行中胜者为 1，两核最终报告均为 1；later-candidate-wins 变异运行中胜者为 2，分歧使客户端退出 1 且 CTest 失败。

本轮没有执行最终 full/sanitizer matrix，没有发起新的 macOS/Windows 或跨机器运行，也没有 CI 收据。前文这些平台的 NOT RUN/阻塞状态不变；真实 loopback 结果不能扩展为 Windows durable server 或远程平台结论。


### 2026-12-03 Task 10：最终本地矩阵、外部阻塞更正与 CI 待执行

本节只追加最终结果和当前阻塞，不改写上文 Task 9、终审修复或早期平台记录。产品验证对应 `5fb60ef1`；`f10a53b1` 是其后的 CI-only 提交。三个真实场景均为 Fedora 本机独立进程 loopback，不是物理跨机器证据。

#### 最终本地执行结果

| 验证组 | 实际结果 | 范围与精确说明 |
|---|---|---|
| 普通 focused | **16/16 PASS，0 FAIL，22.04 s** | store/store_process/server/wire/client/cache/transport/registry/adapter/session/TLS、两个 fuzz smoke 与 remote/recovery/concurrent |
| 普通完整 CTest | **568 registered；564 executed passed；0 failed；0 unexpected Not Run；452.15 s** | 四项条件 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过 |
| ASan+UBSan+leak focused | **13/13 PASS，0 FAIL，42.27 s** | 含全部三个真实进程场景；无 ASan、LeakSanitizer 或 UBSan 诊断 |
| ASan wire fuzz | `seed=97 iterations=20000 accepted=10405 rejected=9595` | 实际运行并退出 0 |
| ASan cache fuzz | `seed=97 iterations=20000 valid_full=60000 valid_resolve=50126 truncation=3334 wrong_epoch=6667 wrong_revision=3333 wrong_hash=3333 missing_record=3333 overlays_reduced=50126` | 实际运行并退出 0；独立参考模型逐项核对 |
| TSan focused | **10/10 PASS，0 FAIL，10.84 s** | 库级/non-Lua focused；无 ThreadSanitizer 诊断，不含真实 core_app/Lua 进程 |

普通构建仍出现既有 vendored Lua `loslib.c:174` 的 **六条** `tmpnam`/`mkstemp` 链接警告；它们不是新增 sanitizer 诊断，也没有被隐藏。全进程 **Fedora GCC 16/glibc 2.44 core_app/Lua TSan** 仍在 Lua longjmp CHECK 以 **66** 退出，该限制既不是 conditional skip 也不是 PASS，不能用上述 10/10 取代。

三项场景的精确断言保持为：remote 的 A initial 3/final 2、槽 3 至少 72 包、revision 3→4、B/C 首次候选不覆盖、existing-key candidate 3 返回原偏好 2，以及两个 core 的非网络 trace 与离线逐行相同；recovery 的 A/0 与 B/1 原请求和重试 journal 完全一致、revision 1/2 不重复推进、resolve_ok 位于 recovered 前、目录中断期间 World progress 严格增加，容量 1024 下 D/0 跨重启合计恰一条线上 RESOLVE 且重启后无新 pending/capacity 事件；concurrent 的两个 core 同时存活，同一 A 的 initial/candidate 为 1/2，revision 3→4 恰好一次、A 仅一条 durable 记录、两端 ready/progress 收敛到同一 first-commit-wins winner。运行中 rename-after-unknown 的 pending 不进入 RESOLVE/SNAPSHOT，只允许 identical-byte durable recommit；这是服务级 fault/state-machine 证据，不是物理断电证明。

#### macOS/Windows 当前阻塞更正（仍为 NOT RUN）

早期“`MACOS_HOST` 未设置”的记录是当时事实，保留不改。随后环境中 **`MACOS_IP`、`MACOS_USERNAME`、`MACOS_KEY` 均已存在**，执行者仅使用命令内 `MACOS_HOST="$MACOS_IP"` 映射，没有打印或写入任何环境值。两次 agent 有界尝试以及之后一次 controller 重试都退出 **255**，脱敏诊断均为：

```text
Connection closed by <redacted> port 22
```

失败发生在任何远端工具或验证命令执行之前，不能进一步声称认证、主机密钥或工具可用性已经通过。Windows 的后续有界检查也同样以 SSH **255/connection-closed** 结束。

因此，当前没有创建或传输远端 archive，没有远端 checkout/configure/build/test/fuzz，也没有启动远端目录/core/client 进程；两个物理 Fedora↔macOS 方向、macOS 原生、Windows 原生构建/wire/cache/client 和 Windows→POSIX 目录 mTLS 全部继续 **NOT RUN**。上文“macOS 可达时必须执行的完整步骤”和“Windows 恢复后必须执行的原生步骤”的完整命令原样保留，仍是通道恢复后的待执行清单；本节只更正当前 blocker，不把旧命令改写成已执行记录。

#### macOS CI 源覆盖与未运行门禁

`f10a53b109b2b673b3da4421d036bbb0350681dd` 只修改 `.github/workflows/ci.yml`：

- macOS Snowflake job 的显式构建清单共 **29 个目标**，新增目录证书、正式/测试目录程序、直接测试与两个 fuzz 目标，同时保留 `core_app`、测试客户端和 transport。
- 直接测试精确正则共 **24 项**，以 `ctest -N --no-tests=error`、`Total Tests: 24` 和 `0 tests failed out of 24` 锁定注册/通过门禁。
- 独立真实进程步骤精确选择 **remote、recovery、concurrent 3 项**，分别锁定注册数与通过数。
- `fuzz_break_identity_directory_wire` 和 `fuzz_break_identity_directory_cache` 各执行一次，命令参数均为 `--seed 97 --iterations 20000`。

RED 源合同曾缺 20 个标记；GREEN/YAML/diff 检查通过，独立 scoped source review 无 Critical/Important/Minor。该结论只证明 CI 配置覆盖，**没有实际 CI run ID 或结果**。本任务未推送；在推送并实际执行前，29 个目标构建、24+3 测试和两个 20,000 次 fuzz 的远端状态全部为 **PENDING，不是 PASS**。既有 Snowflake 访问门控不变，访问不可用时的 skip/UNAVAILABLE 同样不能计为测试通过。


### 2026-12-03：`b9e01021` 的 CI 收据、私有依赖门控与外部主机边界

本节所有 CI 收据均属于 `b9e0102142aec6435c0da75bf7c8e4d14a450bb7`，用于更新上一节在当时尚未取得 run/result 的记录；历史文字不改写。本次新的收据文档提交自身没有预写 run ID 或结果。

#### 主 CI 实际结果

[主 CI run 47095677874](https://github.com/konyka/break/actions/runs/47095677874) 的 head 为 `b9e01021`，状态 completed/success：**28 total jobs = 25 success + 3 conditional skipped，0 failure，0 cancelled**。

| 项目 | 实际结果与证据边界 |
|---|---|
| 三个条件 skip | `lane-gpu-runtime-windows-d3d12`；`lane: proton compatibility`（参考项）；Steam Deck / Linux Wayland real-GPU Vulkan benchmark。均不计为成功执行 |
| macOS native Metal | job `144215874770` success，仅其既有 Metal 范围 |
| macOS Cocoa+MoltenVK | job `144215874481` success，仅其既有 Cocoa/MoltenVK 范围 |
| Linux GCC TSan | job `144216289821` success，仅其既有 TSan 范围；不改变 Fedora core_app/Lua longjmp exit-66 的独立环境限制 |
| Linux GCC ASan+UBSan | job `144216289935` success，仅其既有 sanitizer 范围 |
| Windows Clang ASan / MinGW | jobs `144215874882` / `144215874568` success，仅各自既有构建与测试范围 |

这些成功 job 不能被合并解释为“所有平台都运行了新目录客户端测试”。目录协议/缓存/服务是否实际执行，必须逐 job 看其测试步骤；尤其下列 Snowflake job 没有执行新增目录覆盖。

#### macOS Snowflake 新覆盖：UNAVAILABLE，不是 PASS

主 CI 的 macOS Snowflake replication job `144215874406` 是 **job-level success only**。私有 Snowflake 访问门控不可用，以下步骤全部 skipped：

1. 钉版依赖 checkout 与安装；
2. configure 和 29 个目标的 build；
3. 精确 24 项 focused CTest；
4. remote、recovery、concurrent 三个身份真实进程门禁；
5. wire 与 cache 两个 `--seed 97 --iterations 20000` fuzz 命令。

只有 `Record unavailable dependency boundary` 步骤成功，证明不可用边界被如实记录。由此，`f10a53b1` 的 CI 覆盖配置已进入 `b9e01021`，但其目录构建、测试和 fuzz 的实际状态为 **UNAVAILABLE / not executed**；不得把 job success 写成 29 targets、24+3 tests 或 fuzz PASS。

#### 其他工作流实际结果

| 工作流 | run / job | 实际结果与不能扩展的结论 |
|---|---|---|
| windows-d3d12 | run `47095677601`，job `144215872538` | 在 `b9e01021` 上 completed/success；build、headless+contract、WARP floor/push-offset、Agility 与 artifact 步骤完成。未启用新的 Snowflake 身份客户端，不是 Windows 原生目录客户端证据 |
| proton-d3d12 | run `47097914134`，job `144223700332` | 在 `b9e01021` 上 completed/success；install、contract、receipt、upload 完成。仅兼容性证据，不是原生 D3D12 或目录客户端证明 |
| QUIC | run `47095677579`，job `144215873008` | 在 `b9e01021` 上 completed/success；私有 Snowflake 依赖不可用，四个 weak-network 场景 skipped，记 **UNAVAILABLE**，不记场景 PASS |

proton-d3d12 初次本地 `gh watch` 曾得到 API EOF，当时 run 仍为 in_progress；后续重试正常完成。这是本地 API 读取问题，不是 workflow failure，也不额外产生一次工作流结果。

#### 直接外部主机仍为 NOT RUN

macOS 与 Windows 最新脱敏 verbose 诊断一致：**TCP established，但远端 SSH banner 未到达；KEX/auth 未开始，未报告 host-key failure，随后 connection closed，rc=255**。没有发送凭据，没有创建/传输 archive，没有远端 build/test/fuzz 或目录/core/client 进程。

该诊断不能细分为认证失败或主机密钥失败，也不证明其中任何一项成功。物理 Fedora↔macOS 两方向与 Windows→POSIX 目录 mTLS 继续 **NOT RUN / pending**；前述完整待执行命令保持不变。主 CI、Windows、Proton 或 QUIC 的 job 结果均不替代这些直接主机验收。


### 2026-12-04：远程身份目录加固最终矩阵与外部边界

本节记录 `3456084a51fbb6a154a7b706068c950a5155974a` 的最终本地结果。它晚于前述 `b9e01021` CI 收据；旧 run ID 不属于本 hardening HEAD，也不能作为本轮通过证据。

#### 最终实际执行结果

| 验证组 | 实际结果 | 精确范围 |
|---|---|---|
| 普通 focused | **16/16 PASS，0 FAIL，36.64 s** | store/store_process/server/wire/client/cache/transport/registry/adapter/session/TLS、两个 fuzz smoke 与 remote/recovery/concurrent |
| 普通完整 CTest | **568 registered；564 executed passed；0 failed；0 unexpected Not Run；462.16 s** | 四个条件 skip 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过 |
| ASan+UBSan+leak focused | **15/15 PASS，0 FAIL，64.01 s** | 含三个真实进程场景及两个 fuzz smoke；无 ASan、LeakSanitizer、UBSan 诊断 |
| ASan wire fuzz | `seed=97 iterations=20000 accepted=10405 rejected=9595 zero_epoch_coverage=5` | 五种状态的零 epoch 响应均有确定性拒绝/model-agreement，非零 epoch 正控制保留 |
| ASan cache fuzz | `seed=97 iterations=20000 valid_full=63243 valid_resolve=69871 post_base_resolve=20000 changed_preference=20000 truncation=3334 wrong_epoch=6667 wrong_revision=3333 wrong_hash=3333 missing_record=3333 overlays_reduced=69871` | 非空 base RESOLVE 与同键改偏好均实际覆盖，拒绝时 cache/reference 不变 |
| TSan focused | **10/10 PASS，0 FAIL，9.43 s** | 库级/non-Lua focused；无 ThreadSanitizer 诊断，不含真实 core_app/Lua 进程 |

既有 Lua `tmpnam`/`mkstemp` 链接警告仍按原问题单独记录，不伪装为 sanitizer 结果。Fedora GCC 16/glibc 2.44 全进程 core_app/Lua TSan 仍在 Lua longjmp CHECK 以 **66** 退出；该限制既不是 skip 也不是 PASS，不能由上述 TSan 10/10 替代。

#### 中间 ASan RED 与最终 supersede 关系

第一次最终 ASan focused 实际停在 **14/15**，失败项为 concurrent：旧夹具在启动 C、D 后才等待 ready，实际认证顺序产生 **D=0、C=1**，使固定 expected C=0 失败。explicit ASan fuzz 与 TSan 因 pipeline 停止而未在该轮启动。这是测试进程启动顺序竞态，不是生产偏好冲突。

`3456084a` 要求 C 完整 ready=0 后才启动 D=1；concurrent-only 的有界 **40000 帧**保证后续断言完成后自然最终 trace/shutdown，不改变其他场景的 10000 帧。两个 core 同时存活、同时发起同一 A 的 candidate 1/2 竞争、revision 3→4 恰好一次、唯一 durable A、双方 winner/progress 收敛等断言均保留。普通与 ASan concurrent 各连续 3/3，独立评审 clean。上述最终矩阵取代当前交付状态中的中间 RED，但不删除或改写该失败历史。

#### 物理主机与新 hardening HEAD 的 CI

用户确认两台物理主机当前不可用；本轮 **没有继续 SSH retry loop**，也没有新的远端 archive/build/test/process。以下项目保持 **NOT RUN**，不是 waiver 或 PASS：

- 两个物理 Fedora↔macOS 方向；
- macOS 原生 focused 与显式 fuzz；
- Windows 原生目录客户端构建/运行；
- Windows→POSIX 目录 mTLS。

推送前，`3456084a` 及后续文档提交的实际 CI 均为 **PENDING，尚无 run ID**。此前 `b9e01021` 的主 CI、Windows、Proton、QUIC 结果只作历史证据；后续收据追加只能使用新提交的实际运行结果，不得预写成功。服务发现、replicas/failover、leases/fencing、历史 reclamation、跨实例状态 handoff、客户端物理预测和 Windows durable server 仍不属于本切片。


### 2026-12-04：`301e1cc7` 加固 CI 收据与仍未执行项

本节只记录 head 为 `301e1cc713ac3409f887dff1ec835c7de4772eb2` 的新实际结果。它们不是较早 `b9e01021`/`0a74d975` 阶段的收据，也不属于本次新收据文档提交自身；后者的 CI 不预写。

#### 主 CI 与目录 Snowflake 门控

[主 CI run 47162336137](https://github.com/konyka/break/actions/runs/47162336137) 为 completed/success：**28 total jobs = 25 success + 3 conditional skipped，0 failure，0 cancelled**。它包含并通过了当前源码的既有测试范围，但主 run 总成功不等于所有 job 都启用了 Snowflake 目录测试。

| 项目 | 实际结果与证据边界 |
|---|---|
| 三个条件 skip | `lane-gpu-runtime-windows-d3d12`；`lane: proton compatibility`（参考项）；Steam Deck / Linux Wayland real-GPU Vulkan benchmark。均不计为成功执行 |
| macOS Snowflake replication | job `144452969593` 仅 job-level success；私有依赖不可用，所有目录构建/测试/fuzz 步骤 skipped |
| windows-d3d12 | run `47162336083`、job `144452969978` completed/success；build、headless+contract、WARP floor/push-offset、Agility、artifact 全部完成，但不属于 Snowflake 目录客户端范围 |
| proton-d3d12 | run `47166323246`、job `144467284119` completed/success；install、contract、receipt、upload 完成，仅兼容性证据 |
| QUIC | 本提交未改变其 path filters，**not applicable / not triggered**；不是 run result，不复用上一阶段 QUIC run |

macOS Snowflake job 中，钉版依赖 checkout、install、configure、29 个目标 build、24 项 focused、三个真实身份场景和 wire/cache 两项 fuzz 均未执行；只有 `Record unavailable dependency boundary` 成功。因此新增覆盖配置的实际状态继续为 **UNAVAILABLE / not executed**，不得把 job success 写成 29 targets、24+3 tests 或 fuzz PASS。

#### 直接外部平台保持 NOT RUN

用户确认两台物理主机当前不可用，本次收据 follow-up **没有进一步 SSH 重试**，也没有新的远端 archive、build、test 或进程。以下项目保持 **NOT RUN**，不视为 waived 或 passed：

- 两个物理 Fedora↔macOS 方向；
- macOS 原生 focused 与 fuzz；
- Windows 原生目录客户端；
- Windows→POSIX 目录 mTLS。

主 CI、Windows 和 Proton 成功只覆盖各自既有范围，QUIC 未触发不产生新场景证据。任何后续收据都必须使用对应新提交的实际 run，不能沿用本节 ID 或预写结果。

### 2026-12-04：packer / verify_pak 工具 PAL 本地最终验收

源码 BASE 为 `87d921730c1a658682894f9a80697f1c3bc49313`（`resource-tools-pal` 已同步 master）；实现提交为 `ff0b3d10`、`b6fa28d2`、`67f509f5`、`3bba0875`、`1cb427a7`、`7ddcac43`。本节只是本地验收收据，不预写后续文档提交或远端 CI 结果。

| 通道 | 实际结果 | 边界 |
|---|---|---|
| Linux normal focused | **4/4 PASS**，0 FAIL、0 SKIP，0.23 s | PAL、walker、roundtrip、write_failure；直接 PAL 20/20、walker 5/5 |
| Linux Clang ASan focused | **4/4 PASS**，0 FAIL、0 SKIP，0.29 s | `detect_leaks=1:halt_on_error=1`，无 ASan/LSan 报告 |
| Linux Clang UBSan focused | **4/4 PASS**，0 FAIL、0 SKIP，0.24 s | `halt_on_error=1:print_stacktrace=1`，无 UBSan 报告 |
| Linux normal 完整排除矩阵 | **502 registered；489 selected；485 PASS；4 SKIP；0 FAIL；0 unexpected Not Run**，147.67 s | 完整 engine 构建成功；四个既有条件 skip 为 D3D12 依赖门和三个 Core App NM 能力合同 |
| 九项源码变异 | **9/9 被对应运行时测试捕获**，全部逐字恢复并 GREEN | 非编译 RED；源 SHA-256/Git blob 与变异前一致，无变异提交 |
| 原生 Windows W1–W4 | **NOT RUN** | 本机无 native Windows/MinGW/Wine；MSVC `/W4 /WX`、Clang ASan、MinGW、junction、文件链接权限和 Win32 PAL/walker 待控制器 CI |
| ARM64 QEMU | 本 Task 5 **NOT RUN** | `TOOL_RUNNER`、ARM 构建清单及 QEMU roundtrip 选择原样保留；不将既有路径或历史收据写成本轮新 PASS |

完整构建只有既有 vendored Lua `tmpnam` 链接警告。上述结果不覆盖被排除的 graphics/fuzz/gpu/audio_device，也不构成 macOS、真实 QNX 或物理设备证据。

**未动态覆盖 4GiB 总偏移。** 小文件 roundtrip、1 MiB atomic-writer 和 RLIMIT_FSIZE 写失败均未让 PAK 累计数据偏移超过 `0xFFFFFFFF`；`packer.c` 的 u64 guard 仅经代码审阅。另一个独立后续限制是 OPEN/ENUM/stat 的进一步 fail-closed：packer 仍可能静默跳过目录 OPEN/ENUM、路径分类或大小查询失败，verify 的 ENUM/分类失败仍不传播。本轮没有把这些历史策略收紧伪写成完成，也不能在未来删除 `feat/platform-abstraction` 时丢失该后续项。原生 Windows CI、merge/push 与分支退役均由控制器继续执行。

### 2026-12-04：工具 PAL 最终总审唯一 fix wave

源码 BASE 为 `5196aa1575a366374eb13e780eef27cf64cb6583`。Win32 `platform_file_size` 从链接自身属性查询改为 target-handle 查询，原生文件链接测试固定两个 12-byte 目标并增加同长度 content-mismatch 负向；`platform_path_kind`、FindNext 动态覆盖及 0600/唯一临时名文档边界同步修正。

| 通道 | 实际结果 | 证据边界 |
|---|---|---|
| Linux normal focused | **4/4 PASS**，0.23 s | PAL、walker、roundtrip、write_failure |
| Linux Clang ASan focused | **4/4 PASS**，0.30 s | `detect_leaks=1:halt_on_error=1`，无 ASan/LSan 报告 |
| Linux Clang UBSan focused | **4/4 PASS**，0.23 s | `halt_on_error=1:print_stacktrace=1`，无 UBSan 报告 |
| Zig 0.16.0 Windows compile | 四个真实 PAL/测试/工具源以 `-Wall -Wextra -Werror` 编译通过 | `x86_64-windows-gnu`；只检查编译和 API 类型，不是 Windows 运行 |
| POSIX 宿主语义模拟 | size-0 `file_link` 共同假绿被新 12-byte 断言捕获；恢复后含 content-mismatch 负向的脚本 GREEN | 只证明测试敏感性，不是旧/新 Win32 动态结果 |
| 原生 Windows | **NOT RUN** | 等控制器手动 CI；junction、文件链接、dangling、权限 SKIP、MSVC/MinGW、FindNext 动态故障注入均不得由上述结果替代 |

## 2026-12-06：身份目录测试证书有效期

identity-directory 测试证书现在 30 天有效，每次构建都会检查一次，48 小时内过期就自动重新生成。复用多日的本地构建树不会再因证书过期出现 TLS 用例失败，CI 的全新构建不受影响。macOS 本机：Metal 512/512、MoltenVK 517/517、Snowflake 560/560。

## 2026-12-26：Windows 原失败项调查与设备丢失错误处理

实现提交 `d973b429`。此前 `OpenClipboard`、两个 core_app Vulkan、FS6 present 和 swapchain bench 的失败已逐项复核。descriptor pool 旧容量与修复容量的单变量对照均通过原 Vulkan 用例，因此容量不是本轮故障的已证实原因。失败时段的 4 条 `nvlddmkm` 事件 153 只证明驱动报错，GPU 首次报错的硬件/驱动根因仍未确定。

`test_rhi_vk_device_lost` 在真实 Vulkan 上先复现 present 未锁存、lost-device idle 误成功以及销毁额外等待/reset，再由实现修复转为通过；原始 Vulkan 返回码现在可见，丢失后的阻塞等待和 command reset 被跳过，资源继续释放。独立代码评审为 Tasks 1–2 Ready to merge，无 Critical/Important/Minor。首次全量中的两个 archive 失败来自新测试源尚未进入 HEAD 的不完整快照，提交后已复验，未修改契约绕过检查。

剪贴板在 ToDesk 进程仍运行时以 `--repeat until-fail:5` 连续通过；旧的固定进程归因已改为 §4.6 的 Win32 错误与同步状态诊断，真实系统剪贴板断言保留。

| 配置 | 实际结果 | 说明 |
|---|---|---|
| MSVC Debug / OpenGL | **578 项 = 570 PASS + 8 条件 SKIP + 0 FAIL（1424.64 秒）** | 串行构建、完整 CTest；两个 archive 契约分别 136.02 秒、481.54 秒；包含 Win32 剪贴板与 OpenGL core_app |
| Clang Debug / Vulkan | **553 项 = 546 PASS + 7 条件 SKIP + 0 FAIL（742.37 秒）** | 提交后完整构建、CTest；`test_vulkan`（含 FS6）、两个 core_app Vulkan、swapchain bench、新设备丢失故障注入和 Win32 剪贴板全部通过 |
| MinGW GCC Debug / OpenGL | **583 项 = 577 PASS + 6 条件 SKIP + 0 FAIL（1373.38 秒）** | 串行构建、完整 CTest；包含 Win32 剪贴板、OpenGL core_app、两个 archive 契约和 32 项 fuzz smoke |
| 根项目 / Clang Ninja | `test_framework_runtime_build_contract` **1/1 PASS（83.41 秒）** | 新建 `build-framework-contract` 配置并实际构建、运行，不以根目录未配置时的 No tests 充当通过 |
| 合并 `9487a0da` 后的增量（merge `3f708c49`） | Clang、MSVC、MinGW 受影响交集各 **14/14 PASS**；根契约 **1/1（79.32 秒）**；原 Vulkan/Win32 场景 **7/7（21.92 秒）** | 覆盖 Aspect、网络生命周期、路径变更、原 GPU 失败与新设备丢失回归。`test_break_net_adapter` 因 `BREAK_ENABLE_SNOWFLAKE=OFF` 未注册；`test_fork_deadline`、`test_mypal_screen_ipc` 是 POSIX 专用，未把这些未执行项计为通过 |

## 2026-12-27：`3afd88ef` Windows 增量复核

从 `61dc2084` 快进同步 45 个提交至 `3afd88efea7c08318eb6f29b87b8343a0797aa76`，所有远程分支均已 fetch。改动审查范围为武器/弹丸射程、Aspect 基线和跨 Store 状态，以及对应测试。

| 验证 | 实际结果 |
|---|---|
| Clang 受影响构建与测试 | **9/9 PASS**：武器、战斗、弹丸、Aspect、core_app 网络、公开 C++ API、状态文档 |
| MSVC 受影响构建与测试 | **9/9 PASS**，同上；覆盖新增武器描述字段的初始化兼容性 |
| MinGW 受影响构建与测试 | **9/9 PASS**，同上；无新的 GCC 编译或路径错误 |
| Clang/Vulkan 完整 CTest | **553 项 = 546 PASS + 7 条件 SKIP + 0 FAIL（630.11 秒）**；含 Vulkan FS6、core_app、swapchain bench 和设备丢失回归 |
| 根框架构建契约 | **1/1 PASS（56.22 秒）** |

`test_break_combat_session`、`test_core_app_net_transport`、`test_core_app_network_remote_aspect_level` 因本机 `BREAK_ENABLE_SNOWFLAKE=OFF` 未注册，不将这些真实会话场景计为通过。

基线主 CI [run 51974046995](https://github.com/konyka/break/actions/runs/51974046995) 为 **22 success + 3 skipped + 3 cancelled + 0 failure**。取消项为 macOS Redis、macOS Cocoa+MoltenVK、iOS Simulator，均 `steps=[]`，未进入编译或测试。Windows D3D12 [run 51974046975](https://github.com/konyka/break/actions/runs/51974046975) 和 Proton [run 51976560275](https://github.com/konyka/break/actions/runs/51976560275) 均成功。本记录提交后的工作流结果以实际执行状态为准。

## 2026-12-29：`cecbf116` Windows 动画与交互复核

从 `f21425d3` 快进同步 124 个提交至 `cecbf1169cc498e4c2a9eef8a22e6733f66bcb4a`，所有远程分支均已 fetch。改动审查范围为动画分层与过渡、255 关节蒙皮、车辆交互、core_app 自动开火和对应测试。

| 验证 | 实际结果 |
|---|---|
| Clang 受影响构建与测试 | **18/18 PASS**：动画、蒙皮、车辆、core_app、公开 API 与真实 Vulkan；包含动画过渡和 255 关节检查 |
| MSVC 受影响构建与测试 | **17/17 PASS**：相同 Windows 可执行交集，含 OpenGL；`test_rhi_vk_device_lost` 不适用于此配置 |
| MinGW 受影响构建与测试 | **17/17 PASS**：相同 Windows 可执行交集，含 OpenGL；未发现新的 GCC 编译错误 |
| D3D12 WARP | `test_d3d12_warp_runtime` **1/1 PASS（29.83 秒）**；蒙皮 HLSL 编译与运行通过 |
| Clang/Vulkan 完整 CTest | **553 项 = 546 PASS + 7 条件 SKIP + 0 FAIL（1275.94 秒）** |
| 根框架构建契约 | **1/1 PASS（124.38 秒）** |

`test_break_combat_session`、`test_core_app_net_transport`、`test_core_app_network_remote_auto_fire`、`test_core_app_network_remote_vehicle_view` 因本机 `BREAK_ENABLE_SNOWFLAKE=OFF` 未注册，不将这些真实网络会话场景计为通过。

基线主 CI [run 52296203876](https://github.com/konyka/break/actions/runs/52296203876) 为 **21 success + 3 skipped + 4 cancelled + 0 failure**。取消项为 macOS Redis、macOS Cocoa+MoltenVK、macOS native Metal、iOS Simulator，均 `steps=[]`，未进入编译或测试。Windows D3D12 [run 52296203880](https://github.com/konyka/break/actions/runs/52296203880) 和 Proton [run 52298808777](https://github.com/konyka/break/actions/runs/52298808777) 均成功。本记录提交后的工作流结果以实际执行状态为准。

## 2026-12-29：Linux Release CI 时限修正

主 CI [run 52458685650](https://github.com/konyka/break/actions/runs/52458685650) 的 Linux Release 作业 `162282490759` 在完整 headless 测试仍推进时被 20 分钟作业上限取消，日志已到 540/568 且未显示断言失败。checkout 用时约 8 分 27 秒；相同产品源码的此前成功作业 `161731953438` 总耗时约 9 分 49 秒，其中 checkout 约 5 秒、测试约 6 分 30 秒。慢 checkout 与正常构建、测试波动共同耗尽了原时间预算。

`.github/workflows/ci.yml:46` 的 `lane-headless-linux-clang` 时限由 **20 调整为 30 分钟**，提交 `2b1f41d1`。Configure、Build、测试选择、失败重跑、证据收据和上传流程均保持原样。本地 `test_ci_execution_semantics`、`test_status_ledger` 均通过。

新主 CI [run 52463278372](https://github.com/konyka/break/actions/runs/52463278372) 中，Linux Release 从 06:19:33 到 06:31:38 完成，约 **12 分 05 秒**；Configure、Build、完整 headless CTest、证据生成及上传全部成功。该 run 总计 **23 success + 3 skipped + 2 cancelled + 0 failure**，取消项为 macOS Cocoa+MoltenVK 和 macOS Snowflake replication，均 `steps=[]`，未进入编译或测试。Windows D3D12 [run 52463277987](https://github.com/konyka/break/actions/runs/52463277987) 和 Proton [run 52465231214](https://github.com/konyka/break/actions/runs/52465231214) 均成功。本收据文档提交自身的工作流不循环追加。
