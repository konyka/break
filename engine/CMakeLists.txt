cmake_minimum_required(VERSION 3.20)
# VERSION 语义（Task 9 semver 规则，docs/rhi_rollback_runbook.md §5）：
#   major = 破坏性变更（2.0.0 移除 Linux X11 支持；OpenGL 继续保留）；
#   minor = 新后端/新能力；patch = 修复。版本唯一来源本 project() VERSION；
#   tag 名 v<x.y.z> 与之严格相等（契约测试比对；tag 由 maintainer 发布时创建）。
project(PureCEngine VERSION 2.0.0 LANGUAGES C CXX)
# Dual-language policy: engine code is C11; C++ TUs (tests, wrappers, the
# Windows-only DLSS adapter) build as C++20. Public C API headers must stay
# C++20-consumable (extern "C" guards); test_public_api_cpp20 pins this.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Physics, its math, and projectile threshold/length calculations must not
# fuse a*b+c into FMA: Clang (AppleClang included) contracts by default and
# GCC does in GNU mode, which changes the last bits on FMA-capable targets and
# broke the cross-architecture physics hashes pinned by test_physics_replay
# (and the animation blending hashes pinned by test_animation). A source
# property applies to every target that compiles these files (the engine
# library and each test). test_math.c pins math_atan2f bits, and the inline
# function takes the flags of the file that includes it, so it is listed too.
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    file(GLOB _break_fp_exact_sources CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/src/physics/*.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/math/*.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/animation/animation.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/animation/skeleton.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/movie/movie_spline.c
        ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/break_kernel_projectile.c
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_math.c
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_animation.c
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_kernel_projectile.c)
    set_property(SOURCE ${_break_fp_exact_sources}
        APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

# Platform detection
option(ENGINE_ENABLE_WAYLAND "Enable native Wayland support (Linux only)" ON)
option(ENGINE_ENABLE_IPO "Enable interprocedural optimization for Release builds when supported" ON)
option(RULE_ENGINE_ENABLE_C11_PARALLEL "Enable the optional C11 rule match executor" OFF)
option(RULE_ENGINE_ENABLE_REDIS "Enable native Redis state provider (requires hiredis and a controlled integration service)" OFF)
# MYUI_PAL option anchor
set(MYUI_PAL "dummy" CACHE STRING
    "myui PAL port: dummy | wayland | win32 | cocoa | screen")
set_property(CACHE MYUI_PAL PROPERTY STRINGS dummy wayland win32 cocoa screen)
set(MYUI_PAL_VALID_VALUES dummy wayland win32 cocoa screen)
if(MYUI_PAL STREQUAL "x11")
    message(FATAL_ERROR "X11 support was removed; use native Wayland")
endif()
if(NOT MYUI_PAL IN_LIST MYUI_PAL_VALID_VALUES)
    message(FATAL_ERROR
        "Unsupported MYUI_PAL='${MYUI_PAL}'; expected dummy, wayland, win32, cocoa, or screen")
endif()
if(MYUI_PAL STREQUAL "win32" AND NOT WIN32)
    message(FATAL_ERROR "MYUI_PAL=win32 requires a Windows host")
endif()
if(MYUI_PAL STREQUAL "cocoa" AND NOT APPLE)
    message(FATAL_ERROR "MYUI_PAL=cocoa requires an Apple host")
endif()
if(MYUI_PAL STREQUAL "wayland" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "MYUI_PAL=wayland requires a Linux/Wayland target")
endif()
if(MYUI_PAL STREQUAL "screen" AND NOT CMAKE_SYSTEM_NAME STREQUAL "QNX")
    message(FATAL_ERROR "MYUI_PAL=screen requires QNX Screen")
endif()

set(RULE_ENGINE_REDIS_SOURCE_DIR "" CACHE PATH
    "Redis source tree or hiredis source directory used to build the native client")
option(ENGINE_ANDROID_NATIVE_WINDOW "Compile Android Vulkan support for supplied ANativeWindow handles" OFF)
# myui integration options
option(MYUI_FONT_STB "TrueType fonts via stb_truetype" ON)
option(MYUI_FONT_FREETYPE "Hinted fonts via FreeType when available" ON)
option(MYUI_IMAGE_STB "Image decode via stb_image" ON)
option(MYUI_UI_YAML "YAML UI loader" ON)
option(MYUI_BIDI "BiDi reorder + Arabic shaping via vendored SheenBidi" ON)
option(MYUI_HARFBUZZ "Optional OpenType shaping through HarfBuzz + FreeType" ON)
option(MYUI_GLES2 "Enable the reusable myui GLES2 backend when available" ON)
option(MYUI_GL_DESKTOP "Enable the reusable myui desktop OpenGL backend when available" ON)
option(MYUI_VULKAN "Enable the reusable myui Vulkan backend when available" OFF)
# QNX Screen window layer: compiled when the QNX SDP target provides
# screen.h + libscreen (window_screen.c); otherwise the platform layer
# stays the fail-closed window_mobile.c path.
option(ENGINE_QNX_SCREEN "Compile the QNX Screen window layer when the SDP provides it" ON)
option(ENGINE_BUILD_TESTS "Build unit tests" ON)
option(ENGINE_BUILD_FUZZ_SMOKE
    "Register deterministic fuzz smoke tests (requires explicit fuzz targets)" OFF)
option(ENGINE_BUILD_LIBFUZZER
    "Build coverage-guided libFuzzer targets (Clang only, requires ENGINE_BUILD_FUZZ_SMOKE)" OFF)
option(BREAK_ENABLE_SNOWFLAKE
    "Enable the Snowflake-backed C11 Break network adapter" OFF)
set(SNOWFLAKE_SOURCE_DIR "" CACHE PATH
    "Snowflake source tree required by the Break network adapter")
option(BREAK_ENABLE_CRYPTO
    "Enable the break_crypto OpenSSL EVP wrapper library (Stage 5)" ON)
option(BREAK_ENABLE_QUIC
    "Enable break_net_quic over Snowflake's vendored ngtcp2 adapter; requires BREAK_ENABLE_SNOWFLAKE=ON, BREAK_ENABLE_CRYPTO=ON and OpenSSL >= 3.5 (QUIC TLS seam). POSIX-only v1. See docs/design/quic_transport.md" OFF)
option(BREAK_ENABLE_CRASH
    "Enable the break_crash crash-record/spool library (Stage 5 Phase C)" ON)
set(ENGINE_RHI_BACKEND "auto" CACHE STRING
    "RHI backend selection: auto | opengl | vulkan | metal | d3d12")
set_property(CACHE ENGINE_RHI_BACKEND PROPERTY STRINGS auto opengl vulkan metal d3d12)
# Task 8: D3D12 debug layer + GPU-based validation switch. Default ON for
# Debug builds so a fresh -DCMAKE_BUILD_TYPE=Debug configure gets validation;
# the cached value sticks afterwards, so -DENGINE_D3D12_DEBUG=OFF overrides
# explicitly. Release defaults OFF (zero debug-layer overhead).
if(WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT DEFINED ENGINE_D3D12_DEBUG)
    set(_engine_d3d12_debug_default ON)
else()
    set(_engine_d3d12_debug_default OFF)
endif()
option(ENGINE_D3D12_DEBUG
    "D3D12 debug layer + GPU-based validation (default ON in Debug)"
    ${_engine_d3d12_debug_default})
set(STREAMLINE_ROOT "" CACHE PATH
    "Optional Streamline SDK root; enables the Windows C++ DLSS adapter")

if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    set(ENGINE_PLATFORM "android")
elseif(CMAKE_SYSTEM_NAME STREQUAL "OHOS")
    set(ENGINE_PLATFORM "harmonyos")
elseif(CMAKE_SYSTEM_NAME STREQUAL "QNX")
    set(ENGINE_PLATFORM "qnx")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    if(APPLE)
        if(CMAKE_OSX_SYSROOT MATCHES "iphone")
            set(ENGINE_PLATFORM "ios")
        else()
            set(ENGINE_PLATFORM "macos")
        endif()
    else()
        if(NOT ENGINE_ENABLE_WAYLAND OR MYUI_PAL STREQUAL "x11")
            message(FATAL_ERROR "X11 support was removed; use native Wayland")
        endif()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(WAYLAND REQUIRED wayland-client wayland-egl wayland-cursor)
        pkg_check_modules(XKB REQUIRED xkbcommon)
        find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
        set(ENGINE_PLATFORM "linux")
    endif()
elseif(WIN32)
    set(ENGINE_PLATFORM "windows")
endif()

if(NOT ENGINE_PLATFORM)
    message(FATAL_ERROR
        "Unsupported target platform: configure with a supported Linux, Windows, macOS, iOS, Android, or OHOS toolchain")
endif()

# net_loop backend: platform-optimal event notification mechanism.
#   macOS   -> kqueue        (net_loop_kqueue.c)
#   Linux   -> epoll         (net_loop_epoll.c), or io_uring when
#               ENGINE_NET_IOURING=ON (net_loop_iouring.c, experimental)
#   Windows -> IOCP          (net_loop_iocp.c)
#   QNX     -> poll          (net_loop_poll.c) — Neutrino has no epoll/kqueue
option(ENGINE_NET_IOURING "Use io_uring net_loop backend on Linux (experimental)" OFF)
if(ENGINE_PLATFORM STREQUAL "macos" OR ENGINE_PLATFORM STREQUAL "ios")
    set(NET_LOOP_BACKEND_SRC src/network/net_loop_kqueue.c)
elseif(ENGINE_PLATFORM STREQUAL "windows")
    set(NET_LOOP_BACKEND_SRC src/network/net_loop_iocp.c)
elseif(ENGINE_PLATFORM STREQUAL "qnx")
    set(NET_LOOP_BACKEND_SRC src/network/net_loop_poll.c)
elseif(ENGINE_PLATFORM STREQUAL "android" OR ENGINE_PLATFORM STREQUAL "harmonyos")
    set(NET_LOOP_BACKEND_SRC src/network/net_loop_epoll.c)
elseif(ENGINE_NET_IOURING)
    set(NET_LOOP_BACKEND_SRC src/network/net_loop_iouring.c)
else()
    set(NET_LOOP_BACKEND_SRC src/network/net_loop_epoll.c)
endif()

# QNX keeps the socket API in libsocket; glibc/macOS hosts used for
# QNX-simulated verification have it in libc, so probe instead of assuming.
if(ENGINE_PLATFORM STREQUAL "qnx")
    include(CheckLibraryExists)
    check_library_exists(socket socket "" ENGINE_HAVE_LIBSOCKET)
endif()

# Tests that read repository sources/assets bake TEST_SOURCE_ROOT at compile
# time. Cross deployments (QNX target) copy the tree to the target and
# override this with the on-target path.
set(ENGINE_TEST_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH
    "Root used by TEST_SOURCE_ROOT in tests that read repo sources/assets")

# === Compiler flags ===
if(MSVC)
    # MSVC-compatible frontends require C mode for this C-only project.
    add_compile_options(/W4 /WX /utf-8 $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        add_compile_options(/experimental:c11atomics)
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
        add_compile_options(/TC)
    endif()
elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
    # Clang in GNU mode.
    add_compile_options(-Wall -Wextra -Werror -pedantic)
    # Clang does not produce format-truncation warnings; no special handling needed.
elseif(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    # GCC
    add_compile_options(-Wall -Wextra -Werror -pedantic)
    # GCC version-specific flags
    if(CMAKE_C_COMPILER_VERSION VERSION_GREATER_EQUAL "7.0")
        # GCC 7+ warnings are governed by -Werror; no extra suppression here.
    endif()
else()
    message(WARNING "Unknown C compiler: ${CMAKE_C_COMPILER_ID}, applying minimal flags")
    add_compile_options(-Wall)
endif()

if(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang" AND
   NOT CMAKE_MSVC_RUNTIME_LIBRARY)
    # The Windows Clang toolchain is commonly installed without the Visual
    # Studio Debug CRT. Use the redistributable CRT for Debug too: otherwise
    # CMake emits --dependent-lib=msvcrtd and every test requires
    # VCRUNTIME140D.dll, which is not part of the OS or LLVM installation.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()

if(WIN32)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

# The MSVC STL refuses Clang releases older than the one it was tested with
# (STL1000). Hosted Windows runners ship a newer Visual Studio than LLVM, so
# the C++ TUs opt into the STL's documented escape hatch.
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_definitions(
        $<$<COMPILE_LANGUAGE:CXX>:_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH>)
endif()

# Sanitizers
option(ENGINE_USE_ASAN "Enable AddressSanitizer" OFF)
option(ENGINE_USE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(ENGINE_USE_TSAN "Enable ThreadSanitizer" OFF)
# ENGINE_RHI_BACKEND=auto defaults to Vulkan on Linux and Windows (maintainer
# decision 2026-10-26). The legacy ENGINE_VULKAN switch only counts as an
# explicit user choice when its cache entry predates this file's own default;
# ENGINE_VULKAN_DEFAULTED marks trees whose entry was created by the option()
# below, so a plain reconfigure keeps following the default.
if(DEFINED CACHE{ENGINE_VULKAN} AND NOT ENGINE_VULKAN_DEFAULTED)
    set(_engine_vulkan_user_choice TRUE)
else()
    set(_engine_vulkan_user_choice FALSE)
endif()
option(ENGINE_VULKAN "Use Vulkan backend instead of OpenGL" OFF)
if(NOT _engine_vulkan_user_choice)
    set(ENGINE_VULKAN_DEFAULTED ON CACHE INTERNAL
        "ENGINE_VULKAN cache entry was created by the build default, not the user")
endif()
if(ENGINE_RHI_BACKEND STREQUAL "auto" AND NOT ENGINE_VULKAN AND
   NOT _engine_vulkan_user_choice AND
   (ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "windows"))
    # Same probes (and VULKAN_SDK hints) as the hard requirement further down,
    # so the default and the later REQUIRED checks cannot disagree.
    find_package(Vulkan QUIET)
    find_library(SHADERC_LIB NAMES shaderc_shared shaderc
        HINTS "$ENV{VULKAN_SDK}/Lib" "$ENV{VULKAN_SDK}/lib")
    find_path(SHADERC_INCLUDE_DIR NAMES shaderc/shaderc.h
        HINTS "$ENV{VULKAN_SDK}/Include" "$ENV{VULKAN_SDK}/include")
    if(Vulkan_FOUND AND SHADERC_LIB AND SHADERC_INCLUDE_DIR)
        # Normal variable, not a cache write: a later reconfigure on a host
        # that lost the Vulkan packages falls back instead of failing on a
        # stale cached ON.
        set(ENGINE_VULKAN ON)
        # Runtime fallback (docs/design/rhi_runtime_backend.md): the auto
        # Vulkan build also links OpenGL as the last-resort backend and picks
        # one at device creation. ENGINE_RHI_MULTI_BACKEND=OFF opts out.
        if(NOT DEFINED ENGINE_RHI_MULTI_BACKEND OR ENGINE_RHI_MULTI_BACKEND)
            set(_engine_rhi_multi_backend ON)
        endif()
    else()
        message(WARNING
            "ENGINE_RHI_BACKEND=auto: Vulkan development files not found "
            "(need the Vulkan loader/headers and shaderc); falling back to OpenGL, "
            "the last-resort backend. Install them (e.g. libvulkan-dev libshaderc-dev) "
            "to get the Vulkan default, pass -DENGINE_RHI_BACKEND=vulkan to make "
            "missing Vulkan an error, or -DENGINE_RHI_BACKEND=opengl to choose OpenGL.")
    endif()
endif()
if(NOT ENGINE_RHI_BACKEND STREQUAL "auto" AND
   NOT ENGINE_RHI_BACKEND STREQUAL "opengl" AND
   NOT ENGINE_RHI_BACKEND STREQUAL "vulkan" AND
   NOT ENGINE_RHI_BACKEND STREQUAL "metal" AND
   NOT ENGINE_RHI_BACKEND STREQUAL "d3d12")
    message(FATAL_ERROR
        "ENGINE_RHI_BACKEND must be auto, opengl, vulkan, metal, or d3d12")
endif()
if(ENGINE_RHI_BACKEND STREQUAL "metal" AND NOT APPLE)
    message(FATAL_ERROR
        "metal backend is UNAVAILABLE on this platform (native Metal requires macOS/iOS)")
endif()
if(ENGINE_PLATFORM STREQUAL "qnx")
    # QNX graphics is Screen + Vulkan only. The default (auto) stays headless;
    # explicit vulkan needs the Screen window layer, which hosts the
    # vkCreateScreenSurfaceQNX WSI. Every other backend fails closed.
    if(ENGINE_QNX_SCREEN)
        find_path(ENGINE_QNX_SCREEN_INCLUDE_DIR screen/screen.h)
        find_library(ENGINE_QNX_SCREEN_LIBRARY screen)
    endif()
    if(ENGINE_QNX_SCREEN AND ENGINE_QNX_SCREEN_INCLUDE_DIR AND
       ENGINE_QNX_SCREEN_LIBRARY)
        set(_engine_qnx_screen_found TRUE)
    else()
        set(_engine_qnx_screen_found FALSE)
    endif()
    if(NOT ENGINE_RHI_BACKEND STREQUAL "auto" AND
       NOT ENGINE_RHI_BACKEND STREQUAL "vulkan")
        message(FATAL_ERROR
            "ENGINE_RHI_BACKEND=${ENGINE_RHI_BACKEND} is UNAVAILABLE on qnx (headless auto or Screen-based vulkan only)")
    endif()
    if(ENGINE_RHI_BACKEND STREQUAL "vulkan" AND NOT _engine_qnx_screen_found)
        message(FATAL_ERROR
            "ENGINE_RHI_BACKEND=vulkan on qnx requires the QNX Screen window layer "
            "(ENGINE_QNX_SCREEN=ON with screen/screen.h + libscreen from the SDP); "
            "the default auto backend is headless")
    endif()
    if(ENGINE_VULKAN AND ENGINE_RHI_BACKEND STREQUAL "auto" AND
       NOT _engine_vulkan_user_choice)
        set(ENGINE_VULKAN OFF CACHE BOOL "Use Vulkan backend instead of OpenGL" FORCE)
    endif()
    if(ENGINE_VULKAN AND NOT ENGINE_RHI_BACKEND STREQUAL "vulkan")
        message(FATAL_ERROR
            "ENGINE_VULKAN on qnx requires ENGINE_RHI_BACKEND=vulkan and the QNX Screen window layer")
    endif()
endif()
if(ENGINE_RHI_BACKEND STREQUAL "vulkan")
    set(ENGINE_VULKAN ON CACHE BOOL "Use Vulkan backend instead of OpenGL" FORCE)
elseif(ENGINE_RHI_BACKEND STREQUAL "opengl")
    set(ENGINE_VULKAN OFF CACHE BOOL "Use Vulkan backend instead of OpenGL" FORCE)
elseif(ENGINE_RHI_BACKEND STREQUAL "d3d12")
    if(NOT WIN32)
        message(FATAL_ERROR
            "ENGINE_RHI_BACKEND=d3d12 is UNAVAILABLE on this platform (Windows only)")
    endif()
    set(ENGINE_VULKAN OFF CACHE BOOL "Use Vulkan backend instead of OpenGL" FORCE)
endif()
if(ENGINE_RHI_BACKEND STREQUAL "metal")
    set(_rhi_backend_effective "metal")
    # metal 不改写 ENGINE_VULKAN（保持 OFF），兼容层语义仅服务 gl/vk。
elseif(ENGINE_RHI_BACKEND STREQUAL "d3d12" AND WIN32)
    set(_rhi_backend_effective "d3d12")
elseif(ENGINE_PLATFORM STREQUAL "qnx" AND NOT ENGINE_VULKAN)
    # QNX default is headless: every graphics entry point fails closed
    # (engine_rhi_headless). Explicit vulkan resolves below.
    set(_rhi_backend_effective "headless")
elseif(ENGINE_VULKAN)
    set(_rhi_backend_effective "vulkan")
else()
    set(_rhi_backend_effective "opengl")
endif()
option(ENGINE_RHI_MULTI_BACKEND
    "auto Vulkan builds also link OpenGL and select at runtime (fallback)" ON)
if(NOT _engine_rhi_multi_backend OR NOT _rhi_backend_effective STREQUAL "vulkan")
    set(_engine_rhi_multi_backend OFF)
endif()
set(ENGINE_RHI_MULTI_BACKEND_ACTIVE ${_engine_rhi_multi_backend} CACHE INTERNAL
    "auto build links Vulkan + OpenGL with runtime selection" FORCE)
if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
    message(STATUS "RHI runtime selection: vulkan -> opengl (multi-backend build)")
endif()
set(ENGINE_RHI_BACKEND_EFFECTIVE "${_rhi_backend_effective}" CACHE INTERNAL
    "Resolved RHI backend for this build" FORCE)
message(STATUS "RHI backend: requested=${ENGINE_RHI_BACKEND}; effective=${ENGINE_RHI_BACKEND_EFFECTIVE}")
if(ENGINE_PLATFORM STREQUAL "linux" AND
   (ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "opengl" OR ENGINE_RHI_MULTI_BACKEND_ACTIVE))
    find_package(OpenGL REQUIRED COMPONENTS OpenGL EGL)
endif()
if(ENGINE_PLATFORM STREQUAL "android" AND ENGINE_VULKAN)
    find_path(ANDROID_NATIVE_WINDOW_INCLUDE_DIR android/native_window.h)
    if(NOT ENGINE_ANDROID_NATIVE_WINDOW OR NOT ANDROID_NATIVE_WINDOW_INCLUDE_DIR)
        message(FATAL_ERROR
            "ENGINE_VULKAN on Android requires ENGINE_ANDROID_NATIVE_WINDOW=ON and "
            "an NDK android/native_window.h include path (ANativeWindow)")
    endif()
endif()
if(ENGINE_USE_ASAN)
    if(MSVC)
        add_compile_options(/fsanitize=address)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang")
            add_compile_options(/clang:-fno-omit-frame-pointer)
        endif()
    else()
        add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address)
    endif()
endif()
# R630/R696: Windows Clang ASan binaries need clang_rt.asan_dynamic-<arch>.dll
# beside them — the toolchain dir is never on PATH, so ASan builds only
# ever compiled (never ran) without this copy. One configure-time copy to
# the build root covers every test/fuzz exe in the tree. R696: triggers on
# the ENGINE_USE_ASAN option OR a raw -fsanitize=address in CMAKE_C_FLAGS
# (flag-injected sanitizer builds hit the same DLL requirement).
if(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang" AND NOT MSVC
   AND (ENGINE_USE_ASAN OR CMAKE_C_FLAGS MATCHES "fsanitize=address"))
    execute_process(COMMAND ${CMAKE_C_COMPILER} -print-resource-dir
        OUTPUT_VARIABLE _asan_resource_dir OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_asan_arch "x86_64")
    else()
        set(_asan_arch "i386")
    endif()
    set(_asan_dll "${_asan_resource_dir}/lib/windows/clang_rt.asan_dynamic-${_asan_arch}.dll")
    if(EXISTS "${_asan_dll}")
        file(COPY "${_asan_dll}" DESTINATION "${CMAKE_BINARY_DIR}")
        message(STATUS "ASan runtime DLL staged: ${_asan_dll}")
    else()
        message(WARNING "ASan runtime DLL not found at ${_asan_dll} — ASan test binaries will not launch")
    endif()
endif()
if(ENGINE_USE_UBSAN)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang" AND NOT MSVC)
        add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=undefined)
    else()
        message(FATAL_ERROR
            "ENGINE_USE_UBSAN requires GCC or Clang; compiler ${CMAKE_C_COMPILER_ID} is unsupported")
    endif()
endif()
if(ENGINE_USE_TSAN)
    if(MSVC)
        message(FATAL_ERROR
            "ENGINE_USE_TSAN requires GCC or Clang; MSVC is unsupported")
    elseif(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        message(FATAL_ERROR
            "ENGINE_USE_TSAN requires GCC or Clang; compiler ${CMAKE_C_COMPILER_ID} is unsupported")
    else()
        add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
        add_link_options(-fsanitize=thread)
    endif()
endif()

# R433: MSVC has no libm. Apple's libSystem already exports libm, and the
# new ld warns when -lm is repeated on a link line. An empty interface
# target keeps `target_link_libraries(... m)` source-compatible and emits
# no -lm on either platform. Linux still links the real libm.
if(WIN32 OR APPLE)
    add_library(m INTERFACE)
endif()

# R433: shaderc ships no CMake package config on several Linux distributions;
# locate either the shared runtime name or the distro's libshaderc development
# name instead of linking a bare name (which fails with an unhelpful -l error).
# Windows CI installs the pinned LunarG SDK (engine/tools/fetch_vulkan_sdk_windows.cmake);
# its layout is not on the default search path, so honor VULKAN_SDK like
# FindVulkan does.
if(ENGINE_VULKAN OR (ENGINE_PLATFORM STREQUAL "macos" AND
   NOT ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal"))
    find_library(SHADERC_LIB NAMES shaderc_shared shaderc
        HINTS "$ENV{VULKAN_SDK}/Lib" "$ENV{VULKAN_SDK}/lib")
    find_path(SHADERC_INCLUDE_DIR NAMES shaderc/shaderc.h
        HINTS "$ENV{VULKAN_SDK}/Include" "$ENV{VULKAN_SDK}/include")
    if(NOT SHADERC_LIB)
        message(FATAL_ERROR
            "shaderc_shared not found — install shaderc (e.g. libshaderc-dev / shaderc) "
            "or configure without -DENGINE_VULKAN=ON")
    endif()
    if(NOT SHADERC_INCLUDE_DIR)
        message(FATAL_ERROR
            "shaderc headers not found — install shaderc development headers or set SHADERC_INCLUDE_DIR")
    endif()
    find_package(Vulkan REQUIRED)
endif()

if(BREAK_ENABLE_SNOWFLAKE)
    if(NOT SNOWFLAKE_SOURCE_DIR OR
       NOT EXISTS "${SNOWFLAKE_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "BREAK_ENABLE_SNOWFLAKE requires SNOWFLAKE_SOURCE_DIR to point to "
            "a Snowflake source tree with CMakeLists.txt; got '${SNOWFLAKE_SOURCE_DIR}'")
    endif()
    # Stage 5 Phase D Task 1: Snowflake is commit-pinned, fail-closed at
    # configure time. The pin below is mirrored by the snowflake entry in
    # engine/external/locked_dependencies.json and the pin policy in
    # docs/design/snowflake_c11_adapter.md; all three move in one commit.
    set(BREAK_SNOWFLAKE_PIN "c72c6285fac34bd0e0f5c5086a1eb0468156d53d")  # snowflake main HEAD 2026-11-30
    execute_process(
        COMMAND git -C "${SNOWFLAKE_SOURCE_DIR}" rev-parse HEAD
        RESULT_VARIABLE _break_snowflake_rev_result
        OUTPUT_VARIABLE _break_snowflake_head
        ERROR_VARIABLE _break_snowflake_rev_error
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_STRIP_TRAILING_WHITESPACE)
    if(NOT _break_snowflake_rev_result STREQUAL "0")
        message(FATAL_ERROR
            "Snowflake pin check failed: `git -C \"${SNOWFLAKE_SOURCE_DIR}\" "
            "rev-parse HEAD` did not succeed "
            "(result: ${_break_snowflake_rev_result}; ${_break_snowflake_rev_error}). "
            "BREAK_SNOWFLAKE_PIN requires commit ${BREAK_SNOWFLAKE_PIN}, so "
            "SNOWFLAKE_SOURCE_DIR must be a git checkout of the pinned Snowflake "
            "tree. Update procedure: to move the pin, update BREAK_SNOWFLAKE_PIN "
            "in engine/CMakeLists.txt, the snowflake entry in "
            "engine/external/locked_dependencies.json, and the pin policy in "
            "docs/design/snowflake_c11_adapter.md in the same commit.")
    endif()
    if(NOT _break_snowflake_head STREQUAL "${BREAK_SNOWFLAKE_PIN}")
        message(FATAL_ERROR
            "Snowflake pin mismatch at SNOWFLAKE_SOURCE_DIR='${SNOWFLAKE_SOURCE_DIR}':\n"
            "  pinned: ${BREAK_SNOWFLAKE_PIN}\n"
            "  found:  ${_break_snowflake_head}\n"
            "Update procedure: to move the pin, update BREAK_SNOWFLAKE_PIN in "
            "engine/CMakeLists.txt, the snowflake entry in "
            "engine/external/locked_dependencies.json, and the pin policy in "
            "docs/design/snowflake_c11_adapter.md in the same commit.")
    endif()
    message(STATUS
        "Break Snowflake adapter: pinned commit ${BREAK_SNOWFLAKE_PIN} verified")
    message(STATUS "Break Snowflake adapter: adding ${SNOWFLAKE_SOURCE_DIR}")
    set(SNOW_BUILD_TESTS OFF CACHE BOOL "Snowflake tests are not part of Break builds" FORCE)
    set(SNOW_BUILD_EXAMPLES OFF CACHE BOOL "Snowflake examples are not part of Break builds" FORCE)
    set(SNOW_BUILD_BENCH OFF CACHE BOOL "Snowflake benchmarks are not part of Break builds" FORCE)
    # QUIC transport (docs/design/quic_transport.md): snow builds its vendored
    # ngtcp2 + OpenSSL (>= 3.5, QUIC TLS seam) adapter. fail-closed: snow's
    # vendored-ngtcp2 find_package(OpenSSL 3.5.0 REQUIRED) aborts configure on
    # an older OpenSSL, and the adapter target check below aborts on a
    # snow tree without it.
    if(BREAK_ENABLE_QUIC)
        if(NOT BREAK_ENABLE_CRYPTO)
            message(FATAL_ERROR
                "BREAK_ENABLE_QUIC=ON requires BREAK_ENABLE_CRYPTO=ON (one "
                "OpenSSL story: OPENSSL_ROOT_DIR feeds both).")
        endif()
        set(SNOW_USE_VENDORED_NGTCP2 ON CACHE BOOL
            "Vendored ngtcp2 for break_net_quic" FORCE)
        set(SNOW_ENABLE_QUIC_NGTCP2 ON CACHE BOOL
            "Snowflake ngtcp2 QUIC adapter for break_net_quic" FORCE)
        set(SNOW_ENABLE_TRANSPORT_MANAGER ON CACHE BOOL
            "Transport manager contract required by the QUIC adapter" FORCE)
    endif()
    # Stage 4 Phase 4 Task 1 (documented deviation): snow::warnings is an
    # INTERFACE library whose -Wconversion/-Wfloat-equal/-Wcast-qual/... flag
    # set leaks directory-wide once snow is added via add_subdirectory. That
    # flag set is snow's own posture for snow's code — Break's tree is -Wall
    # -Wextra -Werror -pedantic clean and was never validated against the
    # snow set (editor/myui TUs trip conversion/float-equal/cast-qual under
    # it). Keep the strict flags scoped to the snow subtree and to targets
    # that link snow targets (break_net and its tests — the Stage 5 Phase D
    # status quo); the editor executable, test_editor_shell, and every other
    # Break target keep the project-wide flag set exactly.
    add_subdirectory("${SNOWFLAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/snowflake"
        EXCLUDE_FROM_ALL)
    if(TARGET snow_warnings)
        set_property(TARGET snow_warnings PROPERTY INTERFACE_COMPILE_OPTIONS "")
    endif()
    if(NOT TARGET snow::net)
        message(FATAL_ERROR
            "Snowflake source tree did not provide the required target snow::net")
    endif()
    message(STATUS "Break Snowflake adapter: using target snow::net")
    # Stage 5 Phase D Task 1: fail-closed OpenSSL assertion. snow_net compiles
    # snow_openssl_stub.c (every snow_ssl_* returns SNOW_ERR_NOSYS) when its
    # quiet find_package(OpenSSL) fails; with BREAK_ENABLE_CRYPTO=ON that stub
    # build is rejected here at configure time (no runtime NOSYS surprise).
    # BREAK_ENABLE_CRYPTO=OFF + stub remains an accepted configuration
    # (documented in docs/design/snowflake_c11_adapter.md). SNOW_HAVE_OPENSSL
    # is the CACHE INTERNAL flag snow sets after its own detection, so this
    # reads snow's actual decision rather than re-running find_package.
    # NOTE: the conditions use the compound form "BREAK_ENABLE_CRYPTO AND ..."
    # on purpose — test_break_crypto/update_target_contract.cmake locate the
    # crypto gated block by the first bare gated-if line for BREAK_ENABLE_CRYPTO
    # in this file, so no such bare line may exist above that block.
    if(BREAK_ENABLE_CRYPTO AND NOT EXISTS "${SNOWFLAKE_SOURCE_DIR}/src/snow_openssl.c")
        message(FATAL_ERROR
            "BREAK_ENABLE_CRYPTO=ON requires Snowflake's OpenSSL wrapper, but "
            "'${SNOWFLAKE_SOURCE_DIR}/src/snow_openssl.c' does not exist. "
            "The pinned Snowflake tree (${BREAK_SNOWFLAKE_PIN}) ships this "
            "file; a tree without it is not the pinned tree.")
    endif()
    if(BREAK_ENABLE_CRYPTO AND NOT SNOW_HAVE_OPENSSL)
        message(FATAL_ERROR
            "BREAK_ENABLE_CRYPTO=ON requires Snowflake built with OpenSSL, "
            "but snow reported SNOW_HAVE_OPENSSL=FALSE: snow's own "
            "find_package(OpenSSL QUIET) failed, so snow_net fell back to "
            "snow_openssl_stub.c (all snow_ssl_* return SNOW_ERR_NOSYS). "
            "Install OpenSSL development headers (libssl-dev / openssl-devel) "
            "so snow detects OpenSSL, or configure with "
            "-DBREAK_ENABLE_CRYPTO=OFF (stub-NOSYS is accepted only in that "
            "configuration).")
    endif()
    if(BREAK_ENABLE_CRYPTO AND SNOW_HAVE_OPENSSL)
        message(STATUS
            "Break Snowflake adapter: snow OpenSSL enabled (SNOW_HAVE_OPENSSL=${SNOW_HAVE_OPENSSL})")
    endif()
endif()

# break_net_quic (docs/design/quic_transport.md): QUIC transport channel over
# snow's pinned ngtcp2 adapter. The module carries no QUIC/TLS code of its
# own; POSIX-only v1 (sockets + poll), mirroring the break_http platform
# boundary. Fail-closed when requested but unavailable.
if(BREAK_ENABLE_QUIC)
    if(NOT BREAK_ENABLE_SNOWFLAKE)
        message(FATAL_ERROR
            "BREAK_ENABLE_QUIC=ON requires BREAK_ENABLE_SNOWFLAKE=ON: the "
            "module is a thin channel over Snowflake's ngtcp2 adapter and "
            "carries no QUIC implementation of its own.")
    endif()
    if(WIN32)
        message(FATAL_ERROR
            "BREAK_ENABLE_QUIC is POSIX-only in v1 (sockets + poll); Windows "
            "support is a documented follow-up.")
    endif()
    if(NOT TARGET snow_quic_ngtcp2_adapter OR NOT TARGET snow_quic_udp)
        message(FATAL_ERROR
            "BREAK_ENABLE_QUIC=ON but the pinned Snowflake tree did not "
            "produce snow_quic_ngtcp2_adapter / snow_quic_udp (needs "
            "OpenSSL >= 3.5 with the QUIC TLS seam). See "
            "docs/design/quic_transport.md section 10.")
    endif()
    message(STATUS "Break QUIC transport: enabled (snow ngtcp2 adapter)")
    add_library(break_net_quic STATIC src/network/break_net_quic.c
        src/network/break_replay_window.c src/network/break_online_voice_quic.c
        src/network/break_online_session_quic.c)
    set_property(TARGET break_net_quic PROPERTY C_STANDARD 11)
    target_compile_definitions(break_net_quic PRIVATE _POSIX_C_SOURCE=199309L)
    target_compile_definitions(break_net_quic PRIVATE
        $<$<BOOL:${ENGINE_BUILD_TESTS}>:BREAK_NET_QUIC_TESTING=1>)
    target_include_directories(break_net_quic PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    # break_net supplies the envelope codec (no duplication), break_crypto the
    # HMAC/CSPRNG for CHALLENGE/AUTH-v2; both are guaranteed present by the
    # gate above (QUIC requires SNOWFLAKE + CRYPTO).
    target_link_libraries(break_net_quic PUBLIC snow_quic_ngtcp2_adapter
        snow_quic_udp break_net break_crypto)
endif()

# Windows non-MSVC toolchains (Clang, MinGW GCC): FindOpenSSL only searches the
# installer layout "lib/VC/<arch>/<crt>" in its MSVC branch, so for these
# compilers hand it the installer's import libraries explicitly (the common
# Windows OpenSSL installers and the GitHub Windows runner image share this
# layout). An explicit -DOPENSSL_ROOT_DIR or %OPENSSL_ROOT_DIR% is tried first.
# The runtime DLL must be on PATH when the tests run. MSVC resolves OpenSSL on
# its own and is left untouched.
set(_ossl_mingw_native FALSE)
if(MINGW)
    # A MinGW toolchain that ships its own OpenSSL (MSYS2 etc.) is used as is.
    get_filename_component(_ossl_cc_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    if(EXISTS "${_ossl_cc_dir}/../lib/libcrypto.dll.a" OR
       EXISTS "${_ossl_cc_dir}/../lib/libcrypto.a")
        set(_ossl_mingw_native TRUE)
    endif()
endif()
if(WIN32 AND NOT MSVC AND BREAK_ENABLE_CRYPTO AND NOT LIB_EAY AND
   NOT _ossl_mingw_native)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_ossl_vc_dir "lib/VC/x64/MD")
    else()
        set(_ossl_vc_dir "lib/VC/x86/MD")
    endif()
    set(_ossl_roots "${OPENSSL_ROOT_DIR}" "$ENV{OPENSSL_ROOT_DIR}")
    foreach(_ossl_pf ProgramFiles ProgramW6432)
        if(DEFINED ENV{${_ossl_pf}})
            list(APPEND _ossl_roots
                "$ENV{${_ossl_pf}}/OpenSSL" "$ENV{${_ossl_pf}}/OpenSSL-Win64")
        endif()
    endforeach()
    list(APPEND _ossl_roots "C:/Program Files/OpenSSL"
        "C:/Program Files/OpenSSL-Win64" "C:/OpenSSL-Win64")
    foreach(_ossl_root IN LISTS _ossl_roots)
        if(NOT _ossl_root)
            continue()
        endif()
        file(TO_CMAKE_PATH "${_ossl_root}" _ossl_root)
        if(EXISTS "${_ossl_root}/${_ossl_vc_dir}/libcrypto.lib" AND
           EXISTS "${_ossl_root}/${_ossl_vc_dir}/libssl.lib")
            set(OPENSSL_ROOT_DIR "${_ossl_root}" CACHE PATH
                "OpenSSL installation root")
            set(LIB_EAY "${_ossl_root}/${_ossl_vc_dir}/libcrypto.lib" CACHE
                FILEPATH "OpenSSL libcrypto import library")
            set(SSL_EAY "${_ossl_root}/${_ossl_vc_dir}/libssl.lib" CACHE
                FILEPATH "OpenSSL libssl import library")
            message(STATUS "OpenSSL (Windows installer layout): ${_ossl_root}")
            break()
        endif()
    endforeach()
endif()

# Stage 5 Phase A Task 2: break_crypto — formal optional static library, a
# thin C11 wrapper over the system OpenSSL 3 libcrypto EVP API (SHA-256 /
# HMAC-SHA256 / Ed25519 verify / CSPRNG; zero home-grown crypto).
# find_package with REQUIRED IS the fail-closed FATAL_ERROR when OpenSSL
# libcrypto is absent (mirrors the BREAK_ENABLE_SNOWFLAKE idiom above).
# Independent of ENGINE_BUILD_TESTS; engine, engine_demo, dxx_break, and
# editor never link it (pinned by test_break_crypto_target_contract).
# Stage 5 Phase A Task 4 adds break_update (signed canonical manifest +
# content-addressed chunk store) to the same gated block, PUBLIC-chained on
# break_crypto; the same no-link rule applies (pinned by
# test_break_update_target_contract). Stage 5 Phase B extends the target to
# TWO TUs (+ break_update_client.c: Task 1 client state machine + A/B slot
# layout, Task 2 chunked downloader with byte-level resume via the
# caller-supplied BreakUpdateFetchFn seam — no transport code, Task 3
# stage/activate/unstage pipeline). Keep this block free of nested if(): both
# contract scripts extract it up to its first endif(); they also locate the
# block by the first bare gated-if line for BREAK_ENABLE_CRYPTO in this file,
# so no earlier bare line may exist (the Stage 5 Phase D Snowflake OpenSSL
# assertion above therefore uses compound "BREAK_ENABLE_CRYPTO AND ...").
if(BREAK_ENABLE_CRYPTO)
    find_package(OpenSSL REQUIRED)
    message(STATUS "Break crypto: using OpenSSL ${OPENSSL_VERSION}")
    add_library(break_crypto STATIC src/crypto/break_crypto.c)
    set_property(TARGET break_crypto PROPERTY C_STANDARD 11)
    target_include_directories(break_crypto PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_crypto PUBLIC OpenSSL::Crypto)

    add_library(break_update STATIC src/update/break_update.c src/update/break_update_client.c)
    set_property(TARGET break_update PROPERTY C_STANDARD 11)
    target_include_directories(break_update PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_update PUBLIC break_crypto)

    # Stage 5 — break_http: a bounded HTTP/1.1 client over OpenSSL (TLS with an
    # explicit CA file, loopback-only plain http, strict response framing; the
    # transport behind BreakUpdateFetchFn and the crash uploader,
    # docs/design/update_transport.md). POSIX sockets, or Winsock on Windows.
    add_library(break_http STATIC src/net_http/break_http.c)
    set_property(TARGET break_http PROPERTY C_STANDARD 11)
    target_include_directories(break_http PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_http PUBLIC OpenSSL::SSL OpenSSL::Crypto)
    if(WIN32)
        target_link_libraries(break_http PUBLIC ws2_32)
    endif()

    # Stage 5 subproject 5 — break_integrity: client-side tamper SIGNALS (file
    # hashes, tracer, module allow-list). Observes and reports only; it never
    # allows or denies anything and is not an authority input
    # (docs/design/client_integrity.md). Needs break_crypto for SHA-256.
    add_library(break_integrity STATIC src/integrity/break_integrity.c)
    set_property(TARGET break_integrity PROPERTY C_STANDARD 11)
    target_include_directories(break_integrity PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_integrity PUBLIC break_crypto)
endif()

# System console core: CVar registry + command console. Crypto-free; linked by
# core_app_runtime and editor. engine, engine_demo and dxx_break never link it
# (test_break_console_target_contract, plus the transitive LINK_LIBRARIES walk
# near the core_app_runtime pin). break_console declares no platform_fs
# dependency: consumers that link engine (which owns platform_fs.c) provide
# those symbols, and standalone tests compile platform_fs.c inline.
add_library(break_console STATIC
    src/system/break_cvar.c
    src/system/break_console.c
    src/system/break_cvar_group.c
    src/system/break_system_event.c)
set_property(TARGET break_console PROPERTY C_STANDARD 11)
target_include_directories(break_console PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(NOT WIN32)
    target_link_libraries(break_console PUBLIC m)
endif()

# P11 system extensions remain an opt-in library; the engine never links it.
if(TARGET break_integrity)
    add_library(break_system STATIC
        src/system/break_xml.c
        src/system/break_plugin.c
        src/platform/platform_dynamic.c)
    set_property(TARGET break_system PROPERTY C_STANDARD 11)
    target_include_directories(break_system PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_system PUBLIC break_crypto ${CMAKE_DL_LIBS})
    target_link_libraries(break_system PUBLIC break_console)
endif()

# Stage 5 Phase C Tasks 1-3: break_crash — the crash record format (canonical
# text "break-crash-v1") + bounded on-disk spool + async-signal-safe capture
# (install/handler) + redaction + the caller-supplied upload seam. Formal optional
# static library with ZERO external dependencies and no link libraries (the
# write-side PAL and break_version are consumed header-only; callers link
# platform_fs.c and break_version.c themselves — the tests compile the TUs
# inline, the test_break_update / test_break_version precedent). Independent
# of BREAK_ENABLE_CRYPTO and ENGINE_BUILD_TESTS;
# engine, engine_demo, dxx_break, and editor never link it (pinned by
# test_break_crash_target_contract). Keep this block free of nested if():
# the contract script extracts it up to its first endif().
if(BREAK_ENABLE_CRASH)
    add_library(break_crash STATIC src/crash/break_crash.c)
    set_property(TARGET break_crash PROPERTY C_STANDARD 11)
    target_include_directories(break_crash PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
endif()

if(TARGET break_crash)
    add_library(core_app_diagnostics STATIC apps/core_app/core_app_diagnostics.c)
    set_property(TARGET core_app_diagnostics PROPERTY C_STANDARD 11)
    target_include_directories(core_app_diagnostics PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(core_app_diagnostics PUBLIC break_crash)
endif()

# Stage 5 subproject 5 — break_authority: the server-side reference engine for
# server authority (intents in, server ledgers decide, fixed verdicts out;
# docs/design/server_authority.md). Formal optional static library with no
# external dependencies; it compiles the two small network TUs it reuses
# (replay window, message rate) itself. engine, engine_demo, dxx_break and
# editor never link it (pinned by test_break_authority_target_contract).
add_library(break_authority STATIC
    src/authority/break_authority.c
    src/network/break_replay_window.c
    src/network/break_msg_rate.c)
set_property(TARGET break_authority PROPERTY C_STANDARD 11)
target_include_directories(break_authority PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Stage 5 subproject 3, server side — break_crash_symbolize: ELF symbol reading
# and frame recovery for crash records (docs/design/crash_symbolization.md).
# Server/dev tool library (reads symbol files from disk, treats them as hostile);
# never linked into engine, engine_demo, dxx_break or editor. POSIX/Linux ELF only.
if(BREAK_ENABLE_CRASH AND UNIX AND NOT APPLE)
    add_library(break_crash_symbolize STATIC src/crash/break_crash_symbolize.c)
    set_property(TARGET break_crash_symbolize PROPERTY C_STANDARD 11)
    target_include_directories(break_crash_symbolize PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_crash_symbolize PUBLIC break_crash)
endif()

# break_crash_cluster — crash signatures, per-build counts and regression
# tracking over symbolized frames (docs/design/crash_symbolization.md). Server/dev
# tool library like break_crash_symbolize; hashes with break_crypto. Like
# break_crash, callers link platform_fs.c (the atomic writer) themselves.
if(BREAK_ENABLE_CRYPTO AND TARGET break_crash_symbolize)
    add_library(break_crash_cluster STATIC src/crash/break_crash_cluster.c)
    set_property(TARGET break_crash_cluster PROPERTY C_STANDARD 11)
    target_include_directories(break_crash_cluster PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_crash_cluster PUBLIC break_crash_symbolize break_crypto)
endif()

# break_crash_upload_http — the BreakCrashUploadFn that POSTs a redacted record
# over break_http. Its own library so the break_crash archive stays free of
# network symbols (pinned by test_break_crash_target_contract); never linked
# into engine, engine_demo, dxx_break or editor.
if(TARGET break_http AND TARGET break_crash)
    add_library(break_crash_upload_http STATIC src/crash/break_crash_upload_http.c)
    set_property(TARGET break_crash_upload_http PROPERTY C_STANDARD 11)
    target_include_directories(break_crash_upload_http PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_crash_upload_http PUBLIC break_crash break_http)
endif()

# runtime_metrics_push_http — POSTs the BRKM1 metrics encoding to a collector
# over break_http. Its own library so the runtime_core archive stays free of
# network symbols; never linked into engine, engine_demo, dxx_break or editor.
if(TARGET break_http)
    add_library(runtime_metrics_push_http STATIC src/runtime/runtime_metrics_push_http.c)
    set_property(TARGET runtime_metrics_push_http PROPERTY C_STANDARD 11)
    target_include_directories(runtime_metrics_push_http PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(runtime_metrics_push_http PUBLIC runtime_core break_http)
endif()

# Formal optional replication libraries. These are intentionally independent of
# engine and Snowflake: consumers opt in and own the transport/session boundary.
add_library(break_ecs_replication STATIC
    src/ecs/ecs.c
    src/ecs/replication_schema.c
    src/ecs/world_snapshot.c
    src/ecs/world_snapshot_publication.c
    src/ecs/world_snapshot_log.c
    src/ecs/authority_merge.c
    src/ecs/world_merge.c
    src/ecs/world_delta.c
    src/ecs/world_delta_wire.c
    src/ecs/net_entity_map.c
    src/core/log.c)
set_property(TARGET break_ecs_replication PROPERTY C_STANDARD 11)
target_include_directories(break_ecs_replication PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_ecs_replication PUBLIC Threads::Threads)
if(NOT ENGINE_PLATFORM STREQUAL "windows")
    target_link_libraries(break_ecs_replication PUBLIC m)
endif()

# Actor kernel (actor classes, action map, level sidecar, trigger areas).
# Formal optional static library: built regardless of ENGINE_BUILD_TESTS and
# not linked into engine, engine_demo, or dxx_break. ECS comes from
# break_ecs_replication so this target does not compile a second ecs.c.
add_library(break_kernel STATIC
    src/kernel/break_kernel.c
    src/kernel/break_kernel_actor.c
    src/kernel/break_kernel_items.c
    src/kernel/break_kernel_combat.c
    src/kernel/break_kernel_projectile.c
    src/kernel/break_kernel_weapons.c
    src/kernel/break_kernel_action_map.c
    src/kernel/break_kernel_actions.c
    src/kernel/break_kernel_move.c
    src/kernel/break_kernel_level.c
    src/kernel/break_kernel_area.c
    src/kernel/break_kernel_flow.c)
set_property(TARGET break_kernel PROPERTY C_STANDARD 11)
target_include_directories(break_kernel PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_kernel PUBLIC break_ecs_replication)
if(ENGINE_PLATFORM STREQUAL "linux")
    target_link_libraries(break_kernel PUBLIC pthread)
endif()

add_library(break_combat STATIC src/network/break_combat_wire.c)
set_property(TARGET break_combat PROPERTY C_STANDARD 11)
target_include_directories(break_combat PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_combat PUBLIC break_kernel)

add_library(core_app_remote_combat STATIC apps/core_app/core_app_remote_combat.c)
set_property(TARGET core_app_remote_combat PROPERTY C_STANDARD 11)
target_include_directories(core_app_remote_combat PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
target_link_libraries(core_app_remote_combat PUBLIC break_combat)

add_library(break_projectile_replica STATIC src/network/break_projectile_wire.c
    src/network/break_projectile_replica.c)
set_property(TARGET break_projectile_replica PROPERTY C_STANDARD 11)
target_include_directories(break_projectile_replica PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_projectile_replica PUBLIC Threads::Threads)

if(BREAK_ENABLE_SNOWFLAKE)
    target_sources(break_combat PRIVATE src/network/break_combat_session.c)
    target_link_libraries(break_combat PUBLIC break_net break_projectile_replica)

    add_library(break_projectile_session STATIC src/network/break_projectile_session.c)
    set_property(TARGET break_projectile_session PROPERTY C_STANDARD 11)
    target_include_directories(break_projectile_session PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_projectile_session PUBLIC break_projectile_replica break_net)
endif()

add_library(break_flow STATIC
    src/kernel/break_flow_graph.c
    src/kernel/break_flow_serial.c
    src/kernel/break_flow_runtime.c
    src/movie/movie_camera_flow_node.c
    src/movie/movie_camera_math.c
    src/movie/movie_noise.c
    src/movie/movie_view.c
    src/movie/movie_view_shake_node.c)
set_property(TARGET break_flow PROPERTY C_STANDARD 11)
target_include_directories(break_flow PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_flow PUBLIC break_kernel)
if(NOT ENGINE_PLATFORM STREQUAL "windows")
    target_link_libraries(break_flow PUBLIC m)
endif()

# Navigation and a small behavior tree. Heightfields are plain CPU buffers;
# this library does not include the renderer. Not linked into engine,
# engine_demo, or dxx_break.
add_library(break_ai STATIC
    src/ai/break_nav_bake.c
    src/ai/break_nav_workspace.c
    src/ai/break_nav_query.c
    src/ai/break_ai_runtime.c
    src/ai/break_ai_obstacle.c
    src/ai/break_ai_query.c
    src/ai/break_ai_agent.c
    src/ai/break_ai_formation.c
    src/ai/break_ai_smart_object.c
    src/ai/break_steer_velocity.c
    src/ai/break_steer_occupancy.c
    src/ai/break_nav_follow.c
    src/ai/break_perception.c
    src/ai/break_behavior.c
    src/ai/break_steer.c)
set_property(TARGET break_ai PROPERTY C_STANDARD 11)
target_include_directories(break_ai PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_ai PUBLIC Threads::Threads)
if(NOT ENGINE_PLATFORM STREQUAL "windows")
    target_link_libraries(break_ai PUBLIC m)
endif()

add_library(break_replication_core STATIC
    src/network/break_aoi.c
    src/network/break_replication.c
    src/network/break_replication_fragment.c
    src/network/break_replication_wire.c
    src/network/break_cell_handoff.c
    src/network/break_cell_partition.c
    src/network/break_cell_balance.c
    src/network/break_cell_view.c)
set_property(TARGET break_replication_core PROPERTY C_STANDARD 11)
target_include_directories(break_replication_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_replication_core PUBLIC break_ecs_replication)
if(NOT ENGINE_PLATFORM STREQUAL "windows")
    target_link_libraries(break_replication_core PUBLIC m)
endif()

# Optional online-session network capabilities and their socket implementation.
add_library(break_online STATIC
    src/network/break_online_lobby.c
    src/network/break_online_inbox.c
    src/network/break_online_nat.c
    src/network/break_online_voice.c
    src/network/break_voice_mixer.c
    src/network/break_online_aspect.c
    src/network/break_online_aspect_replication.c
    src/network/break_replay_window.c
    src/network/network.c)
set_property(TARGET break_online PROPERTY C_STANDARD 11)
target_include_directories(break_online PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_online PUBLIC Threads::Threads break_replication_core)
if(ENGINE_PLATFORM STREQUAL "windows")
    target_compile_definitions(break_online PRIVATE
        ENGINE_PLATFORM_WINDOWS=1 _WIN32_WINNT=0x0601)
    target_link_libraries(break_online PUBLIC ws2_32)
endif()
if(BREAK_ENABLE_CRYPTO)
    target_compile_definitions(break_online PUBLIC BREAK_ENABLE_CRYPTO=1)
    target_link_libraries(break_online PUBLIC break_crypto)
endif()

# Cross-process transport for cell handoff (docs/design/cell_handoff.md
# "跨进程传输"): HMAC-authenticated datagrams over UDP with a per-peer replay
# window. Needs break_crypto, so it exists only with BREAK_ENABLE_CRYPTO; it
# compiles the socket and replay-window TUs it uses, like break_authority.
if(BREAK_ENABLE_CRYPTO AND TARGET break_crypto)
    add_library(break_cell_link STATIC
        src/network/break_cell_link.c
        src/network/break_replay_window.c
        src/network/network.c)
    set_property(TARGET break_cell_link PROPERTY C_STANDARD 11)
    target_include_directories(break_cell_link PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_cell_link PUBLIC break_replication_core break_crypto)
    if(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(break_cell_link PRIVATE
            ENGINE_PLATFORM_WINDOWS=1 _WIN32_WINNT=0x0601)
        target_link_libraries(break_cell_link PUBLIC ws2_32)
    endif()
endif()

# Formal optional Runtime Core library: unified error/lifecycle types, the
# single-owner lifecycle coordinator, the formal message/queue/task facade,
# the formal thread + IO/VFS facades, and the reload coordinator + profiler
# bridge. Top-level like the other formal optional libraries — built
# regardless of ENGINE_BUILD_TESTS, and deliberately NOT linked into engine,
# engine_demo, or dxx_break; consumers opt in explicitly in later tasks.
# runtime_io.c/runtime_reload.c reference the borrowed VFS (vfs_*),
# runtime_task.c the legacy TaskSystem (task_*), and runtime_profiler.c the
# existing profiler singleton (profiler_*) + time_microseconds: all resolve
# at the consumer's final link, exactly like the task facade precedent.
add_library(runtime_core STATIC
    src/runtime/runtime_coordinator.c
    src/runtime/runtime_message.c
    src/runtime/runtime_bus.c
    src/runtime/runtime_queue.c
    src/runtime/runtime_task.c
    src/runtime/runtime_thread.c
    src/runtime/runtime_io.c
    src/runtime/runtime_reload.c
    src/runtime/runtime_profiler.c
    src/runtime/runtime_metrics.c
    src/runtime/runtime_mainloop.c
    src/runtime/runtime_reload_deps.c
    src/asset/asset_graph.c
    src/asset/scene_manifest_graph.c)
set_property(TARGET runtime_core PROPERTY C_STANDARD 11)
target_include_directories(runtime_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Formal optional Snowflake network/session library. Produced whenever
# BREAK_ENABLE_SNOWFLAKE=ON, independent of ENGINE_BUILD_TESTS; the base
# engine target stays transport-neutral and never links it. Consumers
# (engine_demo and dxx_break excluded) opt into break_net explicitly.
if(BREAK_ENABLE_SNOWFLAKE)
    add_library(break_net STATIC
        src/network/break_net_adapter.c
        src/network/break_net_events.c
        src/network/break_net_message.c
        src/network/break_net_protocol.c
        src/network/break_net_envelope.c
        src/network/break_net_message_registry.c
        src/network/break_session.c
        src/network/break_replication_session.c
        src/network/break_online_aspect_session.c
        src/ecs/world_session.c
        src/network/break_msg_rate.c
        src/network/break_identity_rate.c
        src/network/break_keyring.c
        src/network/break_prediction.c
        src/network/break_prediction_wire.c
        src/network/break_prediction_session.c)
    set_property(TARGET break_net PROPERTY C_STANDARD 11)
    target_include_directories(break_net PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_include_directories(break_net PRIVATE
        ${SNOWFLAKE_SOURCE_DIR}/include)
    target_link_libraries(break_net PUBLIC break_replication_core break_online snow::net)
    # PUBLIC so every break_net consumer (the editor executable's
    # editor_remote.c, test_editor_shell) compiles the real remote host,
    # never the !BREAK_ENABLE_SNOWFLAKE stub surface.
    target_compile_definitions(break_net PUBLIC BREAK_ENABLE_SNOWFLAKE=1)
    if(BREAK_ENABLE_CRYPTO)
        target_sources(break_net PRIVATE
            src/network/break_enroll.c
            src/network/break_identity_directory_wire.c
            src/network/break_identity_directory_cache.c
            src/network/break_identity_directory_client.c)
        if(ENGINE_PLATFORM STREQUAL "windows")
            target_sources(break_net PRIVATE src/network/break_identity_directory_socket_win32.c)
        else()
            target_sources(break_net PRIVATE src/network/break_identity_directory_socket_posix.c)
        endif()
        target_compile_definitions(break_net PUBLIC BREAK_ENABLE_CRYPTO=1)
        target_link_libraries(break_net PUBLIC break_crypto OpenSSL::SSL OpenSSL::Crypto)
        if(ENGINE_PLATFORM STREQUAL "windows")
            target_link_libraries(break_net PUBLIC ws2_32)
        endif()
    endif()
    # Test variant: same sources with the BREAK_NET_TESTING seams (fault/epoch
    # injection, step delay, queue probes, auth snapshot hook). Only network
    # unit tests (including the directory service test) link it; the editor and
    # every other consumer link seam-free break_net (test_release_config_contract).
    if(ENGINE_BUILD_TESTS)
        get_target_property(_break_net_sources break_net SOURCES)
        add_library(break_net_test STATIC EXCLUDE_FROM_ALL ${_break_net_sources})
        set_property(TARGET break_net_test PROPERTY C_STANDARD 11)
        target_include_directories(break_net_test PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_include_directories(break_net_test PRIVATE
            ${SNOWFLAKE_SOURCE_DIR}/include)
        target_link_libraries(break_net_test PUBLIC break_replication_core break_online snow::net)
        target_compile_definitions(break_net_test PUBLIC
            BREAK_ENABLE_SNOWFLAKE=1 BREAK_NET_TESTING=1 BREAK_WORLD_DELTA_TESTING=1)
        if(BREAK_ENABLE_CRYPTO)
            target_compile_definitions(break_net_test PUBLIC BREAK_ENABLE_CRYPTO=1)
            target_link_libraries(break_net_test PUBLIC
                break_crypto OpenSSL::SSL OpenSSL::Crypto)
            if(ENGINE_PLATFORM STREQUAL "windows")
                target_link_libraries(break_net_test PUBLIC ws2_32)
            endif()
        endif()
    endif()

    # Optional Runtime -> World Session control bridge. Runtime Core remains
    # transport-neutral; only this opt-in target owns the ECS/network edge.
    add_library(runtime_world_session STATIC
        src/runtime/runtime_world_session.c
        src/runtime/runtime_world_session_lifecycle.c)
    set_property(TARGET runtime_world_session PROPERTY C_STANDARD 11)
    target_include_directories(runtime_world_session PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(runtime_world_session PUBLIC runtime_core break_net)
endif()

# Product build identity: short git hash baked into break_version.c (engine)
# and into its test. Falls back to "unknown" outside a git checkout (e.g.
# clean-room source exports) or when git is absent/fails.
find_program(BREAK_GIT_EXECUTABLE git)
if(BREAK_GIT_EXECUTABLE)
    execute_process(COMMAND ${BREAK_GIT_EXECUTABLE} rev-parse --short=12 HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE BREAK_BUILD_ID
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()
if(NOT BREAK_BUILD_ID)
    set(BREAK_BUILD_ID "unknown")
endif()
message(STATUS "Break build identity: ${BREAK_BUILD_ID}")

# Engine library
set(RHI_CORE_SOURCES
    src/rhi/rhi.c
    src/rhi/rhi_ownership.c
    src/rhi/rhi_validation.c
    src/rhi/rhi_resources.c
    src/rhi/rhi_present_history.c
    src/rhi/rhi_rollout.c)
add_library(engine STATIC
    src/core/log.c
    src/core/break_version.c
    src/core/shader_io.c
    src/core/alloc.c
    src/core/pool.c
    src/core/string.c
    src/core/profiler.c
    src/core/trace_core_app.c
    src/core/trace_merge.c
    src/core/frame_timer.c
    src/core/localization.c
    src/input/input_bindings.c
    src/platform/input.c
    src/platform/input_extended.c
    src/platform/platform_config.c
    src/platform/platform_display_media.c
    src/platform/platform_vk_surface.c
    src/platform/platform_text.c
    src/platform/platform_fs.c
    src/platform/platform_memory.c
    src/platform/platform_cpu.c
    src/platform/time.c
    src/platform/filewatch.c
    src/platform/filewatch_backend.c
    src/math/math.c
    ${RHI_CORE_SOURCES}
    src/renderer/camera.c
    src/renderer/cull.c
    src/renderer/render_features.c
    src/renderer/rt_trace.c
    src/renderer/sl_dlss.c
    src/renderer/skybox.c
    src/renderer/particles.c
    src/renderer/terrain.c
    src/renderer/vegetation.c
    src/renderer/time_of_day.c
    src/renderer/visarea.c
    src/renderer/world_stream.c
    src/renderer/world_stream_job.c
    src/renderer/world_stream_world.c
    src/renderer/decal.c
    src/renderer/voxel.c
    src/renderer/road.c
    src/renderer/mesh_stage.c
    src/renderer/mesh_buffer.c
    src/renderer/mesh_gpu.c
    src/renderer/world_presentation.c
    src/renderer/world_presenter.c
src/renderer/water.c
    src/renderer/lighting.c
    src/renderer/post_process.c
    src/renderer/ssao.c
    src/renderer/taa.c
    src/renderer/ssr.c
    src/renderer/gpucull.c
    src/renderer/occlusion_cull.c
    src/renderer/frustum_cull.c
    src/renderer/indirect_draw.c
    src/renderer/dof.c
    src/renderer/cinematic.c
    src/renderer/volumetric.c
    src/renderer/tonemap.c
    src/renderer/fxaa.c
    src/renderer/ssgi.c
    src/renderer/lens_flare.c
    src/renderer/sharpen.c
    src/renderer/motion_blur.c
    src/renderer/motion_history.c
    src/renderer/spec_preset.c
    src/renderer/contact_shadow.c
    src/renderer/point_shadow.c
    src/renderer/sss.c
    src/renderer/upscale.c
    src/renderer/color_grade.c
    src/renderer/god_rays.c
src/renderer/debug_viz.c
src/renderer/lens_effects.c
    src/renderer/lod.c
    src/renderer/lod_gen.c
    src/renderer/lod_cache.c
    src/renderer/lod_skin.c
    src/renderer/ibl.c
    src/renderer/render_graph.c
    src/renderer/cmd_buffer.c
    src/renderer/combined_post_process.c
    src/renderer/deferred.c
    src/asset/asset.c
    src/asset/async_loader.c
    src/asset/decode_pipeline.c
    src/asset/hotreload.c
    src/asset/vfs.c
    src/asset/vfs_access_list.c
    src/core/crc32.c
    src/asset/mipmap_stream.c
    src/ecs/ecs.c
    src/ecs/ecs_system.c
    src/task/task.c
    src/task/task_frame.c
    src/physics/physics.c
    src/physics/physics_task.c
    src/physics/physics_replay.c
    src/physics/physics_replay_context.c
    src/physics/physics_sync.c
    src/physics/ragdoll.c
    src/physics/vehicle.c
    src/physics/rope.c
    src/physics/cloth.c
    src/physics/destructible.c
    src/physics/soft_body.c
    src/physics/bvh.c
    src/physics/character.c
    src/audio/audio.c
    src/audio/audio_extended.c src/audio/audio_dsp.c src/audio/audio_hrtf.c
    src/audio/audio_capture.c src/audio/audio_agc.c src/audio/audio_noise_gate.c
    src/audio/audio_echo_canceller.c src/audio/audio_delay_estimator.c src/audio/audio_fft.c
    src/audio/audio_noise_suppressor.c src/audio/audio_residual_echo_suppressor.c
    src/audio/audio_delay_tracker.c src/audio/audio_gcc_phat.c
    src/audio/audio_drift_estimator.c src/audio/audio_drift_resampler.c
    src/audio/audio_drift_compensator.c
    src/audio/audio_edit.c src/audio/audio_voice_processor.c src/audio/audio_voice_aligner.c
    src/audio/audio_wav.c
    src/audio/audio_stream.c
    src/animation/skeleton.c
    src/animation/skeleton_socket.c
    src/animation/animation.c
    src/animation/anim_locomotion.c
    src/animation/morph.c
    src/animation/facial.c
    src/animation/anim_compression.c
    src/script/script.c
    src/script/script_lua.c
    src/network/network.c
    src/network/packet.c
    src/network/net_replication.c
    ${NET_LOOP_BACKEND_SRC}
    src/scene/scene_serial.c
    src/scene/scene_state.c
    src/engine.c
)
string(TOUPPER "${ENGINE_RHI_BACKEND_EFFECTIVE}" ENGINE_RHI_BACKEND_EFFECTIVE_UPPER)
target_compile_definitions(engine PUBLIC
    ENGINE_RHI_BACKEND_${ENGINE_RHI_BACKEND_EFFECTIVE_UPPER}=1)
# Rollout config: bake config_version into the build; schema enforced by
# test_rhi_rollout_config_contract.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/assets/rhi_backend_rollout.json" ENGINE_ROLLOUT_JSON)
string(JSON ENGINE_ROLLOUT_CFGVER GET "${ENGINE_ROLLOUT_JSON}" config_version)
target_compile_definitions(engine PUBLIC
    ENGINE_RHI_ROLLOUT_CONFIG_VERSION=${ENGINE_ROLLOUT_CFGVER})
# Build identity is consumed only by break_version.c inside this target; the
# test target injects the same value itself.
target_compile_definitions(engine PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")

if(WIN32 AND STREAMLINE_ROOT)
    enable_language(CXX)
    add_library(sl_dlss_streamline_adapter STATIC
        src/renderer/sl_dlss_streamline_adapter.cpp)
    target_include_directories(sl_dlss_streamline_adapter PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${STREAMLINE_ROOT}/include)
    target_compile_features(sl_dlss_streamline_adapter PRIVATE cxx_std_14)
    target_compile_definitions(sl_dlss_streamline_adapter PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX)
    target_compile_definitions(engine PRIVATE ENGINE_STREAMLINE_CPP_ADAPTER=1)
    target_link_libraries(engine PRIVATE sl_dlss_streamline_adapter)
endif()
if(SHADERC_INCLUDE_DIR)
    # Unconditional-when-found: the include is harmless where shaderc is
    # absent, and guarding it on platform/Vulkan conditions left macOS CI
    # without the -I for rhi_vk.c (fatal 'shaderc/shaderc.h' not found)
    # even though the header and cache value were verified present.
    target_include_directories(engine PRIVATE ${SHADERC_INCLUDE_DIR})
endif()

# Plan C Task 11 legacy: this PUBLIC define used to switch the main.c /
# renderer shader-file #ifdefs so the Metal lane read the *_vk corpus
# (its offline manifest is keyed on those bytes). Plan E deleted every
# consumer — it is now a no-op retained only for build-compat. Shader
# selection follows caps.shader_variant. The native Metal backend consumes
# the offline MSL manifest generated from the Vulkan-layout GLSL corpus, so
# its capabilities select that source set.
if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal")
    target_compile_definitions(engine PUBLIC ENGINE_SHADER_CORPUS_VK=1)
endif()
if(ENGINE_VULKAN OR ENGINE_PLATFORM STREQUAL "macos")
    # rt_trace.c compiles <vulkan/vulkan.h> into the engine target under
    # ENGINE_VULKAN; brew's vulkan-headers keg is not on the default
    # macOS search path (Linux gets /usr/include via libvulkan-dev), so
    # the include dir must reach the engine target explicitly.
    target_include_directories(engine PRIVATE ${Vulkan_INCLUDE_DIRS})
endif()

include(CTest)
if(ENGINE_BUILD_TESTS)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        add_executable(test_platform_time tests/test_platform_time.c src/platform/time.c)
        target_include_directories(test_platform_time PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(test_platform_time PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_options(test_platform_time PRIVATE "-Wl,--wrap=nanosleep")
        target_link_libraries(test_platform_time PRIVATE m)
        add_test(NAME test_platform_time COMMAND test_platform_time)

        add_executable(test_platform_time_qnx tests/test_platform_time_qnx.c src/platform/time.c)
        target_include_directories(test_platform_time_qnx PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(test_platform_time_qnx PRIVATE
            ENGINE_PLATFORM_TIME_QNX_TEST=1
            ENGINE_PLATFORM_TIME_QNX_TEST_MAX_TIME_T_SECONDS=4294967295ULL
            _POSIX_C_SOURCE=200809L)
        target_link_options(test_platform_time_qnx PRIVATE
            "-Wl,--wrap=clock_gettime" "-Wl,--wrap=clock_nanosleep")
        target_link_libraries(test_platform_time_qnx PRIVATE m)
        add_test(NAME test_platform_time_qnx COMMAND test_platform_time_qnx)
        set_tests_properties(test_platform_time test_platform_time_qnx PROPERTIES
            LABELS "headless;platform;host_sim" TIMEOUT 30)
    endif()

    add_executable(test_platform_compat tests/test_platform_compat.c)
    target_include_directories(test_platform_compat PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_MACOS=1)
    elseif(ENGINE_PLATFORM STREQUAL "ios")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_IOS=1)
    elseif(ENGINE_PLATFORM STREQUAL "android")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_ANDROID=1)
    elseif(ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_HARMONYOS=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_platform_compat PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    add_test(NAME test_platform_compat COMMAND test_platform_compat)

    foreach(_compat_name IN ITEMS MACOS IOS ANDROID HARMONYOS QNX)
        string(TOLOWER "${_compat_name}" _compat_lower)
        add_executable(test_platform_compat_${_compat_lower}
            tests/test_platform_compat_simulated.c)
        target_include_directories(test_platform_compat_${_compat_lower}
            PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(test_platform_compat_${_compat_lower}
            PRIVATE SIMULATE_${_compat_name}=1)
        add_test(NAME test_platform_compat_${_compat_lower}
            COMMAND test_platform_compat_${_compat_lower})
    endforeach()

    # QNX Screen descriptor variant: same simulated harness with the Screen
    # window layer compiled in — header-only, runs on every host lane.
    add_executable(test_platform_compat_qnx_screen
        tests/test_platform_compat_simulated.c)
    target_include_directories(test_platform_compat_qnx_screen
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_platform_compat_qnx_screen PRIVATE
        SIMULATE_QNX=1 ENGINE_QNX_SCREEN=1)
    add_test(NAME test_platform_compat_qnx_screen
        COMMAND test_platform_compat_qnx_screen)

    # QNX Screen + explicit Vulkan descriptor variant.
    add_executable(test_platform_compat_qnx_screen_vk
        tests/test_platform_compat_simulated.c)
    target_include_directories(test_platform_compat_qnx_screen_vk
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(test_platform_compat_qnx_screen_vk PRIVATE
        SIMULATE_QNX=1 ENGINE_QNX_SCREEN=1 ENGINE_VULKAN=1)
    add_test(NAME test_platform_compat_qnx_screen_vk
        COMMAND test_platform_compat_qnx_screen_vk)

    # QNX Screen window layer compiled against a fake Screen SDK
    # (tests/fake_qnx_screen): fixed borderless-fullscreen contract (FS4),
    # cancellable close, input and init-failure cleanup on every host lane.
    # The _vk variant pins SCREEN_USAGE_VULKAN for ENGINE_VULKAN builds.
    if(NOT ENGINE_PLATFORM STREQUAL "qnx")
        add_executable(test_platform_screen_simulated
            tests/test_platform_screen_simulated.c
            src/platform/window_screen.c
            src/platform/input.c
            src/platform/input_extended.c
            src/platform/platform_config.c)
        target_include_directories(test_platform_screen_simulated PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_qnx_screen)
        target_compile_definitions(test_platform_screen_simulated PRIVATE
            ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1)
        target_link_libraries(test_platform_screen_simulated PRIVATE m)
        add_test(NAME test_platform_screen_simulated
            COMMAND test_platform_screen_simulated)
        set_tests_properties(test_platform_screen_simulated PROPERTIES
            LABELS "headless;platform_contract")

        add_executable(test_platform_screen_simulated_vk
            tests/test_platform_screen_simulated.c
            src/platform/window_screen.c
            src/platform/input.c
            src/platform/input_extended.c
            src/platform/platform_config.c)
        target_include_directories(test_platform_screen_simulated_vk PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_qnx_screen)
        target_compile_definitions(test_platform_screen_simulated_vk PRIVATE
            ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1 ENGINE_VULKAN=1)
        target_link_libraries(test_platform_screen_simulated_vk PRIVATE m)
        add_test(NAME test_platform_screen_simulated_vk
            COMMAND test_platform_screen_simulated_vk)
        set_tests_properties(test_platform_screen_simulated_vk PROPERTIES
            LABELS "headless;platform_contract")

        # QNX P8 CPU readback -> Screen post module against the same fake
        # SDK, with injected readback/allocator (no Vulkan device).
        add_executable(test_rhi_vk_screen_post
            tests/test_rhi_vk_screen_post.c
            src/rhi/rhi_vk_screen_post.c
            src/core/log.c)
        target_include_directories(test_rhi_vk_screen_post PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/tests
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_qnx_screen)
        target_compile_definitions(test_rhi_vk_screen_post PRIVATE
            ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1)
        add_test(NAME test_rhi_vk_screen_post COMMAND test_rhi_vk_screen_post)
        set_tests_properties(test_rhi_vk_screen_post PROPERTIES
            LABELS "headless;platform_contract")
    endif()

    # QNX Screen keymap: pure integer mapping, host-testable on every lane;
    # window_screen.c static-asserts the mirrored constants against
    # <sys/keycodes.h> on real cross builds.
    add_executable(test_screen_keymap tests/test_screen_keymap.c)
    target_include_directories(test_screen_keymap PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    add_test(NAME test_screen_keymap COMMAND test_screen_keymap)

    # Borderless-fullscreen window-mode state machine (platform/window_mode.h):
    # pure, header-only, shared by every window backend.
    add_executable(test_platform_window_mode tests/test_platform_window_mode.c)
    target_include_directories(test_platform_window_mode PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_platform_window_mode PRIVATE SIMULATE_WAYLAND=1)
    add_test(NAME test_platform_window_mode COMMAND test_platform_window_mode)
    set_tests_properties(test_platform_window_mode PROPERTIES
        LABELS "headless;platform_contract")

    foreach(_wsi_name IN ITEMS WAYLAND WIN32 COCOA ANDROID IOS QNX_SCREEN)
        string(TOLOWER "${_wsi_name}" _wsi_lower)
        add_executable(test_platform_wsi_lifecycle_${_wsi_lower}
            tests/test_platform_wsi_lifecycle.c)
        target_include_directories(test_platform_wsi_lifecycle_${_wsi_lower}
            PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_platform_wsi_lifecycle_${_wsi_lower}
            PRIVATE SIMULATE_${_wsi_name}=1)
        add_test(NAME test_platform_wsi_lifecycle_${_wsi_lower}
            COMMAND test_platform_wsi_lifecycle_${_wsi_lower})
    endforeach()

    set(_wsi_compile_targets "")
    function(add_wsi_compile_case name expected)
        set(target test_platform_wsi_compile_${name})
        add_library(${target} OBJECT EXCLUDE_FROM_ALL
            tests/test_platform_wsi_compile_matrix.c)
        target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(${target} PRIVATE
            EXPECTED_BACKEND_VALUE=${expected} ${ARGN})
        set(_wsi_compile_targets ${_wsi_compile_targets} ${target} PARENT_SCOPE)
    endfunction()
    add_wsi_compile_case(ios_before_macos 5 ENGINE_PLATFORM_IOS=1 ENGINE_PLATFORM_MACOS=1)
    add_wsi_compile_case(qnx_unavailable 0 ENGINE_PLATFORM_QNX=1)
    add_wsi_compile_case(qnx_screen 6 ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1)
    add_wsi_compile_case(sim_qnx_screen 6 SIMULATE_QNX_SCREEN=1)
    add_wsi_compile_case(sim_qnx_screen_real_windows 6
        SIMULATE_QNX_SCREEN=1 ENGINE_PLATFORM_WINDOWS=1)
    add_wsi_compile_case(harmonyos_unavailable 0 ENGINE_PLATFORM_HARMONYOS=1)
    add_wsi_compile_case(no_platform_unavailable 0)
    add_wsi_compile_case(sim_ios_real_macos 5 SIMULATE_IOS=1 ENGINE_PLATFORM_MACOS=1)
    add_wsi_compile_case(sim_cocoa_real_ios_macos 3
        SIMULATE_COCOA=1 ENGINE_PLATFORM_IOS=1 ENGINE_PLATFORM_MACOS=1)
    add_wsi_compile_case(sim_wayland_real_windows 1 SIMULATE_WAYLAND=1 ENGINE_PLATFORM_WINDOWS=1)
    add_custom_target(test_platform_wsi_compile_matrix DEPENDS ${_wsi_compile_targets})
    add_test(NAME test_platform_wsi_compile_matrix
        COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_CURRENT_BINARY_DIR}"
            --target test_platform_wsi_compile_matrix -j3)
    set_tests_properties(test_platform_wsi_compile_matrix PROPERTIES
        LABELS "headless;platform_contract"
        RESOURCE_LOCK engine_nested_build_tree)
endif()

# glad.c is generated code — suppress pedantic warnings (void* to fn ptr casts)
add_library(glad STATIC external/glad.c)
target_include_directories(glad PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external)
if(NOT MSVC)
    target_compile_options(glad PRIVATE -Wno-pedantic)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        # Not every clang knows this option, and the global -Werror turns an
        # unknown warning option into a build error.
        include(CheckCCompilerFlag)
        check_c_compiler_flag(-Wno-unused-but-set-global ENGINE_HAS_WNO_UNUSED_BUT_SET_GLOBAL)
        if(ENGINE_HAS_WNO_UNUSED_BUT_SET_GLOBAL)
            target_compile_options(glad PRIVATE -Wno-unused-but-set-global)
        endif()
    endif()
else()
    # MSVC: suppress glad-specific warnings (void* <-> function pointer casts)
    target_compile_options(glad PRIVATE /wd4055 /wd4152)
endif()

# --- RHI backend libraries (multi-backend spec §4.8) ---
# Each backend compiles as its own static library exporting the same rhi_*
# symbol set; an executable links engine plus exactly one backend library via
# engine_link_rhi_backend(). EXCLUDE_FROM_ALL keeps the non-selected backend
# out of the default build (nothing references it). engine_rhi_headless is
# always built: the direct-source RHI contract tests link it unconditionally.
add_library(engine_rhi_opengl STATIC EXCLUDE_FROM_ALL src/rhi/rhi_gl.c)
target_include_directories(engine_rhi_opengl PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)
target_link_libraries(engine_rhi_opengl PUBLIC engine PRIVATE glad)
if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
    # Runtime fallback build: the GL backend exports rhi_gl_rhi_* only; the
    # public rhi_* symbols come from engine_rhi_runtime's forwarders.
    target_compile_definitions(engine_rhi_opengl PRIVATE
        RHI_BACKEND_NAMESPACE_GL=1 ENGINE_RHI_MULTI_BACKEND=1)
endif()

add_library(engine_rhi_headless STATIC src/rhi/rhi_headless.c)
target_include_directories(engine_rhi_headless PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src)
# ENGINE_RHI_TEST arms the rhi_test_gl_cache_* hooks consumed by the
# direct-source RHI contract tests that link this library.
target_compile_definitions(engine_rhi_headless PRIVATE ENGINE_RHI_TEST=1)

if(APPLE AND ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal")
    enable_language(OBJC)
    add_library(engine_rhi_metal STATIC src/rhi/rhi_metal.m)
    target_include_directories(engine_rhi_metal PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)
    target_compile_definitions(engine_rhi_metal PRIVATE ENGINE_RHI_BACKEND_METAL=1)
    # ENGINE_RHI_TEST arms the rhi_test_metal_set_suspended hook consumed by
    # test_rhi_metal_frame_lifecycle (same precedent as engine_rhi_headless).
    target_compile_definitions(engine_rhi_metal PRIVATE ENGINE_RHI_TEST=1)
    # 系统框架头无法满足 -Werror -pedantic；手动引用计数（见 rhi_metal.m 头注）。
    set_source_files_properties(src/rhi/rhi_metal.m PROPERTIES
        COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-fno-objc-arc")
    target_link_libraries(engine_rhi_metal PRIVATE
        "-framework Metal" "-framework QuartzCore" "-framework Foundation")
    if(ENGINE_PLATFORM STREQUAL "macos")
        target_link_libraries(engine_rhi_metal PRIVATE "-framework Cocoa")
    endif()

    # Plan C Task 10: offline GLSL -> SPIR-V -> MSL -> metallib shader
    # pipeline. Tools are locked at configure time (HINTS cover the brew
    # prefix); a missing tool is an honest FATAL_ERROR, never a silent
    # fallback to runtime compilation.
    find_program(ENGINE_METAL_GLSLC glslc
        HINTS /opt/homebrew/bin /usr/local/bin REQUIRED)
    find_program(ENGINE_METAL_SPIRV_CROSS spirv-cross
        HINTS /opt/homebrew/bin /usr/local/bin REQUIRED)
    find_program(ENGINE_METAL_XCRUN xcrun REQUIRED)
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        # Device and Simulator metallibs are incompatible. The SDK is fixed at
        # configure time; an Xcode -destination alone cannot retarget this
        # offline shader build.
        if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
            set(METAL_SHADER_SDK iphonesimulator)
        else()
            set(METAL_SHADER_SDK iphoneos)
        endif()
    else()
        set(METAL_SHADER_SDK macosx)
    endif()
    message(STATUS "Metal shader SDK: ${METAL_SHADER_SDK}")
    add_executable(gen_metal_shader_manifest
        tools/gen_metal_shader_manifest.c)
    target_include_directories(gen_metal_shader_manifest PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)

    # M6 handoff (Task 14): the generator above targets the BUILD
    # platform, so an iOS cross-compile cannot run it on the macOS host.
    # Cross-compiling (iOS): host-compile a copy with the system
    # compiler at configure time and use it in the custom command.
    # Native (macOS): use the target as before.
    # xcode-select points at CommandLineTools on this host; xcrun metal
    # needs DEVELOPER_DIR=<Xcode>. Bake the configure-time value, falling
    # back to the standard Xcode path.
    if(NOT DEFINED ENGINE_METAL_DEVELOPER_DIR)
        set(ENGINE_METAL_DEVELOPER_DIR "$ENV{DEVELOPER_DIR}")
    endif()
    if(ENGINE_METAL_DEVELOPER_DIR STREQUAL "")
        set(ENGINE_METAL_DEVELOPER_DIR
            "/Applications/Xcode.app/Contents/Developer")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
        set(METAL_SHADER_GEN
            ${CMAKE_CURRENT_BINARY_DIR}/gen_metal_shader_manifest_host)
        execute_process(
            COMMAND ${CMAKE_COMMAND} -E env
                "DEVELOPER_DIR=${ENGINE_METAL_DEVELOPER_DIR}"
                ${ENGINE_METAL_XCRUN} --sdk macosx --show-sdk-path
            RESULT_VARIABLE metal_host_sdk_rc
            OUTPUT_VARIABLE METAL_HOST_SDKROOT
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT metal_host_sdk_rc EQUAL 0 OR METAL_HOST_SDKROOT STREQUAL "")
            message(FATAL_ERROR "macOS host SDK for shader manifest generator unavailable")
        endif()
        execute_process(
            COMMAND ${CMAKE_COMMAND} -E env
                --unset=SDKROOT --unset=CFLAGS --unset=CPPFLAGS
                --unset=CXXFLAGS --unset=LDFLAGS --unset=CPATH
                --unset=C_INCLUDE_PATH --unset=LIBRARY_PATH
                --unset=DYLD_LIBRARY_PATH --unset=DYLD_FRAMEWORK_PATH
                --unset=DYLD_FALLBACK_LIBRARY_PATH
                --unset=DYLD_FALLBACK_FRAMEWORK_PATH
                cc -target ${CMAKE_HOST_SYSTEM_PROCESSOR}-apple-macosx
                -isysroot ${METAL_HOST_SDKROOT} -O1 -std=c11
                -I${CMAKE_CURRENT_SOURCE_DIR}/src
                -I${CMAKE_CURRENT_SOURCE_DIR}/external
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_metal_shader_manifest.c
                -o ${METAL_SHADER_GEN}
            RESULT_VARIABLE metal_gen_host_rc)
        if(NOT metal_gen_host_rc EQUAL 0)
            message(FATAL_ERROR "host gen_metal_shader_manifest build failed")
        endif()
    else()
        set(METAL_SHADER_GEN gen_metal_shader_manifest)
    endif()
    set(METAL_SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/metal_shaders)
    file(GLOB METAL_SHADER_INPUTS CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*_vk.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*_vk.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/particle.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/depth_only.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/depth_only.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.comp)
    get_filename_component(ENGINE_METAL_GLSLC_DIR
        ${ENGINE_METAL_GLSLC} DIRECTORY)
    get_filename_component(ENGINE_METAL_SPIRV_CROSS_DIR
        ${ENGINE_METAL_SPIRV_CROSS} DIRECTORY)
    add_custom_command(
        OUTPUT ${METAL_SHADER_OUT_DIR}/engine.metallib
               ${METAL_SHADER_OUT_DIR}/rhi_metal_shader_manifest.c
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=${ENGINE_METAL_GLSLC_DIR}:${ENGINE_METAL_SPIRV_CROSS_DIR}:$ENV{PATH}"
            "DEVELOPER_DIR=${ENGINE_METAL_DEVELOPER_DIR}"
            sh ${CMAKE_CURRENT_SOURCE_DIR}/tools/compile_metal_shaders.sh
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders ${METAL_SHADER_OUT_DIR}
            ${METAL_SHADER_SDK}
        COMMAND ${METAL_SHADER_GEN}
            ${CMAKE_CURRENT_SOURCE_DIR}/shaders ${METAL_SHADER_OUT_DIR}
            ${METAL_SHADER_OUT_DIR}/msl
            ${METAL_SHADER_OUT_DIR}/manifest.lines
            ${METAL_SHADER_OUT_DIR}/rhi_metal_shader_manifest.c
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/compile_metal_shaders.sh
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_metal_shader_manifest.c
            ${METAL_SHADER_INPUTS}
        COMMENT "GLSL -> SPIR-V -> MSL -> engine.metallib + manifest"
        VERBATIM)
    add_custom_target(engine_metal_shaders DEPENDS
        ${METAL_SHADER_OUT_DIR}/engine.metallib
        ${METAL_SHADER_OUT_DIR}/rhi_metal_shader_manifest.c)
    add_dependencies(engine_rhi_metal engine_metal_shaders)
    # engine.metallib beside the executables, copied once. Every consumer
    # used to copy it in its own POST_BUILD step into the same directory;
    # parallel copy_if_different runs to one destination race and fail with
    # "No such file or directory". Executables in this project share
    # CMAKE_CURRENT_BINARY_DIR; app bundles (iOS engine_demo) copy their own.
    # iOS executables are app bundles (CMAKE_MACOSX_BUNDLE defaults ON):
    # each copies into its own bundle, so there is nothing to share.
    if(NOT ENGINE_PLATFORM STREQUAL "ios")
        get_property(engine_metal_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
        if(engine_metal_multi_config)
            set(ENGINE_METALLIB_EXE_DIR ${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>)
        else()
            set(ENGINE_METALLIB_EXE_DIR ${CMAKE_CURRENT_BINARY_DIR})
        endif()
        add_custom_command(
            OUTPUT ${ENGINE_METALLIB_EXE_DIR}/engine.metallib
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${METAL_SHADER_OUT_DIR}/engine.metallib
                ${ENGINE_METALLIB_EXE_DIR}/engine.metallib
            DEPENDS ${METAL_SHADER_OUT_DIR}/engine.metallib
            COMMENT "engine.metallib -> executable directory"
            VERBATIM)
        add_custom_target(engine_metallib_beside_executables DEPENDS
            ${ENGINE_METALLIB_EXE_DIR}/engine.metallib)
        add_dependencies(engine_metallib_beside_executables engine_metal_shaders)
    endif()
    target_sources(engine_rhi_metal PRIVATE
        ${METAL_SHADER_OUT_DIR}/rhi_metal_shader_manifest.c)
endif()

if(ENGINE_VULKAN OR (ENGINE_PLATFORM STREQUAL "macos" AND
   NOT ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal"))
    add_library(engine_rhi_vulkan STATIC EXCLUDE_FROM_ALL src/rhi/rhi_vk.c)
    if(ENGINE_PLATFORM STREQUAL "qnx")
        target_sources(engine_rhi_vulkan PRIVATE src/rhi/rhi_vk_screen_post.c)
        target_include_directories(engine_rhi_vulkan PRIVATE ${ENGINE_QNX_SCREEN_INCLUDE_DIR})
    endif()
    target_include_directories(engine_rhi_vulkan PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)
    if(SHADERC_INCLUDE_DIR)
        target_include_directories(engine_rhi_vulkan PRIVATE ${SHADERC_INCLUDE_DIR})
    endif()
    target_compile_definitions(engine_rhi_vulkan PRIVATE ENGINE_VULKAN=1)
    target_link_libraries(engine_rhi_vulkan PUBLIC engine
        PRIVATE Vulkan::Vulkan ${SHADERC_LIB})
    if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        target_compile_definitions(engine_rhi_vulkan PRIVATE
            RHI_BACKEND_NAMESPACE_VK=1 ENGINE_RHI_MULTI_BACKEND=1)
        # Dispatch forwarders + runtime chain + both binding tables. The
        # binding TUs include the rename headers, so they must see the same
        # include dirs and ENGINE_VULKAN-gated declarations as the backends.
        add_library(engine_rhi_runtime STATIC EXCLUDE_FROM_ALL
            src/rhi/dispatch/rhi_dispatch.c
            src/rhi/dispatch/rhi_api_bind_gl.c
            src/rhi/dispatch/rhi_api_bind_vk.c
            src/rhi/rhi_runtime.c
            src/rhi/rhi_runtime_backends.c)
        target_include_directories(engine_rhi_runtime PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)
        target_compile_definitions(engine_rhi_runtime PRIVATE ENGINE_VULKAN=1
            PUBLIC ENGINE_RHI_MULTI_BACKEND=1)
        target_link_libraries(engine_rhi_runtime PUBLIC engine
            engine_rhi_vulkan engine_rhi_opengl)
    endif()
endif()

# Native D3D12 backend (plan D): Windows-only static library with real
# device/queue/fence init (Task 3). Not EXCLUDE_FROM_ALL — the library
# only exists when d3d12 is the effective backend.
if(WIN32 AND ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "d3d12")
    add_library(engine_rhi_d3d12 STATIC src/rhi/rhi_d3d12.c)
    target_include_directories(engine_rhi_d3d12 PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(engine_rhi_d3d12 PRIVATE ENGINE_RHI_BACKEND_D3D12=1)
    target_link_libraries(engine_rhi_d3d12 PUBLIC engine PRIVATE d3d12 dxgi dxguid)
    if(ENGINE_D3D12_DEBUG)
        target_compile_definitions(engine_rhi_d3d12 PRIVATE ENGINE_D3D12_DEBUG=1)
    endif()
    # Task 8: deploy the locked Agility SDK runtime next to every d3d12
    # executable. D3D12SDKPath=".\" (rhi_d3d12.c) makes d3d12.dll bind
    # D3D12Core.dll from the executable directory, and the debug layer
    # (ENGINE_D3D12_DEBUG) additionally needs d3d12SDKLayers.dll from the
    # same pinned package. Executables (tests included) land in
    # ${CMAKE_BINARY_DIR}, so a single copy covers all consumers.
    set(ENGINE_D3D12_AGILITY_BIN
        "${CMAKE_CURRENT_SOURCE_DIR}/external/d3d12/agility/build/native/bin/x64")
    foreach(_d3d12_redist D3D12Core.dll d3d12SDKLayers.dll)
        if(NOT EXISTS "${ENGINE_D3D12_AGILITY_BIN}/${_d3d12_redist}")
            message(FATAL_ERROR
                "${_d3d12_redist} missing; run cmake -P engine/tools/fetch_d3d12_agility_sdk.cmake")
        endif()
    endforeach()
    add_custom_command(TARGET engine_rhi_d3d12 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ENGINE_D3D12_AGILITY_BIN}/D3D12Core.dll" "${CMAKE_BINARY_DIR}/D3D12Core.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${ENGINE_D3D12_AGILITY_BIN}/d3d12SDKLayers.dll" "${CMAKE_BINARY_DIR}/d3d12SDKLayers.dll")
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        # Same Windows-SDK-header exemption set as the legacy test registration.
        if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            set(_d3d12_sdk_quiet "/clang:-Wno-nonportable-include-path;/clang:-Wno-ignored-pragma-intrinsic;/clang:-Wno-pragma-pack;/clang:-Wno-unknown-pragmas;/clang:-Wno-microsoft-anon-tag")
        else()
            # clang in GNU mode does not accept /clang: pass-through options.
            set(_d3d12_sdk_quiet "-Wno-nonportable-include-path;-Wno-ignored-pragma-intrinsic;-Wno-pragma-pack;-Wno-unknown-pragmas;-Wno-microsoft-anon-tag")
        endif()
        set_source_files_properties(src/rhi/rhi_d3d12.c PROPERTIES
            COMPILE_OPTIONS "${_d3d12_sdk_quiet}")
    endif()

    # Task 6: build-time HLSL -> DXIL compilation with the vendored dxc
    # (Task 1 lock; same vendored-first lookup as
    # tests/test_d3d12_shader_compile_gate.cmake). Decision record: HLSL
    # sources are HAND-AUTHORED sidecars next to the GLSL pipelines
    # (shaders/*_hlsl.{vert,frag,comp}), not GLSL translations. The D3D12
    # renderer pipeline list below is asserted against the sidecars — a
    # referenced pipeline without its *_hlsl.* twin fails the build with an
    # explicit list (no silent skip); pipelines are migrated incrementally.
    set(ENGINE_DXC "${CMAKE_CURRENT_SOURCE_DIR}/external/VulkanSDK/Bin/dxc.exe")
    if(NOT EXISTS "${ENGINE_DXC}")
        # find_program is a no-op when the output variable is already set to a
        # non-NOTFOUND value; clear the vendored default first or the search
        # silently keeps a nonexistent path (CI: vendored dxc is local-only).
        unset(ENGINE_DXC)
        find_program(ENGINE_DXC NAMES dxc dxc.exe REQUIRED)
    endif()
    set(ENGINE_D3D12_HLSL_PIPELINES blit myui blinn_phong skybox terrain water)
    set(_d3d12_missing_sidecars "")
    foreach(_pipe IN LISTS ENGINE_D3D12_HLSL_PIPELINES)
        foreach(_stage vert frag)
            if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${_pipe}_hlsl.${_stage}")
                string(APPEND _d3d12_missing_sidecars
                    "\n  shaders/${_pipe}_hlsl.${_stage} (renderer pipeline '${_pipe}')")
            endif()
        endforeach()
    endforeach()
    if(_d3d12_missing_sidecars)
        message(FATAL_ERROR
            "D3D12 HLSL sidecar assertion failed — every renderer-referenced pipeline must have a hand-authored *_hlsl.* twin (no silent skip):${_d3d12_missing_sidecars}")
    endif()
    file(GLOB ENGINE_D3D12_HLSL CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*_hlsl.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*_hlsl.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*_hlsl.comp)
    set(ENGINE_D3D12_DXIL "")
    foreach(_hlsl IN LISTS ENGINE_D3D12_HLSL)
        get_filename_component(_name "${_hlsl}" NAME)
        if(_hlsl MATCHES "\\.vert$")
            set(_profile vs_6_0)
            # SV_StartInstanceLocation (the indirect draw's first_instance, the
            # GLSL gl_BaseInstance) is a vertex input only from shader model 6.8.
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_hlsl}")
            file(READ "${_hlsl}" _hlsl_src)
            string(FIND "${_hlsl_src}" "SV_StartInstanceLocation" _hlsl_si_pos)
            if(NOT _hlsl_si_pos EQUAL -1)
                set(_profile vs_6_8)
            endif()
        elseif(_hlsl MATCHES "\\.frag$")
            set(_profile ps_6_0)
        else()
            set(_profile cs_6_0)
        endif()
        set(_dxil "${CMAKE_CURRENT_BINARY_DIR}/shaders_d3d12/${_name}.dxil")
        add_custom_command(
            OUTPUT "${_dxil}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders_d3d12"
            COMMAND "${ENGINE_DXC}" -T ${_profile} -E main -Fo "${_dxil}" "${_hlsl}"
            DEPENDS "${_hlsl}"
            COMMENT "dxc ${_profile}: ${_name}")
        list(APPEND ENGINE_D3D12_DXIL "${_dxil}")
    endforeach()
    add_custom_target(engine_shaders_d3d12 ALL DEPENDS ${ENGINE_D3D12_DXIL})
    add_dependencies(engine_rhi_d3d12 engine_shaders_d3d12)
    # Runtime lookup: HLSL source (text reflection + uniform markers) from
    # the source tree, precompiled DXIL from the build tree. A missing DXIL
    # (precompile skipped/failed) makes rhi_shader_create refuse the shader.
    target_compile_definitions(engine_rhi_d3d12 PRIVATE
        RHI_D3D12_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
        RHI_D3D12_SHADER_DXIL_DIR="${CMAKE_CURRENT_BINARY_DIR}/shaders_d3d12")
endif()

# An app bundle loads engine.metallib from inside itself; each bundle is its
# own destination, so a per-target copy cannot race.
function(engine_copy_metallib_into_bundle target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${METAL_SHADER_OUT_DIR}/engine.metallib
            $<TARGET_FILE_DIR:${target}>/engine.metallib)
endfunction()

# Link exactly one RHI backend into a consumer executable. Headless
# contract tests do NOT call this helper; they link engine_rhi_headless.
function(engine_link_rhi_backend target)
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal")
        target_link_libraries(${target} PRIVATE engine_rhi_metal)
        if(APPLE)
            # Task 10: engine.metallib must sit beside the executable
            # (rhi_device_create loads it relative to the main bundle). A
            # bundle gets its own copy inside it; plain executables share the
            # one engine_metallib_beside_executables writes.
            add_dependencies(${target} engine_metal_shaders)
            get_target_property(target_is_bundle ${target} MACOSX_BUNDLE)
            if(target_is_bundle OR NOT TARGET engine_metallib_beside_executables)
                engine_copy_metallib_into_bundle(${target})
            else()
                add_dependencies(${target} engine_metallib_beside_executables)
            endif()
        endif()
    elseif(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "d3d12")
        target_link_libraries(${target} PRIVATE engine_rhi_d3d12)
    elseif(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        # Runtime selection: vulkan first, opengl as the last-resort fallback.
        target_link_libraries(${target} PRIVATE engine_rhi_runtime
            engine_rhi_vulkan engine_rhi_opengl)
    elseif(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "vulkan")
        target_link_libraries(${target} PRIVATE engine_rhi_vulkan)
    elseif(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "opengl")
        target_link_libraries(${target} PRIVATE engine_rhi_opengl)
    elseif(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "headless")
        # QNX milestone: every rhi entry point fails closed at runtime;
        # linking headless keeps the build graph valid on the target.
        target_link_libraries(${target} PRIVATE engine_rhi_headless)
    else()
        message(FATAL_ERROR
            "engine_link_rhi_backend: no backend library for ENGINE_RHI_BACKEND_EFFECTIVE=${ENGINE_RHI_BACKEND_EFFECTIVE}")
    endif()
endfunction()

# Vendored Lua 5.4 (external/lua). Built as a single translation unit via
# onelua.c with MAKE_LIB; third-party code so warnings are silenced (it cannot
# satisfy the engine's -Werror -pedantic).
add_library(lua STATIC external/lua/onelua.c)
target_compile_definitions(lua PRIVATE MAKE_LIB)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # iOS has no system(); loslib.c gates it behind LUA_USE_IOS.
    target_compile_definitions(lua PRIVATE LUA_USE_IOS)
endif()
target_include_directories(lua PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external)
# Lua calls libm (floor/pow/fmod/...). A static archive resolves left to right,
# so the math library has to follow liblua.a on every consumer's link line;
# an INTERFACE dependency guarantees that regardless of how a target orders
# its own `m`. On Windows and Apple that dependency is the empty interface
# target above (CRT / libSystem already export libm).
target_link_libraries(lua PUBLIC m)
if(MSVC)
    target_compile_options(lua PRIVATE /w)
else()
    target_compile_options(lua PRIVATE -w)
endif()

# Formal optional Stage 3 Lua runtime facade. One runtime = one lua_State =
# one owner thread behind an opaque handle; scripts reach the host only
# through the bounded break.ecs/break.config batch API and run in a
# whitelisted module sandbox. Top-level like the other formal
# optional libraries (runtime_core precedent) — built regardless of
# ENGINE_BUILD_TESTS, and deliberately NOT linked into engine, engine_demo,
# or dxx_break; consumers opt in explicitly in later tasks. Links the
# vendored Lua 5.4 target PUBLIC so consumers inherit its external/ include
# dir; the public header itself only needs src/.
add_library(break_lua STATIC src/script/break_lua_runtime.c src/script/break_lua_module.c src/script/break_lua_value.c src/script/break_lua_binding.c src/script/break_lua_table.c)
set_property(TARGET break_lua PROPERTY C_STANDARD 11)
target_include_directories(break_lua PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_lua PUBLIC lua)

add_library(break_lua_debug STATIC src/script/break_lua_debug.c)
set_property(TARGET break_lua_debug PROPERTY C_STANDARD 11)
target_include_directories(break_lua_debug PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_lua_debug PUBLIC break_lua)

add_library(break_kernel_lua STATIC src/kernel/break_kernel_lua.c)
set_property(TARGET break_kernel_lua PROPERTY C_STANDARD 11)
target_include_directories(break_kernel_lua PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_kernel_lua PUBLIC break_kernel break_lua)

option(CORE_APP_ENABLE_NETWORK "Enable the optional authenticated Snowflake channel" OFF)
add_library(core_app_input STATIC
    apps/core_app/scenario.c
    apps/core_app/core_app_input.c
    apps/core_app/core_app_actions.c)
set_property(TARGET core_app_input PROPERTY C_STANDARD 11)
target_include_directories(core_app_input PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
target_link_libraries(core_app_input PUBLIC engine break_kernel)

add_library(core_app_remote_voice STATIC apps/core_app/core_app_remote_voice.c)
set_property(TARGET core_app_remote_voice PROPERTY C_STANDARD 11)
target_include_directories(core_app_remote_voice PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
target_link_libraries(core_app_remote_voice PUBLIC engine)

add_library(core_app_runtime STATIC
    apps/core_app/core_app.c
    apps/core_app/core_app_audio.c
    apps/core_app/core_app_voice.c
    apps/core_app/core_app_render.c
    apps/core_app/core_app_checkpoint.c
    apps/core_app/core_app_simulation.c)
# The snapshot channel is a separate bounded library: the runtime source list
# above is a pinned contract, and this module is present in every build
# (its default-off switch lives in the application config, not in CMake).
# core_app's cutscene: the movie port plus the XML loader it needs, so the
# runtime source list and engine stay as pinned.
add_library(core_app_movie STATIC
    apps/core_app/core_app_movie.c
    src/movie/movie_xml.c
    src/movie/movie_sequence.c
    src/movie/movie_playback.c
    src/movie/movie_entity_node.c
    src/movie/movie_camera_node.c
    src/movie/movie_camera_math.c
    src/movie/movie_cvar_node.c
    src/movie/movie_environment_shake.c
    src/movie/movie_event_node.c
    src/movie/movie_noise.c
    src/movie/movie_script_var_node.c
    src/movie/movie_material_node.c
    src/movie/movie_scene_node.c
    src/movie/movie_spline.c
    src/movie/movie_track.c
    src/movie/movie_view.c
    src/movie/movie_view_shake_node.c
    src/system/break_xml.c)
set_property(TARGET core_app_movie PROPERTY C_STANDARD 11)
target_include_directories(core_app_movie PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
target_link_libraries(core_app_movie PUBLIC m)

add_library(core_app_network STATIC apps/core_app/core_app_network.c)
set_property(TARGET core_app_network PROPERTY C_STANDARD 11)
target_include_directories(core_app_network PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_library(core_app_prediction_context STATIC
    apps/core_app/core_app_prediction_context.c)
set_property(TARGET core_app_prediction_context PROPERTY C_STANDARD 11)
target_include_directories(core_app_prediction_context PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
target_link_libraries(core_app_prediction_context PUBLIC m)
add_library(core_app_character_prediction STATIC
    apps/core_app/core_app_character_prediction.c)
set_property(TARGET core_app_character_prediction PROPERTY C_STANDARD 11)
target_include_directories(core_app_character_prediction PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
target_link_libraries(core_app_character_prediction PUBLIC break_kernel m)
set_property(TARGET core_app_runtime PROPERTY C_STANDARD 11)
target_include_directories(core_app_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(core_app_runtime PUBLIC
    engine break_kernel core_app_input break_ai break_flow break_lua break_kernel_lua runtime_core break_console)
# The --movie cutscene (core_app_movie.h) is its own library.
target_link_libraries(core_app_runtime PUBLIC core_app_movie)
add_executable(core_app apps/core_app/main.c apps/core_app/core_app_gpu.c
    apps/core_app/core_app_mesh.c)
target_link_libraries(core_app PRIVATE core_app_runtime core_app_network core_app_prediction_context m)
target_link_libraries(core_app PRIVATE core_app_remote_voice)
if(TARGET break_crash)
    target_link_libraries(core_app PRIVATE core_app_diagnostics)
    target_compile_definitions(core_app PRIVATE CORE_APP_CRASH_CONTEXT=1)
else()
    target_compile_definitions(core_app PRIVATE CORE_APP_CRASH_CONTEXT=0)
endif()
# The ragdoll pulls skeleton.o, which calls the rhi_* buffer API; list engine
# ahead of the backend archives (engine_demo order) so those resolve.
if(CORE_APP_ENABLE_NETWORK AND BREAK_ENABLE_SNOWFLAKE)
    target_link_libraries(core_app PRIVATE runtime_world_session runtime_core)
endif()
target_link_libraries(core_app PRIVATE engine)
engine_link_rhi_backend(core_app)
if(ENGINE_PLATFORM STREQUAL "windows")
    target_link_libraries(core_app PRIVATE shell32)
endif()
add_executable(core_app_asset_bake apps/core_app/core_app_asset_bake.c)
set_property(TARGET core_app_asset_bake PROPERTY C_STANDARD 11)
target_link_libraries(core_app_asset_bake PRIVATE core_app_runtime m)
if(CORE_APP_ENABLE_NETWORK)
    target_compile_definitions(core_app PRIVATE CORE_APP_ENABLE_NETWORK=1)
else()
    target_compile_definitions(core_app PRIVATE CORE_APP_ENABLE_NETWORK=0)
endif()
# The real authenticated transport (TLS + AUTH-v2 over break_net) is compiled
# only when both switches are on. NETWORK=ON alone keeps --network accepted by
# the CLI but unimplemented at runtime; the offline build never links break_net.
if(CORE_APP_ENABLE_NETWORK AND BREAK_ENABLE_SNOWFLAKE)
    if(NOT BREAK_ENABLE_CRYPTO)
        message(FATAL_ERROR
            "CORE_APP_ENABLE_NETWORK with BREAK_ENABLE_SNOWFLAKE requires "
            "BREAK_ENABLE_CRYPTO=ON: the core_app transport only speaks AUTH-v2")
    endif()
    target_sources(core_app PRIVATE apps/core_app/core_app_net_transport.c
        apps/core_app/core_app_combat.c apps/core_app/core_app_identity_shared.c
        apps/core_app/core_app_identity_remote.c
        src/core/clock_offset.c src/platform/keyring_lock.c src/network/break_lag_compensation.c)
    target_link_libraries(core_app PRIVATE break_combat break_net break_online break_ecs_replication
        core_app_character_prediction)
    add_library(core_app_remote_aspect STATIC apps/core_app/core_app_remote_aspect.c)
    set_property(TARGET core_app_remote_aspect PROPERTY C_STANDARD 11)
    target_include_directories(core_app_remote_aspect PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(core_app_remote_aspect PUBLIC break_net break_online)
    add_library(core_app_remote STATIC apps/core_app/core_app_remote.c
        apps/core_app/core_app_remote_input.c)
    set_property(TARGET core_app_remote PROPERTY C_STANDARD 11)
    target_include_directories(core_app_remote PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(core_app_remote PUBLIC
        break_net break_ecs_replication break_projectile_session core_app_network engine
        core_app_input core_app_remote_combat core_app_remote_aspect break_online
        core_app_character_prediction)
    target_link_libraries(core_app PRIVATE core_app_remote)
    target_compile_definitions(core_app PRIVATE CORE_APP_NET_TRANSPORT=1)
    target_compile_definitions(core_app_runtime PRIVATE CORE_APP_NET_TRANSPORT=1)
    set(_core_app_net_transport ON)
else()
    target_compile_definitions(core_app PRIVATE CORE_APP_NET_TRANSPORT=0)
    target_compile_definitions(core_app_runtime PRIVATE CORE_APP_NET_TRANSPORT=0)
    set(_core_app_net_transport OFF)
endif()

# POSIX single-writer identity directory. This is a separate process so its
# external-mTLS sessions never share core_app's process-wide AUTH-v2 domain.
if(UNIX AND TARGET break_net AND BREAK_ENABLE_CRYPTO)
    add_executable(core_app_identity_directory
        apps/core_app/core_app_identity_directory_main.c
        apps/core_app/core_app_identity_directory_server.c
        apps/core_app/core_app_identity_directory_store.c
        src/platform/keyring_lock.c src/platform/platform_fs.c)
    set_property(TARGET core_app_identity_directory PROPERTY C_STANDARD 11)
    target_include_directories(core_app_identity_directory PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(core_app_identity_directory PRIVATE break_net m)
endif()

# Formal optional Stage 4 scene editor core library: the document model
# (one owned ECS World, bounded entity name map, dirty flag), the bounded
# command-based undo/redo stack, BSCN + sidecar scene save/load, the
# bounded editable-component registry (inspector data model + undoable
# field/add/remove-component commands), the Phase 2 viewport CPU core
# (orbit camera, screen->world ray, BVH picking), the Phase 3 asset
# browser model (editor_assets.c — pure CPU directory view model), and the
# Phase 3 Lua console core (editor_lua.c — owns one Stage 3 BreakLuaRuntime
# + ECS batch; hence the PUBLIC break_lua link: consumers of break_editor
# (the editor executable, tests) inherit it, while engine/engine_demo/
# dxx_break never link break_editor and so never see break_lua symbols).
# Top-level like the other formal optional libraries (runtime_core/break_lua
# precedent) — built regardless of ENGINE_BUILD_TESTS, and deliberately NOT
# linked into engine, engine_demo, or dxx_break; the editor shell (Phase 1
# Task 4) opts in explicitly. ecs.c is NOT compiled here: the formal
# break_ecs_replication library already owns it (and log.c) and is linked
# PUBLIC instead. scene_serial.c, bvh.c, and math.c have no formal library
# owner (the engine target and several tests each compile their own inline
# copies — the accepted existing pattern), so break_editor owns exactly one
# copy of each itself; the editor executable's link line keeps break_editor
# first, so the engine archive's copies are never pulled (nm-verified, same
# as scene_serial). The viewport's remaining includes resolve header-only
# (math/math.h vector/quaternion helpers are static inline) or via
# break_ecs_replication (core/log.c). platform_fs.c is NOT compiled here
# either (Phase 3 Task 1 decision): its single production owner is the
# engine target (its platform siblings live there) and the editor
# executable resolves platform_list_dir from libengine.a; editor tests
# compile the TU inline instead (test_editor_assets).
add_library(break_editor STATIC src/editor/editor_doc.c src/editor/editor_audio.c src/audio/audio_edit.c src/audio/audio_wav.c src/editor/editor_cmd.c src/editor/editor_scene.c src/editor/editor_components.c src/editor/editor_viewport.c src/editor/editor_gizmo.c src/scene/scene_serial.c src/physics/bvh.c src/math/math.c src/editor/editor_assets.c src/editor/editor_lua.c src/editor/editor_i18n.c src/editor/editor_i18n_tables.c src/editor/editor_image.c src/editor/editor_scene_textures.c src/editor/editor_flow.c src/editor/editor_plugin_cmds.c src/editor/editor_plugin_host.c src/editor/editor_plugin_manifest.c src/editor/editor_plugin_sections.c src/editor/editor_plugin_panels.c src/editor/editor_scene_deps.c)
set_property(TARGET break_editor PROPERTY C_STANDARD 11)
target_include_directories(break_editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(break_editor PUBLIC break_ecs_replication)
target_link_libraries(break_editor PUBLIC break_lua)
target_link_libraries(break_editor PUBLIC break_flow)
target_link_libraries(break_editor PUBLIC runtime_core)
target_link_libraries(break_editor PRIVATE stb_image)

# Vendored stb single-header implementations are shared by the engine asset
# pipeline, myui's font/image backends, and the dxx application.
add_library(stb_truetype STATIC external/stb_truetype_impl.c)
target_include_directories(stb_truetype PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external)
if(NOT WIN32)
    target_link_libraries(stb_truetype PUBLIC m)
endif()

add_library(stb_image STATIC external/stb_image_impl.c)
target_include_directories(stb_image PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external)

# Pure C11 port of the meshoptimizer v1.3 simplifier + vertex cache optimizer
# (external/meshopt_c/README.md). Built with the engine's normal warning flags;
# linked into engine for the runtime mesh LOD generator (renderer/lod_gen.c).
# Consumers include "meshopt_c/meshopt.h".
add_library(meshopt_c STATIC
    external/meshopt_c/simplifier.c
    external/meshopt_c/vcacheoptimizer.c)
target_include_directories(meshopt_c PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    # Keep the simplifier's floating-point expression order bit-exact with the
    # upstream reference table; AppleClang contracts a*b+c into FMA by default.
    target_compile_options(meshopt_c PRIVATE -ffp-contract=off)
endif()
if(NOT WIN32)
    target_link_libraries(meshopt_c PUBLIC m)
endif()

add_library(stb_image_write STATIC external/stb_image_write_impl.c)
target_include_directories(stb_image_write PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external)

foreach(stb_target stb_truetype stb_image stb_image_write)
    if(MSVC)
        target_compile_options(${stb_target} PRIVATE /w)
    else()
        target_compile_options(${stb_target} PRIVATE -w)
    endif()
endforeach()

target_link_libraries(engine PRIVATE glad lua stb_image meshopt_c)

set(MYUI_CORE_SOURCES
    src/myui/myc/my_mem.c
    src/myui/myc/my_darray.c
    src/myui/myc/my_str.c
    src/myui/myc/my_emitter.c
    src/myui/myc/my_value.c
    src/myui/myc/my_object.c
    src/myui/myc/myconf/my_conf.c
    src/myui/myc/myconf/my_conf_json.c
    src/myui/myc/myconf/my_conf_bson.c
    src/myui/myc/myconf/my_conf_toml.c
    src/myui/myc/myconf/my_conf_yaml.c
    src/myui/myr/my_dirty_rects.c
    src/myui/myr/my_ui_metrics.c
    src/myui/myr/my_lcd_mem.c
    src/myui/myr/my_vgcanvas_quality_transaction.c
    src/myui/myr/my_vgcanvas_soft.c
    src/myui/myr/my_vgcanvas_gles2.c
    src/myui/myr/my_vgcanvas_vulkan.c
    src/myui/myr/my_vggeometry.c
    src/myui/myr/my_gl_real.c
    src/myui/myr/my_gl_desktop.c
    src/myui/myr/my_font.c
    src/myui/myr/my_font_stb.c
    src/myui/myr/my_font_ft.c
    src/myui/myr/my_bezier.c
    src/myui/myr/my_arabic_shape.c
    src/myui/myr/my_text_layout.c
    src/myui/myr/my_grapheme.c
    src/myui/myr/my_word_break.c
    src/myui/myr/my_text_paragraph.c
    src/myui/myr/my_line_break.c
    src/myui/myr/my_syntax.c
    src/myui/mypal/my_timer.c
    src/myui/mypal/my_event.c
    src/myui/mypal/my_pal_media.c
    src/myui/mypal/my_pal_vulkan.c
    src/myui/myui/my_widget.c
    src/myui/myui/my_layout.c
    src/myui/myui/my_event_dispatch.c
    src/myui/myui/my_ui_command.c
    src/myui/myui/my_style.c
    src/myui/myui/my_theme.c
    src/myui/myui/my_animator.c
    src/myui/myui/my_window.c
    src/myui/myui/my_window_vk_lcd.c
    src/myui/myui/my_window_manager.c
    src/myui/myui/my_undo_stack.c
    src/myui/myui/my_undo_manager.c
    src/myui/myui/my_ui_loader.c
    src/myui/myui/my_widget_class.c
    src/myui/myui/my_widget_class_builtin.c
    src/myui/myui/my_image_loader.c
    src/myui/myui/widgets/my_button.c
    src/myui/myui/widgets/my_label.c
    src/myui/myui/widgets/my_edit.c
    src/myui/myui/widgets/my_checkbox.c
    src/myui/myui/widgets/my_slider.c
  src/myui/myui/widgets/my_progress_bar.c
  src/myui/myui/widgets/my_chart.c
  src/myui/myui/widgets/my_chart_group.c
  src/myui/myui/widgets/my_list_view.c
    src/myui/myui/widgets/my_image.c
    src/myui/myui/widgets/my_text_area.c
    src/myui/myui/widgets/my_scroll_bar.c
    src/myui/myui/widgets/my_dialog.c
    src/myui/myui/widgets/my_menu.c
    src/myui/myui/widgets/my_rich_label.c
    src/myui/myui/widgets/my_scroll_view.c
    src/myui/myui/widgets/my_node.c
    src/myui/myui/widgets/my_node_view.c
    src/myui/myui/my_css.c
    src/myui/myui/echarts/my_echart_event.c
     src/myui/myui/echarts/my_echart_option.c
     src/myui/myui/echarts/my_echart_option_json.c
    src/myui/myui/echarts/my_echart_adapter.c
    src/myui/myui/echarts/my_echart.c
    src/myui/myui/echarts/my_echart_animation.c
    src/myui/mymvvm/my_view_model.c
    src/myui/mymvvm/my_view_model_array.c
    src/myui/mymvvm/my_value_converter.c
    src/myui/mymvvm/my_value_validator.c
    src/myui/mymvvm/my_binding_rule.c
    src/myui/mymvvm/my_binding_context.c
    src/myui/mymvvm/my_data_binding.c
    src/myui/mymvvm/my_command_binding.c
    src/myui/mymvvm/my_items_binding.c
    src/myui/mymvvm/my_condition_binding.c
    src/myui/mymvvm/my_navigator.c
    src/myui/mymvvm_myui/my_widget_target.c
    src/myui/mymvvm_myui/my_mvvm.c
)

if(MYUI_BIDI)
    list(APPEND MYUI_CORE_SOURCES external/SheenBidi/Source/SheenBidi.c)
endif()

# Native PAL integration: compile the dispatcher and selected port into
# myui_core so in-tree consumers use my_pal_create() with a live desktop port.
if(MYUI_PAL STREQUAL "win32" AND WIN32)
    list(APPEND MYUI_CORE_SOURCES src/myui/mypal/my_pal.c
        src/myui/mypal/dummy/my_pal_dummy.c
        src/myui/mypal/win32/my_pal_win32.c)
elseif(MYUI_PAL STREQUAL "cocoa" AND APPLE)
    enable_language(OBJC)
    list(APPEND MYUI_CORE_SOURCES src/myui/mypal/my_pal.c
        src/myui/mypal/dummy/my_pal_dummy.c
        src/myui/mypal/cocoa/my_pal_cocoa.m)
elseif(MYUI_PAL STREQUAL "wayland")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(ENGINE_PAL_WL REQUIRED wayland-client wayland-egl egl)
    find_program(ENGINE_WAYLAND_SCANNER wayland-scanner REQUIRED)
    find_file(ENGINE_WAYLAND_XDG_SHELL_XML xdg-shell.xml
        PATHS
            "${CMAKE_SYSROOT}/usr/share/wayland-protocols/stable/xdg-shell"
            /usr/share/wayland-protocols/stable/xdg-shell
            /usr/local/share/wayland-protocols/stable/xdg-shell
        NO_DEFAULT_PATH)
    if(NOT ENGINE_WAYLAND_XDG_SHELL_XML)
        message(FATAL_ERROR
            "Could not find xdg-shell.xml; set CMAKE_SYSROOT or install wayland-protocols")
    endif()
    execute_process(
        COMMAND ${ENGINE_WAYLAND_SCANNER} client-header
                ${ENGINE_WAYLAND_XDG_SHELL_XML}
                ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h
        RESULT_VARIABLE ENGINE_WAYLAND_HEADER_RESULT)
    if(NOT ENGINE_WAYLAND_HEADER_RESULT EQUAL 0)
        message(FATAL_ERROR "wayland-scanner client-header failed")
    endif()
    execute_process(
        COMMAND ${ENGINE_WAYLAND_SCANNER} public-code
                ${ENGINE_WAYLAND_XDG_SHELL_XML}
                ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
        RESULT_VARIABLE ENGINE_WAYLAND_CODE_RESULT)
    if(NOT ENGINE_WAYLAND_CODE_RESULT EQUAL 0)
        message(FATAL_ERROR "wayland-scanner public-code failed")
    endif()
    list(APPEND MYUI_CORE_SOURCES src/myui/mypal/my_pal.c
        src/myui/mypal/dummy/my_pal_dummy.c
        src/myui/mypal/wayland/my_pal_wayland.c
        ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c)
endif()

if(MYUI_PAL STREQUAL "screen")
    if(NOT ENGINE_QNX_SCREEN OR NOT ENGINE_QNX_SCREEN_INCLUDE_DIR OR
       NOT ENGINE_QNX_SCREEN_LIBRARY)
        message(FATAL_ERROR "MYUI_PAL=screen requires QNX Screen headers and library")
    endif()
    list(APPEND MYUI_CORE_SOURCES src/myui/mypal/my_pal.c
        src/myui/mypal/dummy/my_pal_dummy.c
        src/myui/mypal/screen/my_pal_screen.c
        src/myui/mypal/screen/my_pal_screen_cursor.c src/platform/time.c)
endif()

add_library(myui_core STATIC ${MYUI_CORE_SOURCES})
if(MYUI_PAL STREQUAL "screen")
    target_compile_definitions(myui_core PUBLIC MYUI_PAL_SCREEN=1)
    target_include_directories(myui_core PUBLIC ${ENGINE_QNX_SCREEN_INCLUDE_DIR})
    target_link_libraries(myui_core PUBLIC ${ENGINE_QNX_SCREEN_LIBRARY})
endif()
if(MYUI_PAL STREQUAL "win32" AND WIN32)
    target_compile_definitions(myui_core PUBLIC MYUI_PAL_WIN32=1)
    target_link_libraries(myui_core PUBLIC gdi32 user32 opengl32)
elseif(MYUI_PAL STREQUAL "cocoa" AND APPLE)
    target_compile_definitions(myui_core PUBLIC MYUI_PAL_COCOA=1)
    target_link_libraries(myui_core PUBLIC "-framework Cocoa"
        "-framework OpenGL")
elseif(MYUI_PAL STREQUAL "wayland")
    target_compile_definitions(myui_core PUBLIC MYUI_PAL_WAYLAND=1)
    target_include_directories(myui_core PUBLIC ${CMAKE_CURRENT_BINARY_DIR}
        ${ENGINE_PAL_WL_INCLUDE_DIRS})
    target_link_libraries(myui_core PUBLIC ${ENGINE_PAL_WL_LIBRARIES})
endif()
target_include_directories(myui_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    ${CMAKE_CURRENT_SOURCE_DIR}/external
)
if(MYUI_BIDI)
    target_include_directories(myui_core PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/external/SheenBidi/Headers
        ${CMAKE_CURRENT_SOURCE_DIR}/external/SheenBidi/Source
    )
    target_compile_definitions(myui_core PUBLIC MYUI_BIDI=1)
    if(MSVC)
        set_source_files_properties(external/SheenBidi/Source/SheenBidi.c PROPERTIES
            COMPILE_DEFINITIONS SB_CONFIG_UNITY
            COMPILE_OPTIONS "/wd4100;/wd4189")
    else()
        set_source_files_properties(external/SheenBidi/Source/SheenBidi.c PROPERTIES
            COMPILE_DEFINITIONS SB_CONFIG_UNITY
            COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-Wno-unused-function;-Wno-unused-parameter;-Wno-implicit-fallthrough;-Wno-unused-value")
    endif()
endif()

if(MYUI_FONT_STB)
    target_compile_definitions(myui_core PUBLIC MYUI_FONT_STB=1)
endif()
if(MYUI_FONT_FREETYPE)
    find_package(Freetype QUIET)
    if(Freetype_FOUND)
        set(MYUI_FREETYPE_FOUND ON)
        target_compile_definitions(myui_core PUBLIC MYUI_FONT_FREETYPE=1)
        target_link_libraries(myui_core PUBLIC Freetype::Freetype)
    else()
        message(STATUS "myui: FreeType not found; CJK TTC fonts fall back to stb/bitmap")
    endif()
endif()
if(MYUI_HARFBUZZ AND MYUI_FREETYPE_FOUND)
    # Prefer native CMake package targets so Windows/macOS builds do not
    # require pkg-config; retain pkg-config as a portable fallback.
    find_package(harfbuzz CONFIG QUIET)
    if(harfbuzz_FOUND AND TARGET harfbuzz::harfbuzz)
        target_compile_definitions(myui_core PUBLIC MYUI_FONT_HARFBUZZ=1)
        target_link_libraries(myui_core PUBLIC harfbuzz::harfbuzz)
    else()
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(HARFBUZZ QUIET IMPORTED_TARGET harfbuzz)
        endif()
        if(HARFBUZZ_FOUND AND TARGET PkgConfig::HARFBUZZ)
            target_compile_definitions(myui_core PUBLIC MYUI_FONT_HARFBUZZ=1)
            target_link_libraries(myui_core PUBLIC PkgConfig::HARFBUZZ)
        else()
            message(STATUS "myui: HarfBuzz not found; OpenType shaping disabled")
        endif()
    endif()
endif()
if(MYUI_IMAGE_STB)
    target_compile_definitions(myui_core PUBLIC MYUI_IMAGE_STB=1)
endif()
if(MYUI_UI_YAML)
    target_compile_definitions(myui_core PUBLIC MYUI_UI_YAML=1)
endif()

# Keep the in-tree aggregate aligned with the reusable myui project. Backend
# discovery remains conditional so disabled backends add no headers or link
# dependencies to consumers.
if(MYUI_GLES2 AND ENGINE_PLATFORM STREQUAL "linux")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(MYUI_GLESV2 QUIET IMPORTED_TARGET glesv2)
    endif()
    if(MYUI_GLESV2_FOUND AND TARGET PkgConfig::MYUI_GLESV2)
        target_compile_definitions(myui_core PUBLIC MYUI_HAS_GLES2=1)
        target_link_libraries(myui_core PUBLIC PkgConfig::MYUI_GLESV2)
    endif()
elseif(MYUI_GLES2 AND WIN32)
    # Stock Windows toolchains ship no GLES2 SDK (only GL 1.1 headers and
    # opengl32). Define the backend only when both the header and an import
    # library are actually discoverable — the same honest-discovery policy
    # as the standalone myr build; otherwise my_gl_real.c stays a stub.
    find_path(MYUI_GLES2_INCLUDE_DIR NAMES GLES2/gl2.h)
    find_library(MYUI_GLES2_LIBRARY NAMES GLESv2 opengles32)
    if(MYUI_GLES2_INCLUDE_DIR AND MYUI_GLES2_LIBRARY)
        target_compile_definitions(myui_core PUBLIC MYUI_HAS_GLES2=1)
        target_include_directories(myui_core PUBLIC ${MYUI_GLES2_INCLUDE_DIR})
        target_link_libraries(myui_core PUBLIC ${MYUI_GLES2_LIBRARY})
        message(STATUS "myui: GLES2 backend enabled (native SDK discovery)")
    else()
        message(STATUS "myui: GLES2 backend stubbed (GLES2/gl2.h not found)")
    endif()
endif()

if(MYUI_GL_DESKTOP AND ENGINE_PLATFORM STREQUAL "linux")
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(MYUI_OPENGL QUIET IMPORTED_TARGET gl)
    endif()
    if(MYUI_OPENGL_FOUND AND TARGET PkgConfig::MYUI_OPENGL)
        target_compile_definitions(myui_core PUBLIC MYUI_HAS_GL_DESKTOP=1)
        target_link_libraries(myui_core PUBLIC PkgConfig::MYUI_OPENGL)
    endif()
elseif(MYUI_GL_DESKTOP AND WIN32)
    target_compile_definitions(myui_core PUBLIC MYUI_HAS_GL_DESKTOP=1)
    target_link_libraries(myui_core PUBLIC opengl32)
endif()

set(MYUI_VULKAN_ENABLED ${MYUI_VULKAN})
if(ENGINE_VULKAN OR (ENGINE_PLATFORM STREQUAL "macos" AND
   NOT ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal"))
    set(MYUI_VULKAN_ENABLED ON)
endif()
if(MYUI_VULKAN_ENABLED)
    if(NOT TARGET Vulkan::Vulkan)
        find_package(Vulkan REQUIRED)
    endif()
    target_compile_definitions(myui_core PUBLIC MYUI_HAS_VULKAN=1)
    target_link_libraries(myui_core PUBLIC Vulkan::Vulkan)
endif()

target_link_libraries(myui_core PUBLIC
    m
    Threads::Threads
    stb_truetype
    stb_image
    stb_image_write
)

# BreakUI adapter: myui PAL + RHI vgcanvas + application-facing bridge.
add_library(break_myui STATIC
    src/myui/mypal/break/my_pal_break.c
    src/myui/myr/my_vgcanvas_break_rhi.c
    src/ui/myui_break_input.c
    src/ui/myui_break_damage.c
    src/ui/myui_break.c
    src/ui/debug_ui.c
    src/ui/imgui_stubs.c
)
target_include_directories(break_myui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    ${CMAKE_CURRENT_SOURCE_DIR}/external
)
target_link_libraries(break_myui PUBLIC myui_core engine m)

# duanxianxia myui application core. The break-aware executable is added in
# apps/duanxianxia after the bridge is initialized.
add_library(dxx_core STATIC
    apps/duanxianxia/dxx_data.c
    apps/duanxianxia/dxx_theme.c
    apps/duanxianxia/dxx_app.c
    apps/duanxianxia/views/nav_item.c
    apps/duanxianxia/views/topbar.c
    apps/duanxianxia/views/index_strip.c
    apps/duanxianxia/views/footer.c
    apps/duanxianxia/views/stock_item.c
    apps/duanxianxia/views/ztpool.c
    apps/duanxianxia/views/live_panels.c
    apps/duanxianxia/views/placeholder.c
    apps/duanxianxia/views/auth.c
    apps/duanxianxia/views/qx_chart.c
    apps/duanxianxia/views/qx_stats.c
)
target_include_directories(dxx_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/duanxianxia
)
target_link_libraries(dxx_core PUBLIC myui_core stb_image_write m)

# Break-aware duanxianxia demo executable.
add_executable(dxx_break apps/duanxianxia/dxx_break_main.c)
target_include_directories(dxx_break PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/duanxianxia
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    ${CMAKE_CURRENT_SOURCE_DIR}/external
)
target_link_libraries(dxx_break PRIVATE dxx_core break_myui engine m)
engine_link_rhi_backend(dxx_break)

# Stage 4 scene editor Phase 1 shell executable (Task 4). Top-level like the
# break_editor library: built regardless of ENGINE_BUILD_TESTS and kept thin —
# all panel logic lives in editor_panels.c so the headless dummy-PAL test
# exercises it. src/myui/mypal/dummy/my_pal_dummy.c is compiled in because
# editor_panels.c hosts break_editor_shell_create_for_test(); when MYUI_PAL
# is a desktop port myui_core also carries the dummy PAL, and the archive
# copy is then simply never pulled (the executable's own object defines the
# symbols first) — no duplicate definitions.
#
# Phase 3 Task 3: + the three panel TUs (assets browser / Lua console /
# profiler view; the panel structs are opaque to the shell — see
# apps/editor/editor_shell_internal.h). The Lua console panel references
# break_editor_lua_*, so editor_lua.o and the break_lua archive are now
# pulled into the binary — break_lua is listed EXPLICITLY (it also arrives
# via break_editor's PUBLIC link, Task 2); the contract ctest pins this
# line. engine/engine_demo/dxx_break still link neither break_editor nor
# break_lua (consumer no-link scan unchanged).
#
# Link-order note (carried review item): libbreak_editor.a and libengine.a
# BOTH contain scene_serial.o (break_editor owns a copy since Task 2;
# engine compiles src/scene/scene_serial.c inline). Static archives only pull
# objects to resolve still-undefined symbols, and break_editor is listed
# FIRST, so editor_panels.o -> editor_scene.o -> scene_serial.o all resolve
# from break_editor; engine's copy is never pulled for the same symbols.
# Verified at link time and via `nm` (exactly one scene_save_binary
# definition in the binary).
#
# Phase 4 Task 1: + editor_remote.c (the remote session host: STEP-mode
# reactor + session manager + editor wire protocol handlers, all driven from
# break_editor_shell_tick on the shell thread). The editor target is built
# regardless of BREAK_ENABLE_SNOWFLAKE (as on master): with SNOWFLAKE=ON it
# links break_net (whose PUBLIC BREAK_ENABLE_SNOWFLAKE=1 selects the real
# remote host; break_crypto arrives transitively when BREAK_ENABLE_CRYPTO=ON);
# with SNOWFLAKE=OFF editor_remote.c compiles its stub surface, so --remote
# fails closed with a clear message. engine/engine_demo/dxx_break still link
# neither break_editor/break_lua nor break_net (consumer no-link scan pins the
# editor-only exception).
# Phase 4 Task 3: + editor_panel_network.c (network diagnostics panel: pure
# view over editor_remote.h's read-only accessors, no new link).
add_executable(editor apps/editor/editor_main.c apps/editor/editor_panels.c apps/editor/editor_audio_sink.c
    apps/editor/editor_viewport3d.c apps/editor/editor_shader_source.c apps/editor/editor_shader_reload.c apps/editor/editor_image_preview.c apps/editor/editor_scene_textures.c apps/editor/editor_theme.c apps/editor/editor_settings.c
    apps/editor/editor_panel_assets.c apps/editor/editor_panel_lua.c apps/editor/editor_panel_console.c
    apps/editor/editor_panel_flow.c apps/editor/editor_panel_profiler.c apps/editor/editor_panel_audio.c apps/editor/editor_audio_preview.c
    apps/editor/editor_remote.c apps/editor/editor_panel_network.c
        apps/editor/editor_panel_render.c apps/editor/editor_hot_reload.c
    apps/editor/editor_fonts.c
    src/runtime/runtime_mainloop_platform.c
    src/myui/mypal/dummy/my_pal_dummy.c)
set_property(TARGET editor PROPERTY C_STANDARD 11)
# Editor UI fonts (editor_fonts.c): fontconfig is optional; without it the
# built-in per-platform path table is used.
if(ENGINE_PLATFORM STREQUAL "linux")
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(BREAK_EDITOR_FONTCONFIG QUIET IMPORTED_TARGET fontconfig)
    endif()
endif()
if(BREAK_EDITOR_FONTCONFIG_FOUND)
    target_compile_definitions(editor PRIVATE BREAK_EDITOR_FONTCONFIG=1)
    target_link_libraries(editor PRIVATE PkgConfig::BREAK_EDITOR_FONTCONFIG)
endif()
target_include_directories(editor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    ${CMAKE_CURRENT_SOURCE_DIR}/external
)
target_link_libraries(editor PRIVATE break_editor break_lua break_myui engine m break_console)
if(BREAK_ENABLE_SNOWFLAKE)
    target_link_libraries(editor PRIVATE break_net)
else()
    # --remote-keyring-file is parsed by break_keyring (part of break_net
    # when it exists); without it the pure-C keyring TU is compiled inline.
    target_sources(editor PRIVATE src/network/break_keyring.c)
endif()
# Editor hot reload: the scene host and viewport each own a Runtime Core
# coordinator (editor_hot_reload.c/editor_shader_reload.c). runtime_core
# resolves vfs_*/profiler_*/time_* from engine, so engine is repeated after it
# for static-archive ordering.
target_link_libraries(editor PRIVATE runtime_core engine)
# Scripted input replay for live validation (docs/superpowers/specs/
# 2026-10-28-editor-input-script-design.md). OFF by default: the shipped
# editor carries no replay code (test_release_config_contract).
option(BREAK_EDITOR_INPUT_SCRIPT "editor --input-script replay (validation builds)" OFF)
if(BREAK_EDITOR_INPUT_SCRIPT)
    target_sources(editor PRIVATE apps/editor/editor_input_script.c
        apps/editor/editor_input_driver.c)
    target_compile_definitions(editor PRIVATE BREAK_EDITOR_INPUT_SCRIPT=1)
endif()
# Startup plugin loading (editor --plugin-manifest; docs/superpowers/plans/
# 2026-11-16-editor-plugin-loader.md). OFF by default: the shipped editor does
# not link break_system and only validates the manifest
# (test_break_system_target_contract).
option(BREAK_EDITOR_PLUGINS "editor loads --plugin-manifest plugins through break_system" OFF)
if(BREAK_EDITOR_PLUGINS)
    if(NOT TARGET break_system)
        message(FATAL_ERROR "BREAK_EDITOR_PLUGINS needs break_system (BREAK_ENABLE_CRYPTO=ON)")
    endif()
    add_library(break_editor_plugin_loader STATIC src/editor/editor_plugin_loader.c)
    set_property(TARGET break_editor_plugin_loader PROPERTY C_STANDARD 11)
    target_link_libraries(break_editor_plugin_loader PUBLIC break_editor break_system)
    target_link_libraries(editor PRIVATE break_editor_plugin_loader)
    target_compile_definitions(editor PRIVATE BREAK_EDITOR_PLUGINS=1)
endif()
engine_link_rhi_backend(editor)

if(ENGINE_ENABLE_IPO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ENGINE_IPO_SUPPORTED OUTPUT ENGINE_IPO_ERROR)
    if(ENGINE_IPO_SUPPORTED)
        set_property(TARGET engine PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    else()
        message(STATUS "IPO/LTO disabled: ${ENGINE_IPO_ERROR}")
    endif()
endif()

target_include_directories(engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/external
)

if(ENGINE_PLATFORM STREQUAL "linux")
    target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
    if(ENGINE_NET_IOURING)
        target_compile_definitions(engine PRIVATE ENGINE_NET_IOURING=1)
    endif()

    if(ENGINE_ENABLE_WAYLAND)
        # Generate xdg-shell protocol bindings
        execute_process(
            COMMAND pkg-config --variable=pkgdatadir wayland-protocols
            OUTPUT_VARIABLE WAYLAND_PROTOCOLS_DIR
            RESULT_VARIABLE WAYLAND_PROTOCOLS_PKG_CONFIG_RESULT
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        # R433: fail configure with a clear message instead of generating
        # bindings from an empty WAYLAND_PROTOCOLS_DIR.
        if(NOT WAYLAND_PROTOCOLS_PKG_CONFIG_RESULT EQUAL 0 OR NOT WAYLAND_PROTOCOLS_DIR)
            message(FATAL_ERROR
                "wayland-protocols not found via pkg-config (required for ENGINE_ENABLE_WAYLAND)")
        endif()
        set(XDG_SHELL_XML "${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml")
        set(REL_PTR_XML "${WAYLAND_PROTOCOLS_DIR}/unstable/relative-pointer/relative-pointer-unstable-v1.xml")
        set(PTR_CONSTRAINTS_XML "${WAYLAND_PROTOCOLS_DIR}/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml")
        set(TEXT_INPUT_V3_XML "${WAYLAND_PROTOCOLS_DIR}/unstable/text-input/text-input-unstable-v3.xml")
        set(CURSOR_SHAPE_V1_XML "${WAYLAND_PROTOCOLS_DIR}/staging/cursor-shape/cursor-shape-v1.xml")
        set(TABLET_V2_XML "${WAYLAND_PROTOCOLS_DIR}/unstable/tablet/tablet-unstable-v2.xml")
        # R443: xdg-output for logical position / human-readable output names.
        set(XDG_OUTPUT_XML "${WAYLAND_PROTOCOLS_DIR}/unstable/xdg-output/xdg-output-unstable-v1.xml")
        set(FRACTIONAL_SCALE_V1_XML "${WAYLAND_PROTOCOLS_DIR}/staging/fractional-scale/fractional-scale-v1.xml")
        set(VIEWPORTER_XML "${WAYLAND_PROTOCOLS_DIR}/stable/viewporter/viewporter.xml")

        add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h
                   ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
            COMMAND ${WAYLAND_SCANNER} client-header ${XDG_SHELL_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h
            COMMAND ${WAYLAND_SCANNER} private-code ${XDG_SHELL_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
            DEPENDS ${XDG_SHELL_XML}
            COMMENT "Generating xdg-shell Wayland protocol bindings"
        )

        add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-client-protocol.h
                   ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-protocol.c
            COMMAND ${WAYLAND_SCANNER} client-header ${REL_PTR_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-client-protocol.h
            COMMAND ${WAYLAND_SCANNER} private-code ${REL_PTR_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-protocol.c
            DEPENDS ${REL_PTR_XML}
            COMMENT "Generating relative-pointer-unstable-v1 Wayland protocol bindings"
        )

        add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/pointer-constraints-unstable-v1-client-protocol.h
                   ${CMAKE_CURRENT_BINARY_DIR}/pointer-constraints-unstable-v1-protocol.c
            COMMAND ${WAYLAND_SCANNER} client-header ${PTR_CONSTRAINTS_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/pointer-constraints-unstable-v1-client-protocol.h
            COMMAND ${WAYLAND_SCANNER} private-code ${PTR_CONSTRAINTS_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/pointer-constraints-unstable-v1-protocol.c
            DEPENDS ${PTR_CONSTRAINTS_XML}
            COMMENT "Generating pointer-constraints-unstable-v1 Wayland protocol bindings"
        )

        add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/text-input-unstable-v3-client-protocol.h
                   ${CMAKE_CURRENT_BINARY_DIR}/text-input-unstable-v3-protocol.c
            COMMAND ${WAYLAND_SCANNER} client-header ${TEXT_INPUT_V3_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/text-input-unstable-v3-client-protocol.h
            COMMAND ${WAYLAND_SCANNER} private-code ${TEXT_INPUT_V3_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/text-input-unstable-v3-protocol.c
            DEPENDS ${TEXT_INPUT_V3_XML}
            COMMENT "Generating text-input-unstable-v3 Wayland protocol bindings"
        )

        if(EXISTS ${CURSOR_SHAPE_V1_XML} AND EXISTS ${TABLET_V2_XML})
            add_custom_command(
                OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-v1-client-protocol.h
                       ${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-v1-protocol.c
                COMMAND ${WAYLAND_SCANNER} client-header ${CURSOR_SHAPE_V1_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-v1-client-protocol.h
                COMMAND ${WAYLAND_SCANNER} private-code ${CURSOR_SHAPE_V1_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-v1-protocol.c
                DEPENDS ${CURSOR_SHAPE_V1_XML}
                COMMENT "Generating cursor-shape-v1 Wayland protocol bindings"
            )
            target_compile_definitions(engine PRIVATE ENGINE_WAYLAND_CURSOR_SHAPE=1)
            set(WAYLAND_CURSOR_SHAPE_PROTOCOL_SOURCE
                ${CMAKE_CURRENT_BINARY_DIR}/cursor-shape-v1-protocol.c)
            add_custom_command(
                OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/tablet-unstable-v2-protocol.c
                COMMAND ${WAYLAND_SCANNER} private-code ${TABLET_V2_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/tablet-unstable-v2-protocol.c
                DEPENDS ${TABLET_V2_XML}
                COMMENT "Generating tablet-unstable-v2 Wayland protocol bindings"
            )
            set(WAYLAND_TABLET_PROTOCOL_SOURCE
                ${CMAKE_CURRENT_BINARY_DIR}/tablet-unstable-v2-protocol.c)
        else()
            message(STATUS "cursor-shape-v1 unavailable; using standard Wayland cursor buffers")
        endif()

        # R443: xdg-output-unstable-v1 bindings (multi-output enumeration).
        add_custom_command(
            OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-client-protocol.h
                   ${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-protocol.c
            COMMAND ${WAYLAND_SCANNER} client-header ${XDG_OUTPUT_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-client-protocol.h
            COMMAND ${WAYLAND_SCANNER} private-code ${XDG_OUTPUT_XML}
                    ${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-protocol.c
            DEPENDS ${XDG_OUTPUT_XML}
            COMMENT "Generating xdg-output-unstable-v1 Wayland protocol bindings"
        )

        if(EXISTS ${FRACTIONAL_SCALE_V1_XML} AND EXISTS ${VIEWPORTER_XML})
            add_custom_command(
                OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/fractional-scale-v1-client-protocol.h
                       ${CMAKE_CURRENT_BINARY_DIR}/fractional-scale-v1-protocol.c
                COMMAND ${WAYLAND_SCANNER} client-header ${FRACTIONAL_SCALE_V1_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/fractional-scale-v1-client-protocol.h
                COMMAND ${WAYLAND_SCANNER} private-code ${FRACTIONAL_SCALE_V1_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/fractional-scale-v1-protocol.c
                DEPENDS ${FRACTIONAL_SCALE_V1_XML}
                COMMENT "Generating fractional-scale-v1 Wayland protocol bindings"
            )
            add_custom_command(
                OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/viewporter-client-protocol.h
                       ${CMAKE_CURRENT_BINARY_DIR}/viewporter-protocol.c
                COMMAND ${WAYLAND_SCANNER} client-header ${VIEWPORTER_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/viewporter-client-protocol.h
                COMMAND ${WAYLAND_SCANNER} private-code ${VIEWPORTER_XML}
                        ${CMAKE_CURRENT_BINARY_DIR}/viewporter-protocol.c
                DEPENDS ${VIEWPORTER_XML}
                COMMENT "Generating viewporter Wayland protocol bindings"
            )
            target_compile_definitions(engine PRIVATE ENGINE_WAYLAND_FRACTIONAL_SCALE=1)
            set(WAYLAND_FRACTIONAL_SCALE_PROTOCOL_SOURCES
                ${CMAKE_CURRENT_BINARY_DIR}/fractional-scale-v1-protocol.c
                ${CMAKE_CURRENT_BINARY_DIR}/viewporter-protocol.c)
        else()
            message(STATUS "fractional-scale-v1 unavailable; using integer Wayland buffer scales")
        endif()

        target_sources(engine PRIVATE
            src/platform/window_wayland.c
            src/platform/wayland_touch.c
            src/platform/pad_linux.c
            ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c
            ${CMAKE_CURRENT_BINARY_DIR}/relative-pointer-unstable-v1-protocol.c
            ${CMAKE_CURRENT_BINARY_DIR}/pointer-constraints-unstable-v1-protocol.c
            ${CMAKE_CURRENT_BINARY_DIR}/text-input-unstable-v3-protocol.c
            ${WAYLAND_CURSOR_SHAPE_PROTOCOL_SOURCE}
            ${WAYLAND_TABLET_PROTOCOL_SOURCE}
            ${CMAKE_CURRENT_BINARY_DIR}/xdg-output-unstable-v1-protocol.c
            ${WAYLAND_FRACTIONAL_SCALE_PROTOCOL_SOURCES}
        )
        target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_WAYLAND=1)
        target_include_directories(engine PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR}
            ${WAYLAND_INCLUDE_DIRS}
            ${XKB_INCLUDE_DIRS}
        )
    endif()

    if(ENGINE_VULKAN)
        find_package(Vulkan REQUIRED)
        target_compile_definitions(engine PUBLIC ENGINE_VULKAN=1)
    endif()
    target_link_libraries(engine PRIVATE ${WAYLAND_LIBRARIES} ${XKB_LIBRARIES} dl pthread)

elseif(ENGINE_PLATFORM STREQUAL "windows")
    target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_WINDOWS=1 _WIN32_WINNT=0x0601)
    target_sources(engine PRIVATE
        src/platform/window_win32.c
        src/platform/win32_touch.c
        src/platform/pad_win.c
    )

    if(ENGINE_VULKAN)
        find_package(Vulkan REQUIRED)
        target_compile_definitions(engine PUBLIC ENGINE_VULKAN=1)
    endif()
    target_link_libraries(engine PRIVATE gdi32)

    target_link_libraries(engine PRIVATE user32 kernel32 shell32 imm32 advapi32)
    # XInput (pad) is loaded dynamically at runtime — no import lib needed.
    # Winsock2 for network module; mswsock for the IOCP net_loop backend
    target_link_libraries(engine PRIVATE ws2_32 mswsock)

elseif(ENGINE_PLATFORM STREQUAL "macos")
    # The window is a Cocoa NSWindow whose content layer is a CAMetalLayer
    # (Objective-C source), regardless of the selected RHI backend.
    enable_language(OBJC)
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal")
        # Native Metal backend: no MoltenVK — neither the Vulkan SDK nor
        # shaderc is required, and ENGINE_VULKAN stays off.
        target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_MACOS=1)
    else()
        # macOS reuses the Vulkan backend via MoltenVK.
        find_package(Vulkan REQUIRED)
        target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_MACOS=1 ENGINE_VULKAN=1)
    endif()
    target_sources(engine PRIVATE src/platform/window_cocoa.m)

    # Cocoa/QuartzCore headers cannot satisfy the engine's -Werror -pedantic.
    # Manual reference counting (no ARC) so Obj-C handles can live in the C
    # Platform struct without __strong qualifiers.
    set_source_files_properties(src/platform/window_cocoa.m PROPERTIES
        COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-fno-objc-arc")

    # CoreServices/CoreFoundation and libdispatch headers are system-provided
    # and can trip the engine's -Werror -pedantic policy on newer SDKs.
    set_source_files_properties(src/platform/filewatch.c PROPERTIES
        COMPILE_OPTIONS "-Wno-error;-Wno-pedantic")

    target_link_libraries(engine PRIVATE
        "-framework Cocoa"
        "-framework QuartzCore"
        "-framework Metal"
        "-framework IOKit"
        "-framework CoreServices"
        "-framework CoreFoundation"
    )
elseif(ENGINE_PLATFORM STREQUAL "qnx")
    # QNX: window layer is Screen when the SDP provides screen.h/libscreen
    # (ENGINE_QNX_SCREEN, probed at the RHI gate above; window_screen.c
    # creates its own native window); otherwise window_mobile.c keeps
    # platform_create fail-closed. The default RHI is headless; explicit
    # vulkan (gated above on the Screen layer) adds the Screen Vulkan WSI.
    if(_engine_qnx_screen_found)
        message(STATUS "QNX Screen window layer: ${ENGINE_QNX_SCREEN_LIBRARY}")
        target_compile_definitions(engine PUBLIC
            ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1 _POSIX_C_SOURCE=200112L)
        target_sources(engine PRIVATE src/platform/window_screen.c)
        target_include_directories(engine PRIVATE ${ENGINE_QNX_SCREEN_INCLUDE_DIR})
        target_link_libraries(engine PRIVATE ${ENGINE_QNX_SCREEN_LIBRARY})
        if(ENGINE_VULKAN)
            find_package(Vulkan REQUIRED)
            target_compile_definitions(engine PUBLIC ENGINE_VULKAN=1)
        endif()
    else()
        message(STATUS
            "QNX Screen window layer unavailable; headless fail-closed platform")
        target_compile_definitions(engine PUBLIC
            ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L)
        target_sources(engine PRIVATE src/platform/window_mobile.c)
    endif()
    if(ENGINE_HAVE_LIBSOCKET)
        target_link_libraries(engine PRIVATE socket)
    endif()

elseif(ENGINE_PLATFORM STREQUAL "ios" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
    target_sources(engine PRIVATE src/platform/window_mobile.c)
    if(ENGINE_PLATFORM STREQUAL "ios")
        target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_IOS=1)
        # miniaudio's iOS path (MA_APPLE_MOBILE) includes AVFoundation,
        # which is Objective-C-only; compile audio.c as ObjC on iOS.
        enable_language(OBJC)
        set_source_files_properties(src/audio/audio.c PROPERTIES
            LANGUAGE OBJC
            COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-fno-objc-arc")
        target_link_libraries(engine PRIVATE
            "-framework AVFoundation" "-framework AudioToolbox"
            "-framework CoreAudio" "-framework CoreFoundation")
    elseif(ENGINE_PLATFORM STREQUAL "android")
        target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_ANDROID=1)
        if(ENGINE_ANDROID_NATIVE_WINDOW)
            target_compile_definitions(engine PUBLIC ENGINE_ANDROID_NATIVE_WINDOW=1)
            target_include_directories(engine PRIVATE ${ANDROID_NATIVE_WINDOW_INCLUDE_DIR})
        endif()
    else()
        target_compile_definitions(engine PUBLIC ENGINE_PLATFORM_HARMONYOS=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "harmonyos")
        message(FATAL_ERROR
            "ENGINE_VULKAN on ${ENGINE_PLATFORM} requires a supplied native surface implementation; none is present")
    elseif(NOT ENGINE_VULKAN AND NOT (APPLE AND ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal"))
        message(FATAL_ERROR
            "Graphics support on ${ENGINE_PLATFORM} requires ENGINE_VULKAN=ON and a native surface host (native Metal is also accepted)")
    elseif(ENGINE_VULKAN)
        find_package(Vulkan REQUIRED)
        find_library(SHADERC_LIB NAMES shaderc_shared shaderc REQUIRED)
        target_compile_definitions(engine PUBLIC ENGINE_VULKAN=1)
        target_link_libraries(engine PRIVATE dl)
        if(ENGINE_PLATFORM STREQUAL "android")
            target_link_libraries(engine PRIVATE android)
        endif()
    endif()
endif()

# Backend-side platform libraries (moved off engine, which no longer
# compiles any backend source).
if(ENGINE_PLATFORM STREQUAL "linux")
    target_link_libraries(engine_rhi_opengl PRIVATE
        ${WAYLAND_LIBRARIES} ${XKB_LIBRARIES} dl pthread)
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "opengl" OR ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        target_link_libraries(engine_rhi_opengl PRIVATE OpenGL::OpenGL OpenGL::EGL)
    endif()
    if(TARGET engine_rhi_vulkan)
        target_link_libraries(engine_rhi_vulkan PRIVATE
            ${WAYLAND_LIBRARIES} ${XKB_LIBRARIES} dl pthread)
    endif()
elseif(ENGINE_PLATFORM STREQUAL "windows")
    target_link_libraries(engine_rhi_opengl PRIVATE opengl32)
elseif(ENGINE_PLATFORM STREQUAL "macos")
    if(TARGET engine_rhi_vulkan)
        target_link_libraries(engine_rhi_vulkan PRIVATE
            "-framework Cocoa" "-framework QuartzCore" "-framework Metal"
            "-framework IOKit")
    endif()
elseif(ENGINE_PLATFORM STREQUAL "ios" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
    if(TARGET engine_rhi_vulkan)
        target_link_libraries(engine_rhi_vulkan PRIVATE dl)
        if(ENGINE_PLATFORM STREQUAL "android")
            target_link_libraries(engine_rhi_vulkan PRIVATE android)
        endif()
    endif()
endif()

# Executable
add_executable(engine_demo src/main.c)
target_link_libraries(engine_demo PRIVATE engine break_myui m)
engine_link_rhi_backend(engine_demo)
if(ENGINE_PLATFORM STREQUAL "ios")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/apps/ios_Info.plist")
    file(GLOB_RECURSE ENGINE_DEMO_IOS_RESOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/*"
        "${CMAKE_CURRENT_SOURCE_DIR}/shaders/*")
    foreach(_resource IN LISTS ENGINE_DEMO_IOS_RESOURCES)
        file(RELATIVE_PATH _resource_rel "${CMAKE_CURRENT_SOURCE_DIR}" "${_resource}")
        get_filename_component(_resource_dir "${_resource_rel}" DIRECTORY)
        set_property(SOURCE "${_resource}" PROPERTY
            MACOSX_PACKAGE_LOCATION "${_resource_dir}")
    endforeach()
    set_source_files_properties(src/main.c PROPERTIES
        LANGUAGE OBJC COMPILE_OPTIONS "-fno-objc-arc")
    set_source_files_properties(src/apps/ios_main.m PROPERTIES
        COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-fno-objc-arc")
    target_sources(engine_demo PRIVATE src/apps/ios_main.m
        ${ENGINE_DEMO_IOS_RESOURCES})
    set_target_properties(engine_demo PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.purecengine.engine-demo"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/apps/ios_Info.plist"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.purecengine.engine-demo")
    target_link_libraries(engine_demo PRIVATE
        "-framework UIKit" "-framework QuartzCore" "-framework Metal"
        "-framework Foundation" Threads::Threads)
endif()
# main() holds ~4.4 MB of renderer/subsystem structs as locals, sized
# against the Linux default 8 MB stack; the MSVC-family linker default
# reserve is 1 MB, which faults during the prologue stack probe on
# Windows. Match the Linux reserve (virtual only; pages commit on
# demand, zero runtime cost).
if(WIN32)
    if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC" OR MSVC)
        target_link_options(engine_demo PRIVATE "/STACK:8388608")
    elseif(CMAKE_C_COMPILER_ID MATCHES "Clang")
        target_link_options(engine_demo PRIVATE "-Wl,/STACK:8388608")
    endif()
    # MinGW (GNU ld) is left untouched: its flag syntax differs and the
    # MinGW native/cross builds remain unverified pending validation.
endif()

if(ENGINE_BUILD_TESTS)
    # Vulkan test executable
    add_executable(test_vulkan src/test_vulkan.c tests/rhi_oracle.c)
    # R550-E: keep the VK validation gate available to the integration test.
    # The test opts in through BREAK_VK_VALIDATION so interactive startup does
    # not pay the validation-layer enumeration cost by default.
    target_compile_definitions(test_vulkan PRIVATE ENGINE_VK_VALIDATION=1)
    if(MSVC)
        target_compile_options(test_vulkan PRIVATE /wd4702)
    endif()
    target_link_libraries(test_vulkan PRIVATE engine m)
    engine_link_rhi_backend(test_vulkan)
endif()

add_executable(packer tools/packer.c tools/pak_tree.c src/core/crc32.c src/platform/platform_fs.c)
target_include_directories(packer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(packer PRIVATE -Wno-format-truncation)
endif()
if(ENGINE_PLATFORM STREQUAL "windows")
    target_compile_definitions(packer PRIVATE _WIN32_WINNT=0x0601)
endif()

# Rule-engine core: C99-only and independent of engine graphics, UI, and Lua.
add_library(rule_engine_core STATIC
    src/rule_engine/allocator.c src/rule_engine/facts.c src/rule_engine/values.c
    src/rule_engine/parser.c src/rule_engine/ir.c src/rule_engine/ir_validate.c src/rule_engine/engine.c src/rule_engine/extensions.c
    src/rule_engine/builtins.c
    src/rule_engine/transactions.c
    src/rule_engine/tumbling_session.c src/rule_engine/memory_provider.c
     src/rule_engine/stream_correlation.c src/rule_engine/stream_analytics.c src/rule_engine/stream_join.c src/rule_engine/ir_eval.c
     src/rule_engine/stream_eval.c
     src/rule_engine/tms.c
    src/rule_engine/rete.c src/rule_engine/advanced.c src/rule_engine/backward.c
     src/rule_engine/backward_machine.c
      src/rule_engine/backward_machine_context.c
      src/rule_engine/backward_machine_bind.c
       src/rule_engine/backward_machine_goal.c src/rule_engine/query.c
     src/rule_engine/proof_graph.c
     src/rule_engine/query_exec.c
    src/rule_engine/executor.c src/rule_engine/templates.c src/rule_engine/agenda.c)
set_property(TARGET rule_engine_core PROPERTY C_STANDARD 99)
target_include_directories(rule_engine_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(NOT MSVC)
    target_link_libraries(rule_engine_core PUBLIC m)
endif()
if(RULE_ENGINE_ENABLE_REDIS)
    set(_rule_engine_hiredis_source_dir "")
    set(_rule_engine_hiredis_target "")
    if(RULE_ENGINE_REDIS_SOURCE_DIR)
        if(EXISTS "${RULE_ENGINE_REDIS_SOURCE_DIR}/deps/hiredis/hiredis.h")
            set(_rule_engine_hiredis_source_dir "${RULE_ENGINE_REDIS_SOURCE_DIR}/deps/hiredis")
        elseif(EXISTS "${RULE_ENGINE_REDIS_SOURCE_DIR}/hiredis.h")
            set(_rule_engine_hiredis_source_dir "${RULE_ENGINE_REDIS_SOURCE_DIR}")
        else()
            message(FATAL_ERROR
                "RULE_ENGINE_REDIS_SOURCE_DIR must be a Redis source tree or hiredis source directory")
        endif()
        add_library(rule_engine_hiredis STATIC
            ${_rule_engine_hiredis_source_dir}/alloc.c
            ${_rule_engine_hiredis_source_dir}/async.c
            ${_rule_engine_hiredis_source_dir}/hiredis.c
            ${_rule_engine_hiredis_source_dir}/net.c
            ${_rule_engine_hiredis_source_dir}/read.c
            ${_rule_engine_hiredis_source_dir}/sds.c
            ${_rule_engine_hiredis_source_dir}/sockcompat.c)
        set_property(TARGET rule_engine_hiredis PROPERTY C_STANDARD 99)
        target_include_directories(rule_engine_hiredis PUBLIC
            ${_rule_engine_hiredis_source_dir}/..
            ${_rule_engine_hiredis_source_dir})
        if(WIN32)
            target_link_libraries(rule_engine_hiredis PUBLIC ws2_32 crypt32)
        endif()
        set(_rule_engine_hiredis_target rule_engine_hiredis)
        message(STATUS "Redis source detected at ${_rule_engine_hiredis_source_dir}; building bundled hiredis")
    else()
        find_path(HIREDIS_INCLUDE_DIR hiredis/hiredis.h)
        find_library(HIREDIS_LIBRARY NAMES hiredis)
    endif()
    if(_rule_engine_hiredis_target OR (HIREDIS_INCLUDE_DIR AND HIREDIS_LIBRARY))
        set(RULE_ENGINE_HAS_HIREDIS ON)
        target_sources(rule_engine_core PRIVATE src/rule_engine/redis_provider.c)
        target_compile_definitions(rule_engine_core PRIVATE RE_HAS_HIREDIS)
        if(_rule_engine_hiredis_target)
            target_include_directories(rule_engine_core PRIVATE ${_rule_engine_hiredis_source_dir}/..)
            target_link_libraries(rule_engine_core PRIVATE ${_rule_engine_hiredis_target})
        else()
            target_include_directories(rule_engine_core PRIVATE ${HIREDIS_INCLUDE_DIR})
            target_link_libraries(rule_engine_core PRIVATE ${HIREDIS_LIBRARY})
        endif()
        if(WIN32)
            # hiredis's socket calls need Winsock2 on the link line. PRIVATE on
            # the static rule_engine_core still propagates to its consumers
            # (e.g. test_rule_engine_stream_ext) via the link-only interface.
            target_link_libraries(rule_engine_core PRIVATE ws2_32)
        endif()
        if(_rule_engine_hiredis_target)
            message(STATUS "Redis client enabled from ${_rule_engine_hiredis_source_dir}")
        else()
            message(STATUS "Redis client detected at ${HIREDIS_INCLUDE_DIR}; native Redis state provider enabled")
        endif()
    else()
        # Documented boundary: a missing client disables the option; there is
        # no silent fallback to another provider.
        message(STATUS "RULE_ENGINE_ENABLE_REDIS requested but hiredis not found - option disabled (no fallback)")
        set(RULE_ENGINE_ENABLE_REDIS OFF CACHE BOOL
            "Enable native Redis state provider (requires hiredis and a controlled integration service)" FORCE)
    endif()
endif()
if(RULE_ENGINE_ENABLE_C11_PARALLEL)
    include(CheckIncludeFile)
    check_include_file(threads.h RULE_ENGINE_HAS_THREADS_H)
    if(NOT RULE_ENGINE_HAS_THREADS_H)
        message(FATAL_ERROR "RULE_ENGINE_ENABLE_C11_PARALLEL requires C11 <threads.h>")
    endif()
    set_source_files_properties(src/rule_engine/executor.c PROPERTIES C_STANDARD 11)
    if(MSVC)
        set_source_files_properties(src/rule_engine/executor.c PROPERTIES COMPILE_OPTIONS "/std:c11")
    endif()
    target_compile_definitions(rule_engine_core PRIVATE RE_ENABLE_C11_PARALLEL=1)
endif()

# Rule-engine baseline benchmark. Timing-sensitive by design; build and run it
# manually rather than registering it as a CTest test.
add_executable(rule_engine_bench tools/rule_engine_bench.c)
set_property(TARGET rule_engine_bench PROPERTY C_STANDARD 99)
target_link_libraries(rule_engine_bench PRIVATE rule_engine_core)

# Compile-only public ABI consumer; no graphics or Lua dependency.
add_library(rule_engine_c99_consumer OBJECT tests/rule_engine_c99_consumer.c)
set_property(TARGET rule_engine_c99_consumer PROPERTY C_STANDARD 99)
target_include_directories(rule_engine_c99_consumer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Merges break.trace documents from several processes into one timeline.
add_executable(trace_convert tools/trace_convert.c src/core/trace_core_app.c)
target_include_directories(trace_convert PRIVATE src)

add_executable(trace_merge tools/trace_merge.c src/core/trace_merge.c
    src/core/trace_core_app.c src/core/clock_offset.c)
target_include_directories(trace_merge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# Verification tool: mounts a .pak via VFS and compares against source files
add_executable(verify_pak tools/verify_pak.c tools/pak_tree.c src/asset/vfs.c src/core/crc32.c src/core/log.c
    src/platform/platform_fs.c)
target_include_directories(verify_pak PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/external
)
if(ENGINE_PLATFORM STREQUAL "windows")
    target_compile_definitions(verify_pak PRIVATE _WIN32_WINNT=0x0601)
endif()
set(_packer_test_native_windows OFF)
if(WIN32 AND NOT CMAKE_CROSSCOMPILING)
    set(_packer_test_native_windows ON)
endif()
if(ENGINE_BUILD_TESTS)
    # Byte-level PAK fixtures (tamper, v1 archive) for the roundtrip script.
    add_executable(pak_test_fixture tests/pak_test_fixture.c)
    add_test(NAME test_packer_roundtrip
        COMMAND ${CMAKE_COMMAND}
            -DPACKER=$<TARGET_FILE:packer>
            -DVERIFY=$<TARGET_FILE:verify_pak>
            -DFIXTURE=$<TARGET_FILE:pak_test_fixture>
            "-DTOOL_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DTARGET_POSIX=${UNIX}
            -DTARGET_WINDOWS=${WIN32}
            -DNATIVE_WINDOWS=${_packer_test_native_windows}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/packer-roundtrip
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_packer_roundtrip.cmake)
    set_tests_properties(test_packer_roundtrip PROPERTIES LABELS "headless;asset")

    if(_packer_test_native_windows)
        add_test(NAME test_packer_windows_file_symlink
            COMMAND ${CMAKE_COMMAND}
                -DPACKER=$<TARGET_FILE:packer>
                -DVERIFY=$<TARGET_FILE:verify_pak>
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/packer-windows-file-symlink
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_packer_windows_file_symlink.cmake)
        set_tests_properties(test_packer_windows_file_symlink PROPERTIES
            LABELS "headless;asset;platform_contract"
            SKIP_RETURN_CODE 77
            SKIP_REGULAR_EXPRESSION "PACKER_WINDOWS_FILE_SYMLINK_PRIVILEGE_SKIP")
    endif()

    set(_pak_tools_fault_args "")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang"
       AND NOT CMAKE_CROSSCOMPILING)
        # Test-only copies of the tools with readdir/stat/fread fault injection;
        # the production packer and verify_pak stay unwrapped.
        foreach(_pak_tool packer verify_pak)
            get_target_property(_pak_tool_sources ${_pak_tool} SOURCES)
            add_executable(${_pak_tool}_fault_test ${_pak_tool_sources}
                tests/pak_tool_fault_shim.c)
            foreach(_pak_tool_property INCLUDE_DIRECTORIES COMPILE_DEFINITIONS
                    COMPILE_OPTIONS)
                get_target_property(_pak_tool_value ${_pak_tool} ${_pak_tool_property})
                if(_pak_tool_value)
                    set_property(TARGET ${_pak_tool}_fault_test
                        PROPERTY ${_pak_tool_property} ${_pak_tool_value})
                endif()
            endforeach()
            # Fortified fread calls __fread_chk, which --wrap=fread misses.
            target_compile_options(${_pak_tool}_fault_test PRIVATE -U_FORTIFY_SOURCE)
            target_link_options(${_pak_tool}_fault_test PRIVATE
                "-Wl,--wrap=readdir" "-Wl,--wrap=readdir64"
                "-Wl,--wrap=stat" "-Wl,--wrap=stat64"
                "-Wl,--wrap=fopen" "-Wl,--wrap=fopen64" "-Wl,--wrap=fread")
        endforeach()
        set(_pak_tools_fault_args
            -DPACKER_FAULT=$<TARGET_FILE:packer_fault_test>
            -DVERIFY_FAULT=$<TARGET_FILE:verify_pak_fault_test>)
    endif()
    set(_pak_tools_native_posix OFF)
    if(UNIX AND NOT CMAKE_CROSSCOMPILING)
        set(_pak_tools_native_posix ON)
    endif()
    add_test(NAME test_pak_tools_fail_closed
        COMMAND ${CMAKE_COMMAND}
            -DPACKER=$<TARGET_FILE:packer>
            -DVERIFY=$<TARGET_FILE:verify_pak>
            ${_pak_tools_fault_args}
            "-DTOOL_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DTARGET_POSIX=${UNIX}
            -DNATIVE_POSIX=${_pak_tools_native_posix}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/pak-tools-fail-closed
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pak_tools_fail_closed.cmake)
    set_tests_properties(test_pak_tools_fail_closed PROPERTIES
        LABELS "headless;asset" TIMEOUT 120)

    if(UNIX AND NOT CMAKE_CROSSCOMPILING)
        add_executable(test_packer_write_failure tests/test_packer_write_failure.c)
        add_test(NAME test_packer_write_failure
            COMMAND $<TARGET_FILE:test_packer_write_failure>
                $<TARGET_FILE:packer>
                ${CMAKE_CURRENT_BINARY_DIR}/packer-write-failure)
        set_tests_properties(test_packer_write_failure PROPERTIES
            LABELS "headless;asset" TIMEOUT 30)
    endif()
endif()

# OFFLINE release tooling for signed update manifests (keygen/build/sign);
# POSIX only (directory walk via dirent/lstat; the release machine is Unix).
# The signing tool links OpenSSL directly — break_crypto stays verify-only
# ("client verifies only", security_threat_model.md §4) — and never links
# into a runtime binary. break_manifest_verify drives the CLIENT verifier
# (break_update) so the end-to-end test proves tool output == client input.
if(BREAK_ENABLE_CRYPTO AND TARGET break_update AND NOT WIN32)
    add_executable(break_manifest_tool tools/break_manifest_tool.c)
    target_link_libraries(break_manifest_tool PRIVATE OpenSSL::Crypto)
    add_executable(break_manifest_verify tools/break_manifest_verify.c src/platform/platform_fs.c)
    target_include_directories(break_manifest_verify PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_manifest_verify PRIVATE break_update)
    if(ENGINE_BUILD_TESTS)
        add_test(NAME test_break_manifest_tool
            COMMAND ${CMAKE_COMMAND}
                -DTOOL=$<TARGET_FILE:break_manifest_tool>
                -DVERIFY=$<TARGET_FILE:break_manifest_verify>
                "-DTARGET_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/break-manifest-tool
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_manifest_tool.cmake)
        set_tests_properties(test_break_manifest_tool PROPERTIES LABELS "headless;security;update")
    endif()
endif()

# editor remote key provisioning: generates a per-device AUTH-v2 key into a
# --remote-keyring-file plus the device's raw PSK file (needs the CSPRNG).
if(BREAK_ENABLE_CRYPTO AND TARGET break_crypto)
    add_executable(break_keygen tools/break_keygen.c src/platform/keyring_lock.c)
    target_link_libraries(break_keygen PRIVATE break_crypto)
    if(ENGINE_BUILD_TESTS)
        add_test(NAME test_break_keygen
            COMMAND ${CMAKE_COMMAND}
                -DKEYGEN=$<TARGET_FILE:break_keygen>
                "-DTARGET_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/break-keygen
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_keygen.cmake)
        set_tests_properties(test_break_keygen PROPERTIES LABELS "headless;security")
    endif()
endif()

# Strict, allocation-free verifier for Unicode LineBreakTest-compatible files.
add_executable(verify_myui_line_break tools/verify_myui_line_break.c)
target_include_directories(verify_myui_line_break PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
)
target_link_libraries(verify_myui_line_break PRIVATE myui_core)

# Golden-corpus verifier for CSS conditional media (strict, context-driven).
add_executable(verify_myui_css_media tools/verify_myui_css_media.c)
target_include_directories(verify_myui_css_media PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
)
target_link_libraries(verify_myui_css_media PRIVATE myui_core)

# Headless ECharts feature demo: renders every supported feature to PPM.
add_executable(echarts_demo tools/echarts_demo.c
    src/myui/myui/echarts/my_echart_mvvm.c)
target_include_directories(echarts_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
)
target_link_libraries(echarts_demo PRIVATE myui_core m Threads::Threads)
add_test(NAME echarts_demo_smoke COMMAND echarts_demo ${CMAKE_CURRENT_BINARY_DIR})

# Headless core-widget demo: buttons, labels, inputs, sliders, and more.
add_executable(myui_widgets_demo tools/myui_widgets_demo.c)
target_include_directories(myui_widgets_demo PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
)
target_link_libraries(myui_widgets_demo PRIVATE myui_core m Threads::Threads)
add_test(NAME myui_widgets_demo_smoke COMMAND myui_widgets_demo ${CMAKE_CURRENT_BINARY_DIR})

# Interactive explorer: live chart driven by real widgets with switchable
# software / GL rendering on Wayland, plus headless selftest and screenshots.
if(NOT WIN32 AND NOT APPLE)
find_program(WAYLAND_SCANNER wayland-scanner)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(EX_WAYLAND QUIET wayland-client wayland-egl egl glesv2)
endif()
endif()
if(NOT WIN32 AND NOT APPLE AND WAYLAND_SCANNER AND EX_WAYLAND_FOUND)
  set(EX_EXPLORER_PLATFORMS "wayland, soft+gl; headless")
  execute_process(
      COMMAND ${WAYLAND_SCANNER} client-header
              /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
              ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h)
  execute_process(
      COMMAND ${WAYLAND_SCANNER} public-code
              /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
              ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c)
  set(EX_EXPLORER_SOURCES tools/myui_explorer.c
      ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c)
  set(EX_EXPLORER_DEFS "")
  set(EX_EXPLORER_LIBS ${EX_WAYLAND_LIBRARIES})
  set(EX_EXPLORER_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
      ${CMAKE_CURRENT_BINARY_DIR} ${EX_WAYLAND_INCLUDE_DIRS})
else()
  set(EX_EXPLORER_PLATFORMS "headless only (wayland/EGL dev pkgs missing)")
  set(EX_EXPLORER_SOURCES tools/myui_explorer.c)
  set(EX_EXPLORER_DEFS EX_EXPLORER_NO_WAYLAND=1)
  set(EX_EXPLORER_LIBS "")
  set(EX_EXPLORER_INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
endif()
if(WIN32)
  list(APPEND EX_EXPLORER_SOURCES tools/ex_platform_win32.c)
  list(APPEND EX_EXPLORER_LIBS gdi32 user32 opengl32)
elseif(APPLE)
  list(APPEND EX_EXPLORER_SOURCES tools/ex_platform_macos.m)
  list(APPEND EX_EXPLORER_LIBS "-framework Cocoa" "-framework OpenGL")
  # Same policy as src/platform/window_cocoa.m: Cocoa/OpenGL headers
  # (deprecated NSOpenGL included) cannot satisfy -Werror -pedantic, and
  # the file uses manual reference counting.
  set_source_files_properties(tools/ex_platform_macos.m PROPERTIES
      COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-Wno-deprecated-declarations;-fno-objc-arc")
endif()
if(NOT WIN32 AND NOT APPLE AND WAYLAND_SCANNER AND EX_WAYLAND_FOUND)
  # wayland-scanner output is generated code — exempt from -Werror
  # -pedantic like the other generated/system sources.
  set_source_files_properties(
      ${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c PROPERTIES
      COMPILE_OPTIONS "-Wno-error;-Wno-pedantic")
endif()
add_executable(myui_explorer ${EX_EXPLORER_SOURCES})
target_include_directories(myui_explorer PRIVATE ${EX_EXPLORER_INCLUDES})
target_compile_definitions(myui_explorer PRIVATE ${EX_EXPLORER_DEFS})
target_link_libraries(myui_explorer PRIVATE myui_core m Threads::Threads
    ${EX_EXPLORER_LIBS})
message(STATUS "myui_explorer platforms: ${EX_EXPLORER_PLATFORMS}")
add_test(NAME myui_explorer_selftest COMMAND myui_explorer --selftest
    ${CMAKE_CURRENT_BINARY_DIR})
add_test(NAME myui_explorer_selftest_deterministic
    COMMAND ${CMAKE_COMMAND}
        -DEXPLORER=$<TARGET_FILE:myui_explorer>
        -DRUN_A=${CMAKE_CURRENT_BINARY_DIR}/explorer-det-a
        -DRUN_B=${CMAKE_CURRENT_BINARY_DIR}/explorer-det-b
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/explorer_determinism_check.cmake)

# The demo/explorer tools are process-lifetime by design (resources held
# until OS exit); keep LeakSanitizer from reading that as a failure.
set_tests_properties(myui_widgets_demo_smoke myui_explorer_selftest
    myui_explorer_selftest_deterministic
    PROPERTIES ENVIRONMENT "ASAN_OPTIONS=detect_leaks=0")

# Strict, bounded verifier for versioned SA dictionary golden corpora.
add_executable(verify_myui_sa_dictionary tools/verify_myui_sa_dictionary.c)
target_include_directories(verify_myui_sa_dictionary PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
)
target_link_libraries(verify_myui_sa_dictionary PRIVATE myui_core)

add_library(mycompose STATIC
    src/myui/mycompose/my_compose.c
    src/myui/mycompose/my_compose_tree.c
    src/myui/mycompose/my_compose_remember.c
    src/myui/mycompose/my_compose_store.c
    src/myui/mycompose/my_compose_runtime.c)
set_property(TARGET mycompose PROPERTY C_STANDARD 11)
target_include_directories(mycompose PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mycompose PUBLIC Threads::Threads)

add_library(mycompose_cpp20 INTERFACE)
target_include_directories(mycompose_cpp20 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mycompose_cpp20 INTERFACE mycompose)

add_library(mycompose_myui STATIC
    src/myui/mycompose_myui/my_compose_myui.c)
set_property(TARGET mycompose_myui PROPERTY C_STANDARD 11)
target_include_directories(mycompose_myui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mycompose_myui PUBLIC mycompose myui_core)

# --- Unit Tests ---
if(ENGINE_BUILD_TESTS)
    enable_testing()

    set(TEST_INCLUDE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)

    add_executable(test_mycompose_tree tests/test_mycompose_tree.c)
    target_include_directories(test_mycompose_tree PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_tree PRIVATE mycompose)
    add_test(NAME test_mycompose_tree COMMAND test_mycompose_tree)
    set_tests_properties(test_mycompose_tree PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_remember tests/test_mycompose_remember.c)
    target_include_directories(test_mycompose_remember PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_remember PRIVATE mycompose)
    add_test(NAME test_mycompose_remember COMMAND test_mycompose_remember)
    set_tests_properties(test_mycompose_remember PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_store tests/test_mycompose_store.c)
    target_include_directories(test_mycompose_store PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_store PRIVATE mycompose)
    add_test(NAME test_mycompose_store COMMAND test_mycompose_store)
    set_tests_properties(test_mycompose_store PROPERTIES LABELS "headless;compose")

    # Compile the shared fixture itself as C11, then link its object into the
    # C++20 test. This checks both independent C behavior and real C/C++ ABI.
    set_source_files_properties(tests/compose_parity_fixture.h PROPERTIES LANGUAGE C)
    add_executable(test_mycompose_cpp20_c_fixture tests/compose_parity_fixture.h)
    target_compile_definitions(test_mycompose_cpp20_c_fixture PRIVATE
        MY_COMPOSE_PARITY_FIXTURE_IMPLEMENTATION=1 MY_COMPOSE_PARITY_FIXTURE_MAIN=1)
    target_include_directories(test_mycompose_cpp20_c_fixture PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_cpp20_c_fixture PRIVATE mycompose m)
    add_test(NAME test_mycompose_cpp20_c_fixture COMMAND test_mycompose_cpp20_c_fixture)
    set_tests_properties(test_mycompose_cpp20_c_fixture PROPERTIES LABELS "headless;compose")

    add_library(mycompose_cpp20_parity_c OBJECT tests/compose_parity_fixture.h)
    target_compile_definitions(mycompose_cpp20_parity_c PRIVATE
        MY_COMPOSE_PARITY_FIXTURE_IMPLEMENTATION=1)
    target_include_directories(mycompose_cpp20_parity_c PRIVATE ${TEST_INCLUDE_DIRS})

    add_executable(test_mycompose_cpp20 tests/test_mycompose_cpp20.cpp
        $<TARGET_OBJECTS:mycompose_cpp20_parity_c>)
    target_include_directories(test_mycompose_cpp20 PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_cpp20 PRIVATE mycompose_cpp20 m)
    add_test(NAME test_mycompose_cpp20 COMMAND test_mycompose_cpp20)
    set_tests_properties(test_mycompose_cpp20 PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_cpp20_header tests/test_mycompose_cpp20_header.cpp)
    target_include_directories(test_mycompose_cpp20_header PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_cpp20_header PRIVATE mycompose_cpp20)
    add_test(NAME test_mycompose_cpp20_header COMMAND test_mycompose_cpp20_header)
    set_tests_properties(test_mycompose_cpp20_header PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_cpp20_noexcept tests/test_mycompose_cpp20_header.cpp)
    target_include_directories(test_mycompose_cpp20_noexcept PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_cpp20_noexcept PRIVATE mycompose_cpp20)
    if(MSVC)
        target_compile_options(test_mycompose_cpp20_noexcept PRIVATE /EHs-c-)
        target_compile_definitions(test_mycompose_cpp20_noexcept PRIVATE _HAS_EXCEPTIONS=0)
    else()
        target_compile_options(test_mycompose_cpp20_noexcept PRIVATE -fno-exceptions)
    endif()
    add_test(NAME test_mycompose_cpp20_noexcept COMMAND test_mycompose_cpp20_noexcept)
    set_tests_properties(test_mycompose_cpp20_noexcept PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_runtime tests/test_mycompose_runtime.c)
    target_include_directories(test_mycompose_runtime PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mycompose_runtime PRIVATE mycompose)
    add_test(NAME test_mycompose_runtime COMMAND test_mycompose_runtime)
    set_tests_properties(test_mycompose_runtime PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_async tests/test_mycompose_async.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_mycompose_async PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_mycompose_async PRIVATE mycompose_myui m Threads::Threads)
    add_test(NAME test_mycompose_async COMMAND test_mycompose_async)
    set_tests_properties(test_mycompose_async PROPERTIES LABELS "headless;compose")

    add_executable(test_mycompose_myui tests/test_mycompose_myui.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_mycompose_myui PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_mycompose_myui PRIVATE mycompose_myui m Threads::Threads)
    add_test(NAME test_mycompose_myui COMMAND test_mycompose_myui)
    set_tests_properties(test_mycompose_myui PROPERTIES LABELS "headless;compose")

    add_executable(test_glad_wgl_loader tests/test_glad_wgl_loader.c external/glad.c)
    target_include_directories(test_glad_wgl_loader PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/external)
    target_compile_definitions(test_glad_wgl_loader PRIVATE _WIN32=1)
    if(NOT WIN32)
        target_include_directories(test_glad_wgl_loader PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/win32_stub)
        target_compile_definitions(test_glad_wgl_loader PRIVATE
            __stdcall= TEST_WGL_LOADER_SIMULATED=1)
    else()
        target_link_libraries(test_glad_wgl_loader PRIVATE opengl32)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(test_glad_wgl_loader PRIVATE -Wno-pedantic)
    endif()
    add_test(NAME test_glad_wgl_loader COMMAND test_glad_wgl_loader)
    set_tests_properties(test_glad_wgl_loader PROPERTIES
        LABELS "headless;platform_contract")
    if(WIN32)
        set_tests_properties(test_glad_wgl_loader PROPERTIES SKIP_RETURN_CODE 77)
    endif()
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        find_program(REMOTE_CI_CLANG_CL NAMES clang-cl)
        find_program(REMOTE_CI_ZIG_EXECUTABLE NAMES zig)
        if(REMOTE_CI_CLANG_CL AND REMOTE_CI_ZIG_EXECUTABLE)
            add_test(NAME test_remote_ci_windows_contract
                COMMAND ${CMAKE_COMMAND}
                    -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/remote-ci-windows-contract
                    -DCLANG_CL=${REMOTE_CI_CLANG_CL}
                    -DZIG_EXECUTABLE=${REMOTE_CI_ZIG_EXECUTABLE}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_remote_ci_windows_contract.cmake)
            set_tests_properties(test_remote_ci_windows_contract PROPERTIES
                LABELS "headless;platform_contract" TIMEOUT 180)
        endif()
    endif()

    # Focused rule-engine ABI and behavior tests, independent of graphics/Lua.
    add_executable(test_rule_engine tests/test_rule_engine.c)
    set_property(TARGET test_rule_engine PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine PRIVATE ${TEST_INCLUDE_DIRS})

    # Dual-language gate (docs/Build_Guide.md): the public C API headers must
    # compile and link from a C++20 TU. Links engine for the platform macros
    # and one live cross-language call.
    add_executable(test_public_api_cpp20 tests/test_public_api_cpp20.cpp)
    set_property(TARGET test_public_api_cpp20 PROPERTY CXX_STANDARD 20)
    set_property(TARGET test_public_api_cpp20 PROPERTY CXX_STANDARD_REQUIRED ON)
    target_include_directories(test_public_api_cpp20 PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_public_api_cpp20 PRIVATE engine)
    add_test(NAME test_public_api_cpp20 COMMAND test_public_api_cpp20)
    set_tests_properties(test_public_api_cpp20 PROPERTIES LABELS "headless;platform_contract")
    target_link_libraries(test_rule_engine PRIVATE rule_engine_core)
    if(RULE_ENGINE_ENABLE_REDIS AND RULE_ENGINE_HAS_HIREDIS)
        target_compile_definitions(test_rule_engine PRIVATE RE_HAS_HIREDIS)
    endif()
    add_test(NAME test_rule_engine COMMAND test_rule_engine)

    add_executable(test_rule_engine_transactions tests/test_rule_engine_transactions.c)
    set_property(TARGET test_rule_engine_transactions PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_transactions PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_transactions PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_transactions COMMAND test_rule_engine_transactions)

    add_executable(test_rule_engine_tms tests/test_rule_engine_tms.c)
    set_property(TARGET test_rule_engine_tms PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_tms PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_tms PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_tms COMMAND test_rule_engine_tms)

    add_executable(test_rule_engine_grl_semantics tests/test_rule_engine_grl_semantics.c)
    set_property(TARGET test_rule_engine_grl_semantics PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_grl_semantics PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_grl_semantics PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_grl_semantics COMMAND test_rule_engine_grl_semantics)

    add_executable(test_rule_engine_ir tests/test_rule_engine_ir.c)
    set_property(TARGET test_rule_engine_ir PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_ir PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_ir PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_ir COMMAND test_rule_engine_ir)

    add_executable(test_rule_engine_forall_limits tests/test_rule_engine_forall_limits.c)
    set_property(TARGET test_rule_engine_forall_limits PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_forall_limits PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_forall_limits PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_forall_limits COMMAND test_rule_engine_forall_limits)

    add_executable(test_rule_engine_rete_incremental tests/test_rule_engine_rete_incremental.c)
    set_property(TARGET test_rule_engine_rete_incremental PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_rete_incremental PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_rete_incremental PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_rete_incremental COMMAND test_rule_engine_rete_incremental)

    add_executable(test_rule_engine_incremental tests/test_rule_engine_incremental.c)
    set_property(TARGET test_rule_engine_incremental PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_incremental PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_incremental PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_incremental COMMAND test_rule_engine_incremental)

    add_executable(test_rule_engine_agenda tests/test_rule_engine_agenda.c)
    set_property(TARGET test_rule_engine_agenda PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_agenda PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_agenda PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_agenda COMMAND test_rule_engine_agenda)

    add_executable(test_rule_engine_backward tests/test_rule_engine_backward.c)
    set_property(TARGET test_rule_engine_backward PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_backward PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_backward PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_backward COMMAND test_rule_engine_backward)

    add_executable(test_rule_engine_backward_ext tests/test_rule_engine_backward_ext.c)
    set_property(TARGET test_rule_engine_backward_ext PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_backward_ext PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_backward_ext PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_backward_ext COMMAND test_rule_engine_backward_ext)

    add_executable(test_rule_engine_grl_surface tests/test_rule_engine_grl_surface.c)
    set_property(TARGET test_rule_engine_grl_surface PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_grl_surface PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_grl_surface PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_grl_surface COMMAND test_rule_engine_grl_surface)

    add_executable(test_rule_engine_plugin_parity tests/test_rule_engine_plugin_parity.c)
    set_property(TARGET test_rule_engine_plugin_parity PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_plugin_parity PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_plugin_parity PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_plugin_parity COMMAND test_rule_engine_plugin_parity)

    add_executable(test_rule_engine_example_coverage tests/test_rule_engine_example_coverage.c)
    set_property(TARGET test_rule_engine_example_coverage PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_example_coverage PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_example_coverage PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_example_coverage COMMAND test_rule_engine_example_coverage)

    add_executable(test_rule_engine_query_blocks tests/test_rule_engine_query_blocks.c)
    set_property(TARGET test_rule_engine_query_blocks PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_query_blocks PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_query_blocks PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_query_blocks COMMAND test_rule_engine_query_blocks)

    add_executable(test_rule_engine_stream_ext tests/test_rule_engine_stream_ext.c)
    set_property(TARGET test_rule_engine_stream_ext PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_stream_ext PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_stream_ext PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_stream_ext COMMAND test_rule_engine_stream_ext)
    # Mirror the rule_engine_core condition: the test sees RE_HAS_HIREDIS
    # exactly when the native adapter was compiled into the library.
    if(RULE_ENGINE_ENABLE_REDIS AND RULE_ENGINE_HAS_HIREDIS)
        target_compile_definitions(test_rule_engine_stream_ext PRIVATE RE_HAS_HIREDIS)
    endif()

    add_executable(test_rule_engine_stream_grl tests/test_rule_engine_stream_grl.c)
    set_property(TARGET test_rule_engine_stream_grl PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_stream_grl PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_stream_grl PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_stream_grl COMMAND test_rule_engine_stream_grl)

    add_executable(test_rule_engine_stream_eval tests/test_rule_engine_stream_eval.c)
    set_property(TARGET test_rule_engine_stream_eval PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_stream_eval PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_stream_eval PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_stream_eval COMMAND test_rule_engine_stream_eval)

    add_executable(test_rule_engine_backward_deep_chain tests/test_rule_engine_backward_deep_chain.c)
    set_property(TARGET test_rule_engine_backward_deep_chain PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_backward_deep_chain PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_backward_deep_chain PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_backward_deep_chain COMMAND test_rule_engine_backward_deep_chain)

     add_executable(test_backward_machine_structure tests/test_backward_machine_structure.c)
    set_property(TARGET test_backward_machine_structure PROPERTY C_STANDARD 99)
    target_include_directories(test_backward_machine_structure PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_backward_machine_structure PRIVATE
        TEST_SOURCE_ROOT="${ENGINE_TEST_SOURCE_ROOT}"
    )
    target_link_libraries(test_backward_machine_structure PRIVATE rule_engine_core)
     add_test(NAME test_backward_machine_structure COMMAND test_backward_machine_structure)

     add_executable(test_backward_machine_context tests/test_backward_machine_context.c)
     set_property(TARGET test_backward_machine_context PROPERTY C_STANDARD 99)
     target_include_directories(test_backward_machine_context PRIVATE ${TEST_INCLUDE_DIRS})
     target_link_libraries(test_backward_machine_context PRIVATE rule_engine_core)
     add_test(NAME test_backward_machine_context COMMAND test_backward_machine_context)

    add_executable(test_rule_engine_backward_bindings tests/test_rule_engine_backward_bindings.c)
    set_property(TARGET test_rule_engine_backward_bindings PROPERTY C_STANDARD 99)
    target_include_directories(test_rule_engine_backward_bindings PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rule_engine_backward_bindings PRIVATE rule_engine_core)
    add_test(NAME test_rule_engine_backward_bindings COMMAND test_rule_engine_backward_bindings)


    add_executable(rule_engine_fuzz_smoke tests/rule_engine_fuzz_smoke.c)
    set_property(TARGET rule_engine_fuzz_smoke PROPERTY C_STANDARD 99)
    target_include_directories(rule_engine_fuzz_smoke PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(rule_engine_fuzz_smoke PRIVATE rule_engine_core)
    add_test(NAME rule_engine_fuzz_smoke COMMAND rule_engine_fuzz_smoke)
    set_tests_properties(rule_engine_fuzz_smoke PROPERTIES TIMEOUT 20 LABELS hardening)

    if(RULE_ENGINE_ENABLE_C11_PARALLEL)
        add_executable(test_rule_engine_executor_stress tests/test_rule_engine_executor_stress.c)
        set_property(TARGET test_rule_engine_executor_stress PROPERTY C_STANDARD 99)
        target_include_directories(test_rule_engine_executor_stress PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_rule_engine_executor_stress PRIVATE rule_engine_core)
        add_test(NAME test_rule_engine_executor_stress COMMAND test_rule_engine_executor_stress)
        set_tests_properties(test_rule_engine_executor_stress PROPERTIES TIMEOUT 20 LABELS hardening)
    else()
        message(STATUS "C11 executor stress target disabled; set RULE_ENGINE_ENABLE_C11_PARALLEL=ON when <threads.h> is available")
    endif()

    # test_math: only needs math.c (vec3/quat are inline in header)
    add_executable(test_math tests/test_math.c src/math/math.c)
    target_include_directories(test_math PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_math PRIVATE m)
    add_test(NAME test_math COMMAND test_math)

    # myui integration unit tests: key mapping, shared geometry, and the
    # window-manager event bridge used by BreakUI.
    add_executable(test_break_ui_input tests/test_break_ui_input.c
        src/ui/myui_break_input.c src/platform/platform_text.c)
    target_include_directories(test_break_ui_input PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    add_test(NAME test_break_ui_input COMMAND test_break_ui_input)

    add_executable(test_platform_text tests/test_platform_text.c
        src/platform/platform_text.c)
    target_include_directories(test_platform_text PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_platform_text COMMAND test_platform_text)

    add_executable(test_platform_config tests/test_platform_config.c
        src/platform/platform_config.c)
    target_include_directories(test_platform_config PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_platform_config COMMAND test_platform_config)

    add_executable(test_platform_memory tests/test_platform_memory.c
        src/platform/platform_memory.c)
    target_include_directories(test_platform_memory PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_platform_memory PRIVATE BREAK_PLATFORM_MEMORY_TESTING=1)
    add_test(NAME test_platform_memory COMMAND test_platform_memory)
    set_tests_properties(test_platform_memory PROPERTIES LABELS "headless;platform" TIMEOUT 60)

    foreach(_mobile_name IN ITEMS IOS ANDROID HARMONYOS QNX)
        string(TOLOWER "${_mobile_name}" _mobile_lower)
        add_executable(test_platform_mobile_layer_${_mobile_lower}
            tests/test_platform_mobile.c
            src/platform/window_mobile.c
            src/platform/input.c
            src/platform/input_extended.c
            src/platform/platform_config.c)
        target_include_directories(test_platform_mobile_layer_${_mobile_lower}
            PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_platform_mobile_layer_${_mobile_lower}
            PRIVATE ENGINE_PLATFORM_${_mobile_name}=1)
        target_link_libraries(test_platform_mobile_layer_${_mobile_lower} PRIVATE m)
        add_test(NAME test_platform_mobile_layer_${_mobile_lower}
            COMMAND test_platform_mobile_layer_${_mobile_lower})
    endforeach()

    add_executable(test_engine_mobile_host
        tests/test_engine_mobile_host.c
        src/engine.c
        src/core/frame_timer.c
        src/core/log.c
        src/platform/window_mobile.c
        src/platform/input.c
        src/platform/input_extended.c
        src/platform/platform_config.c)
    target_include_directories(test_engine_mobile_host PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_engine_mobile_host PRIVATE ENGINE_PLATFORM_IOS=1)
    target_link_libraries(test_engine_mobile_host PRIVATE m)
    add_test(NAME test_engine_mobile_host COMMAND test_engine_mobile_host)

    add_executable(test_platform_display_media tests/test_platform_display_media.c
        src/platform/platform_display_media.c)
    target_include_directories(test_platform_display_media PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_platform_display_media COMMAND test_platform_display_media)

    add_executable(test_engine_lifecycle tests/test_engine_lifecycle.c)
    target_include_directories(test_engine_lifecycle PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_engine_lifecycle PRIVATE engine m)
    engine_link_rhi_backend(test_engine_lifecycle)
    add_test(NAME test_engine_lifecycle COMMAND test_engine_lifecycle)

    add_executable(test_platform_null_safety tests/test_platform_null_safety.c)
    target_include_directories(test_platform_null_safety PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_platform_null_safety PRIVATE engine m)
    engine_link_rhi_backend(test_platform_null_safety)
    add_test(NAME test_platform_null_safety COMMAND test_platform_null_safety)

    # Header-only WSI lifecycle contract; intentionally headless and engine-free.
    add_executable(test_platform_wsi_lifecycle tests/test_platform_wsi_lifecycle.c)
    target_include_directories(test_platform_wsi_lifecycle PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_platform_wsi_lifecycle PRIVATE SIMULATE_WAYLAND=1)
    add_test(NAME test_platform_wsi_lifecycle COMMAND test_platform_wsi_lifecycle)
    set_tests_properties(test_platform_wsi_lifecycle PROPERTIES
        LABELS "headless;platform_contract")

    # Header-only Vulkan probe/negotiation pure functions (rhi_vk_probe.h);
    # intentionally headless and engine-free.
    add_executable(test_rhi_vk_probe tests/test_rhi_vk_probe.c)
    target_include_directories(test_rhi_vk_probe PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_rhi_vk_probe COMMAND test_rhi_vk_probe)
    set_tests_properties(test_rhi_vk_probe PROPERTIES
        LABELS "headless;platform_contract")

    # QNX P8 present recovery: header-only severity merge and readback wait
    # status (rhi_vk_present_recovery.h); headless and engine-free.
    add_executable(test_rhi_vk_present_recovery_logic
        tests/test_rhi_vk_present_recovery_logic.c)
    target_include_directories(test_rhi_vk_present_recovery_logic PRIVATE
        ${TEST_INCLUDE_DIRS})
    add_test(NAME test_rhi_vk_present_recovery_logic
        COMMAND test_rhi_vk_present_recovery_logic)
    set_tests_properties(test_rhi_vk_present_recovery_logic PROPERTIES
        LABELS "headless;platform_contract")

    if(ENGINE_PLATFORM STREQUAL "linux" AND ENGINE_ENABLE_WAYLAND)
        if(NOT ENGINE_VULKAN)
            add_executable(test_rhi_wayland_runtime tests/test_rhi_wayland_runtime.c)
            target_include_directories(test_rhi_wayland_runtime PRIVATE
                ${TEST_INCLUDE_DIRS} ${WAYLAND_INCLUDE_DIRS})
            target_link_libraries(test_rhi_wayland_runtime PRIVATE engine glad m
                ${WAYLAND_LIBRARIES})
            engine_link_rhi_backend(test_rhi_wayland_runtime)
            add_test(NAME test_rhi_wayland_runtime COMMAND test_rhi_wayland_runtime)
            set_tests_properties(test_rhi_wayland_runtime PROPERTIES
                LABELS "graphics;platform_runtime" SKIP_RETURN_CODE 77)
            if(ENGINE_USE_ASAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
                set_property(TEST test_rhi_wayland_runtime APPEND PROPERTY ENVIRONMENT
                    "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/core_app_gpu_lsan.supp:fast_unwind_on_malloc=0")
            endif()

            add_executable(test_mesh_gpu_gl tests/test_mesh_gpu_gl.c)
            target_include_directories(test_mesh_gpu_gl PRIVATE ${TEST_INCLUDE_DIRS})
            target_link_libraries(test_mesh_gpu_gl PRIVATE engine m)
            engine_link_rhi_backend(test_mesh_gpu_gl)
            add_test(NAME test_mesh_gpu_gl COMMAND test_mesh_gpu_gl)
            set_tests_properties(test_mesh_gpu_gl PROPERTIES
                LABELS "graphics;world" SKIP_RETURN_CODE 77)
        endif()

        set(world_gpu_variants)
        if(ENGINE_VULKAN)
            list(APPEND world_gpu_variants vulkan)
        endif()
        if(NOT ENGINE_VULKAN OR ENGINE_RHI_MULTI_BACKEND_ACTIVE)
            list(APPEND world_gpu_variants opengl)
        endif()
        foreach(world_gpu_variant IN LISTS world_gpu_variants)
            if(world_gpu_variant STREQUAL "vulkan")
                set(world_gpu_suffix vk)
                set(world_gpu_backend RHI_BACKEND_VULKAN)
            else()
                set(world_gpu_suffix gl)
                set(world_gpu_backend RHI_BACKEND_OPENGL)
            endif()
            set(world_gpu_target test_world_presentation_${world_gpu_suffix})
            add_executable(${world_gpu_target} tests/test_world_presentation_gpu.c)
            target_include_directories(${world_gpu_target} PRIVATE ${TEST_INCLUDE_DIRS})
            target_compile_definitions(${world_gpu_target} PRIVATE WORLD_GPU_BACKEND=${world_gpu_backend})
            if(world_gpu_variant STREQUAL "vulkan")
                target_compile_definitions(${world_gpu_target} PRIVATE ENGINE_VK_VALIDATION=1)
            endif()
            target_link_libraries(${world_gpu_target} PRIVATE engine m)
            engine_link_rhi_backend(${world_gpu_target})
            add_test(NAME ${world_gpu_target} COMMAND ${world_gpu_target})
            set_tests_properties(${world_gpu_target} PROPERTIES
                LABELS "graphics;world" SKIP_RETURN_CODE 77)
        endforeach()

        # Compose + MVI on the BreakUI frame path, one executable per backend
        # this build links; each uses rhi_device_create with that backend only.
        add_custom_target(test_mycompose_gpu)
        foreach(compose_gpu_variant IN LISTS world_gpu_variants)
            set(compose_gpu_target test_mycompose_gpu_${compose_gpu_variant})
            add_executable(${compose_gpu_target} tests/test_mycompose_gpu.cpp
                tests/test_mycompose_image.c
                src/editor/editor_i18n.c src/editor/editor_i18n_tables.c)
            target_include_directories(${compose_gpu_target} PRIVATE
                ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
            if(compose_gpu_variant STREQUAL "vulkan")
                target_compile_definitions(${compose_gpu_target} PRIVATE
                    MYCOMPOSE_GPU_VULKAN=1 MYCOMPOSE_GPU_BACKEND=1 ENGINE_VK_VALIDATION=1)
            else()
                target_compile_definitions(${compose_gpu_target} PRIVATE
                    MYCOMPOSE_GPU_VULKAN=0 MYCOMPOSE_GPU_BACKEND=0)
            endif()
            if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE)
                target_compile_definitions(${compose_gpu_target} PRIVATE
                    MYCOMPOSE_ALLOC_WRAP=1)
                target_link_options(${compose_gpu_target} PRIVATE
                    -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc)
            endif()
            target_link_libraries(${compose_gpu_target} PRIVATE
                mycompose_myui break_myui engine m)
            engine_link_rhi_backend(${compose_gpu_target})
            add_dependencies(test_mycompose_gpu ${compose_gpu_target})
            add_test(NAME ${compose_gpu_target} COMMAND ${compose_gpu_target}
                     WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
            set_tests_properties(${compose_gpu_target} PROPERTIES
                LABELS "graphics;compose;platform_runtime" SKIP_RETURN_CODE 77
                TIMEOUT 120
                ENVIRONMENT "BREAK_ASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR};BREAK_SHADER_DIR=${CMAKE_CURRENT_SOURCE_DIR};MYCOMPOSE_GPU_OUT_DIR=${CMAKE_CURRENT_BINARY_DIR}")
        endforeach()
    endif()

    if(ENGINE_PLATFORM STREQUAL "linux" AND ENGINE_ENABLE_WAYLAND)
        add_executable(test_platform_wayland_runtime tests/test_platform_wayland_runtime.c)
        target_include_directories(test_platform_wayland_runtime PRIVATE
            ${TEST_INCLUDE_DIRS} ${WAYLAND_INCLUDE_DIRS})
        target_link_libraries(test_platform_wayland_runtime PRIVATE engine m
            ${WAYLAND_LIBRARIES})
        engine_link_rhi_backend(test_platform_wayland_runtime)
        add_test(NAME test_platform_wayland_runtime
            COMMAND test_platform_wayland_runtime)
        set_tests_properties(test_platform_wayland_runtime PROPERTIES
            LABELS platform_runtime SKIP_RETURN_CODE 77)
    endif()

    if(ENGINE_PLATFORM STREQUAL "windows")
    add_executable(test_platform_win32_runtime tests/test_platform_win32_runtime.c)
    target_include_directories(test_platform_win32_runtime PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_platform_win32_runtime PRIVATE engine m)
    engine_link_rhi_backend(test_platform_win32_runtime)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        target_compile_options(test_platform_win32_runtime PRIVATE
            -Wno-missing-field-initializers)
    endif()
        add_test(NAME test_platform_win32_runtime COMMAND test_platform_win32_runtime)
        set_tests_properties(test_platform_win32_runtime PROPERTIES LABELS platform_runtime)
    endif()

    if(ENGINE_PLATFORM STREQUAL "macos")
        add_executable(test_platform_cocoa_runtime tests/test_platform_cocoa_runtime.c)
        # Objective-C so the FS4 fullscreen test can inspect the NSWindow
        # (styleMask / frame / level); same flags as window_cocoa.m.
        set_source_files_properties(tests/test_platform_cocoa_runtime.c PROPERTIES
            LANGUAGE OBJC
            COMPILE_OPTIONS "-Wno-error;-Wno-pedantic;-fno-objc-arc")
        target_include_directories(test_platform_cocoa_runtime PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_platform_cocoa_runtime PRIVATE engine m
            "-framework Cocoa")
        engine_link_rhi_backend(test_platform_cocoa_runtime)
        add_test(NAME test_platform_cocoa_runtime COMMAND test_platform_cocoa_runtime)
        set_tests_properties(test_platform_cocoa_runtime PROPERTIES LABELS platform_runtime)
    endif()

    add_executable(test_imgui_compat tests/test_imgui_compat.c
        src/ui/imgui_stubs.c
        src/myui/myr/my_vgcanvas_break_rhi.c)
    target_include_directories(test_imgui_compat PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_imgui_compat PRIVATE myui_core engine m)
    target_compile_definitions(test_imgui_compat PRIVATE
        BREAK_TEST_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    engine_link_rhi_backend(test_imgui_compat)
    add_test(NAME test_imgui_compat COMMAND test_imgui_compat)

    add_executable(test_myui_break_rhi_clip tests/test_myui_break_rhi_clip.c
        src/myui/myr/my_vgcanvas_break_rhi.c)
    target_include_directories(test_myui_break_rhi_clip PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_break_rhi_clip PRIVATE myui_core engine m)
    engine_link_rhi_backend(test_myui_break_rhi_clip)
    add_test(NAME test_myui_break_rhi_clip COMMAND test_myui_break_rhi_clip
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(test_myui_break_rhi_clip PROPERTIES
        LABELS "graphics;platform_runtime" SKIP_RETURN_CODE 77 TIMEOUT 60)

    # D3D12 alpha blend mapping is testable without Windows SDK headers;
    # this is a platform contract, not a real-device rendering test.
    add_executable(test_rhi_d3d12_blend tests/test_rhi_d3d12_blend.c)
    target_include_directories(test_rhi_d3d12_blend PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_rhi_d3d12_blend COMMAND test_rhi_d3d12_blend)
    set_tests_properties(test_rhi_d3d12_blend PROPERTIES LABELS "headless;platform_contract")

    # The CPU-composited font image and direct glyph quads on a real device.
    add_executable(test_font_gpu tests/test_font_gpu.c src/myui/myr/my_vgcanvas_break_rhi.c
        src/ui/font_gpu.c src/ui/font_raster.c src/ui/font_cache_myui.c src/ui/font_cache.c src/ui/font_draw.c
        src/ui/font_layout.c)
    target_include_directories(test_font_gpu PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_font_gpu PRIVATE myui_core engine m)
    engine_link_rhi_backend(test_font_gpu)
    add_test(NAME test_font_gpu COMMAND test_font_gpu
             WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    set_tests_properties(test_font_gpu PROPERTIES
        LABELS "graphics;platform_runtime" SKIP_RETURN_CODE 77 TIMEOUT 60)

    add_executable(test_break_ui_damage tests/test_break_ui_damage.c
        src/ui/myui_break_damage.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_break_ui_damage PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_break_ui_damage PRIVATE myui_core m)
    add_test(NAME test_break_ui_damage COMMAND test_break_ui_damage)

    if(MYUI_PAL STREQUAL "wayland")
    add_executable(test_mypal_wayland tests/test_mypal_wayland.c)
    target_include_directories(test_mypal_wayland PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_mypal_wayland PRIVATE myui_core m
        ${ENGINE_PAL_WL_LIBRARIES} Threads::Threads)
    add_test(NAME test_mypal_wayland COMMAND test_mypal_wayland)
    set_tests_properties(test_mypal_wayland PROPERTIES
        LABELS "graphics;platform_runtime" SKIP_RETURN_CODE 77)
endif()

    add_executable(test_myui_vggeometry tests/test_myui_vggeometry.c)
    target_include_directories(test_myui_vggeometry PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_vggeometry PRIVATE myui_core m)
    add_test(NAME test_myui_vggeometry COMMAND test_myui_vggeometry)

    add_executable(test_myui_widget_paint tests/test_myui_widget_paint.c)
    target_include_directories(test_myui_widget_paint PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_widget_paint PRIVATE myui_core m)
    add_test(NAME test_myui_widget_paint COMMAND test_myui_widget_paint)

    add_executable(test_myui_window_manager tests/test_myui_window_manager.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_myui_window_manager PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_window_manager PRIVATE myui_core m)
    add_test(NAME test_myui_window_manager COMMAND test_myui_window_manager)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        add_executable(test_myui_timer_pending tests/test_myui_timer_pending.c)
        target_include_directories(test_myui_timer_pending PRIVATE
            ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
        target_link_libraries(test_myui_timer_pending PRIVATE myui_core m)
        target_link_options(test_myui_timer_pending PRIVATE
            "-Wl,--wrap=my_darray_remove_at")
        add_test(NAME test_myui_timer_pending COMMAND test_myui_timer_pending)
    endif()

    add_executable(test_myui_timer_stress tests/test_myui_timer_stress.c)
    target_include_directories(test_myui_timer_stress PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_timer_stress PRIVATE myui_core m)
    add_test(NAME test_myui_timer_stress COMMAND test_myui_timer_stress)

    add_executable(test_myui_break_pal tests/test_myui_break_pal.c
        src/myui/mypal/break/my_pal_break.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_myui_break_pal PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_break_pal PRIVATE myui_core engine m
        Threads::Threads)
    engine_link_rhi_backend(test_myui_break_pal)
    add_test(NAME test_myui_break_pal COMMAND test_myui_break_pal)

    add_executable(test_myui_font tests/test_myui_font.c)
    target_include_directories(test_myui_font PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_font PRIVATE myui_core m Threads::Threads)
    target_compile_definitions(test_myui_font PRIVATE
        BREAK_TEST_EDITOR_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/JetBrainsMono-Regular.ttf"
        BREAK_TEST_EDITOR_CJK_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/NotoSansSC-VF.ttf")
    add_test(NAME test_myui_font COMMAND test_myui_font)

    add_executable(test_myui_chart tests/test_myui_chart.c)
    target_include_directories(test_myui_chart PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_chart PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_chart COMMAND test_myui_chart)

    add_executable(test_myui_chart_group tests/test_myui_chart_group.c)
    target_include_directories(test_myui_chart_group PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_chart_group PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_chart_group COMMAND test_myui_chart_group)

    add_executable(test_myui_edit tests/test_myui_edit.c)
    target_include_directories(test_myui_edit PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_edit PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_edit COMMAND test_myui_edit)

    add_executable(test_mycompose_widget_primitives
        tests/test_mycompose_widget_primitives.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_mycompose_widget_primitives PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_mycompose_widget_primitives PRIVATE
        myui_core m Threads::Threads)
    add_test(NAME test_mycompose_widget_primitives
        COMMAND test_mycompose_widget_primitives)
    set_tests_properties(test_mycompose_widget_primitives PROPERTIES
        LABELS "headless;compose")

    add_executable(test_myui_echart_option tests/test_myui_echart_option.c)
    target_include_directories(test_myui_echart_option PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_echart_option PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart_option COMMAND test_myui_echart_option)
    add_executable(test_myui_echart_option_json tests/test_myui_echart_option_json.c)
    target_include_directories(test_myui_echart_option_json PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(test_myui_echart_option_json PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart_option_json COMMAND test_myui_echart_option_json)
    add_executable(test_myui_echart tests/test_myui_echart.c)
    target_include_directories(test_myui_echart PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_echart PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart COMMAND test_myui_echart)
    add_executable(test_myui_echart_event tests/test_myui_echart_event.c)
    target_include_directories(test_myui_echart_event PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_echart_event PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart_event COMMAND test_myui_echart_event)
    add_executable(test_myui_echart_animation tests/test_myui_echart_animation.c)
    target_include_directories(test_myui_echart_animation PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_echart_animation PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart_animation COMMAND test_myui_echart_animation)
    add_executable(test_myui_echart_adapter tests/test_myui_echart_adapter.c)
    target_include_directories(test_myui_echart_adapter PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_echart_adapter PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart_adapter COMMAND test_myui_echart_adapter)
    add_executable(test_myui_echart_mvvm tests/test_myui_echart_mvvm.c
        src/myui/myui/echarts/my_echart_mvvm.c)
    target_include_directories(test_myui_echart_mvvm PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_echart_mvvm PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_echart_mvvm COMMAND test_myui_echart_mvvm)

    add_executable(test_font_shader_contract tests/test_font_shader_contract.c)
    target_include_directories(test_font_shader_contract PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_font_shader_contract PRIVATE
        TEST_SOURCE_ROOT="${ENGINE_TEST_SOURCE_ROOT}")
    add_test(NAME test_font_shader_contract COMMAND test_font_shader_contract)

    add_executable(test_myui_mvvm tests/test_myui_mvvm.c
        src/myui/mypal/dummy/my_pal_dummy.c)
    target_include_directories(test_myui_mvvm PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_mvvm PRIVATE myui_core m)
    add_test(NAME test_myui_mvvm COMMAND test_myui_mvvm)

    add_executable(test_myui_vgcanvas_backend
        tests/test_myui_vgcanvas_backend.c)
    target_include_directories(test_myui_vgcanvas_backend PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_vgcanvas_backend PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_myui_vgcanvas_backend COMMAND test_myui_vgcanvas_backend)

    if(ENGINE_USE_ASAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND MYUI_VULKAN_ENABLED)
        # Keep NVIDIA's unloaded ICDs named for the test-local default
        # suppressions in test_vulkan_lsan.h; all other tests/options stay intact.
        set_tests_properties(test_myui_window_manager test_myui_vgcanvas_backend
            PROPERTIES ENVIRONMENT "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
    endif()

    add_executable(test_myui_window_vk_lcd tests/test_myui_window_vk_lcd.c)
    target_include_directories(test_myui_window_vk_lcd PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_myui_window_vk_lcd PRIVATE myui_core m)
    add_test(NAME test_myui_window_vk_lcd COMMAND test_myui_window_vk_lcd)
    set_tests_properties(test_myui_window_vk_lcd PROPERTIES
        LABELS "headless;myui_screen")

    # Screen PAL software cursor (P9a): pure shape/clip/composite module.
    if(NOT WIN32)
        add_executable(test_screen_cursor tests/test_screen_cursor.c
            src/myui/mypal/screen/my_pal_screen_cursor.c)
        target_include_directories(test_screen_cursor PRIVATE
            ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
        add_test(NAME test_screen_cursor COMMAND test_screen_cursor)
        set_tests_properties(test_screen_cursor PROPERTIES
            LABELS "headless;myui_screen")
    endif()

    # Screen clipboard/IME test IPC (P9b): POSIX Unix-socket test service,
    # never part of the PAL, so it registers independent of MYUI_PAL. qcc
    # reports compiler ID QCC.
    if(NOT WIN32 AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|QCC")
        add_executable(test_mypal_screen_ipc tests/test_mypal_screen_ipc.c
            src/myui/mypal/screen/my_pal_screen_ipc.c src/myui/myc/my_mem.c)
        target_include_directories(test_mypal_screen_ipc PRIVATE
            ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
        target_link_libraries(test_mypal_screen_ipc PRIVATE Threads::Threads)
        if(ENGINE_PLATFORM STREQUAL "qnx" AND ENGINE_HAVE_LIBSOCKET)
            target_link_libraries(test_mypal_screen_ipc PRIVATE socket)
        endif()
        add_test(NAME test_mypal_screen_ipc COMMAND test_mypal_screen_ipc)
        # The spawn case runs alone so TSan builds can report a real SKIP.
        add_test(NAME test_mypal_screen_ipc_spawn
            COMMAND test_mypal_screen_ipc --spawn)
        set_tests_properties(test_mypal_screen_ipc test_mypal_screen_ipc_spawn
            PROPERTIES LABELS "headless;platform_contract;myui_screen"
            TIMEOUT 120 SKIP_RETURN_CODE 77)
    endif()

    # myui QNX Screen PAL (P7). Real-service builds (MYUI_PAL=screen, QNX only)
    # link libscreen; every other host compiles the real my_pal_screen.c
    # against the fake Screen service in tests/fake_qnx_screen_pal.
    set(MYUI_SCREEN_PAL_TESTS
        runtime failures concurrency present e2e stability cursor
        vulkan_fallback)
    # Only runtime and e2e exercise the real libscreen; the other suites
    # include tests/fake_qnx_screen_pal/fake_screen_pal.h and drive the fake
    # service through its hooks, so they cannot compile against a real SDP.
    # The real-service build (MYUI_PAL=screen, QNX only) registers just these.
    set(MYUI_SCREEN_PAL_REAL_TESTS runtime e2e)
    if(MYUI_PAL STREQUAL "screen")
        foreach(_screen_pal_case IN LISTS MYUI_SCREEN_PAL_REAL_TESTS)
            if(_screen_pal_case STREQUAL "e2e")
                set(_screen_pal_name test_myui_screen_e2e)
            else()
                set(_screen_pal_name test_mypal_screen_${_screen_pal_case})
            endif()
            add_executable(${_screen_pal_name} tests/${_screen_pal_name}.c)
            target_include_directories(${_screen_pal_name} PRIVATE
                ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
                ${CMAKE_CURRENT_SOURCE_DIR}/tests)
            target_compile_definitions(${_screen_pal_name} PRIVATE
                MYUI_SCREEN_PAL_REAL_SERVICE=1)
            target_link_libraries(${_screen_pal_name} PRIVATE myui_core m
                Threads::Threads)
            add_test(NAME ${_screen_pal_name} COMMAND ${_screen_pal_name})
            set_tests_properties(${_screen_pal_name} PROPERTIES
                LABELS "graphics;platform_runtime;myui_screen"
                SKIP_RETURN_CODE 77 TIMEOUT 120)
        endforeach()
    elseif(NOT ENGINE_PLATFORM STREQUAL "qnx" AND
           CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT WIN32)
        # The sim dispatcher (screen_sim_pal.c) hardcodes the Screen port, so
        # the sim never inherits myui_core's PUBLIC MYUI_PAL_* define and never
        # dispatches my_pal_create() to the wrong port on the wayland/cocoa
        # lanes. The shared my_pal.c and my_pal_dummy.c are deliberately NOT
        # compiled here: that keeps the PAL selection out of this archive and
        # avoids duplicate my_pal_create / my_pal_dummy_* symbols.
        add_library(myui_screen_pal_sim STATIC
            tests/fake_qnx_screen_pal/screen_sim_pal.c
            src/myui/mypal/screen/my_pal_screen.c
            src/myui/mypal/screen/my_pal_screen_cursor.c
            src/platform/time.c
            tests/fake_qnx_screen_pal/fake_screen_pal.c)
        target_include_directories(myui_screen_pal_sim PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_qnx_screen_pal
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
        target_compile_definitions(myui_screen_pal_sim PUBLIC
            MYUI_PAL_SCREEN=1 PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(myui_screen_pal_sim PUBLIC myui_core
            Threads::Threads)
        foreach(_screen_pal_case IN LISTS MYUI_SCREEN_PAL_TESTS)
            if(_screen_pal_case STREQUAL "e2e")
                set(_screen_pal_name test_myui_screen_e2e_sim)
                set(_screen_pal_src tests/test_myui_screen_e2e.c)
            else()
                set(_screen_pal_name test_mypal_screen_${_screen_pal_case}_sim)
                set(_screen_pal_src
                    tests/test_mypal_screen_${_screen_pal_case}.c)
            endif()
            if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${_screen_pal_src})
                continue()
            endif()
            add_executable(${_screen_pal_name} ${_screen_pal_src})
            target_include_directories(${_screen_pal_name} PRIVATE
                ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/tests)
            target_compile_definitions(${_screen_pal_name} PRIVATE
                _POSIX_C_SOURCE=200809L)
            target_link_libraries(${_screen_pal_name} PRIVATE
                myui_screen_pal_sim m)
            add_test(NAME ${_screen_pal_name} COMMAND ${_screen_pal_name})
            set_tests_properties(${_screen_pal_name} PROPERTIES
                LABELS "headless;platform_contract;myui_screen"
                TIMEOUT 120)
        endforeach()
        # Hides the ICDs and skips (77) where the loader still finds one or
        # MoltenVK cannot be probed safely.
        set_tests_properties(test_mypal_screen_vulkan_fallback_sim PROPERTIES
            SKIP_RETURN_CODE 77)
        # Real Vulkan offscreen canvas -> Screen lcd (P9c): needs a device,
        # so it carries the graphics label and skips (77) without one.
        if(MYUI_VULKAN_ENABLED)
            add_executable(test_mypal_screen_vulkan_sim
                tests/test_mypal_screen_vulkan.c
                src/myui/mypal/dummy/my_pal_dummy.c)
            target_include_directories(test_mypal_screen_vulkan_sim PRIVATE
                ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/tests)
            target_compile_definitions(test_mypal_screen_vulkan_sim PRIVATE
                _POSIX_C_SOURCE=200809L)
            target_link_libraries(test_mypal_screen_vulkan_sim PRIVATE
                myui_screen_pal_sim m)
            add_test(NAME test_mypal_screen_vulkan_sim
                COMMAND test_mypal_screen_vulkan_sim)
            set_tests_properties(test_mypal_screen_vulkan_sim PROPERTIES
                LABELS "graphics;platform_runtime;myui_screen"
                SKIP_RETURN_CODE 77 TIMEOUT 120)
            if(ENGINE_USE_ASAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
                set_tests_properties(test_mypal_screen_vulkan_sim
                    test_mypal_screen_vulkan_fallback_sim PROPERTIES
                    ENVIRONMENT "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
            endif()
        endif()
    endif()

    # Win32 headless contract for the desktop GL WGL pointer resolution.
    if(ENGINE_PLATFORM STREQUAL "windows")
        add_executable(test_myui_gl_desktop_win32
            tests/test_myui_gl_desktop_win32.c)
        target_include_directories(test_myui_gl_desktop_win32 PRIVATE
            ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
        )
        target_link_libraries(test_myui_gl_desktop_win32 PRIVATE myui_core m)
        add_test(NAME test_myui_gl_desktop_win32
            COMMAND test_myui_gl_desktop_win32)

        # Real WGL context end-to-end smoke; needs a GL ICD, so headless
        # CI excludes it via the graphics label (test_vulkan precedent).
        add_executable(test_myui_gl_desktop_runtime
            tests/test_myui_gl_desktop_runtime.c)
        target_include_directories(test_myui_gl_desktop_runtime PRIVATE
            ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
        )
        target_link_libraries(test_myui_gl_desktop_runtime PRIVATE myui_core m)
        add_test(NAME test_myui_gl_desktop_runtime
            COMMAND test_myui_gl_desktop_runtime)
        set_tests_properties(test_myui_gl_desktop_runtime PROPERTIES
            LABELS graphics)
    endif()

    add_executable(test_rhi_rollout_log tests/test_rhi_rollout_log.c
        src/rhi/rhi_rollout.c src/core/log.c)
    target_include_directories(test_rhi_rollout_log PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_rhi_rollout_log COMMAND test_rhi_rollout_log)
    set_tests_properties(test_rhi_rollout_log PROPERTIES LABELS "headless;platform_contract")

    add_executable(test_rhi_dispatch tests/test_rhi_dispatch.c
        src/rhi/dispatch/rhi_dispatch.c)
    target_include_directories(test_rhi_dispatch PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_rhi_dispatch PRIVATE
        TEST_RHI_DISPATCH_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/dispatch/rhi_dispatch.c")
    add_test(NAME test_rhi_dispatch COMMAND test_rhi_dispatch)
    set_tests_properties(test_rhi_dispatch PROPERTIES LABELS "headless;platform_contract")
    add_executable(test_rhi_runtime_select tests/test_rhi_runtime_select.c
        src/rhi/rhi_runtime.c src/rhi/dispatch/rhi_dispatch.c
        src/rhi/rhi_rollout.c)
    target_include_directories(test_rhi_runtime_select PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_rhi_runtime_select PRIVATE
        ENGINE_RHI_ROLLOUT_CONFIG_VERSION=0 BREAK_RHI_RUNTIME_TESTING=1)
    add_test(NAME test_rhi_runtime_select COMMAND test_rhi_runtime_select)
    set_tests_properties(test_rhi_runtime_select PROPERTIES LABELS "headless;platform_contract")
    # Symbol shape of the linked app: forwarders + namespaced backends in the
    # runtime-fallback build, plain single backend otherwise.
    if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        set(_rhi_multi_flag ON)
    else()
        set(_rhi_multi_flag OFF)
    endif()
    # Resolve nm before the first gated registration; a fresh MSVC configure
    # otherwise omits contracts until a later configure reuses the cache.
    if(NOT CMAKE_NM)
        find_program(CMAKE_NM NAMES nm llvm-nm)
    endif()
    # COFF executables linked by lld-link / link.exe carry no symbol table
    # (debug info is CodeView), so the nm gate only applies off Windows or to
    # GNU ld (MinGW) images.
    if(CMAKE_NM AND (NOT WIN32 OR MINGW) AND
       (ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "vulkan" OR
        ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "opengl"))
        add_test(NAME test_rhi_multi_backend_symbols
            COMMAND ${CMAKE_COMMAND}
                -DNM=${CMAKE_NM} -DAPP=$<TARGET_FILE:engine_demo>
                -DAPI_LIST=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/dispatch/rhi_backend_api.txt
                -DMULTI=${_rhi_multi_flag}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_multi_backend_symbols.cmake)
        set_tests_properties(test_rhi_multi_backend_symbols PROPERTIES
            LABELS "headless;platform_contract")
    endif()
    add_test(NAME test_rhi_dispatch_contract
        COMMAND ${CMAKE_COMMAND}
            -DRHI_DISPATCH_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/dispatch
            -DRHI_API_LIST=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/dispatch/rhi_backend_api.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_dispatch_contract.cmake)
    set_tests_properties(test_rhi_dispatch_contract PROPERTIES LABELS "headless;platform_contract")

    add_test(NAME test_rhi_rollout_config_contract
        COMMAND ${CMAKE_COMMAND}
            -DROLLOUT_JSON=${CMAKE_CURRENT_SOURCE_DIR}/assets/rhi_backend_rollout.json
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_rollout_config_contract.cmake)
    set_tests_properties(test_rhi_rollout_config_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_rhi_rollback_runbook_contract
        COMMAND ${CMAKE_COMMAND}
            -DRUNBOOK=${CMAKE_CURRENT_SOURCE_DIR}/../docs/rhi_rollback_runbook.md
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_rollback_runbook_contract.cmake)
    set_tests_properties(test_rhi_rollback_runbook_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_rhi_opengl_compat_fallback_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DRHI_C=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi.c
            -DROLLOUT_C=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_rollout.c
            -DROLLOUT_JSON=${CMAKE_CURRENT_SOURCE_DIR}/assets/rhi_backend_rollout.json
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_opengl_compat_fallback_contract.cmake)
    set_tests_properties(test_rhi_opengl_compat_fallback_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_no_hidden_gl_fallback
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DWHITELIST=${CMAKE_CURRENT_SOURCE_DIR}/tests/gl_fallback_whitelist.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_no_hidden_gl_fallback.cmake)
    set_tests_properties(test_no_hidden_gl_fallback PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_cocoa_explorer_present_contract COMMAND ${CMAKE_COMMAND}
        -DCOCOA_EXPLORER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tools/ex_platform_macos.m
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cocoa_explorer_present_contract.cmake)
    set_tests_properties(test_cocoa_explorer_present_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_cocoa_explorer_present_contract_selftest COMMAND ${CMAKE_COMMAND}
        -DCONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cocoa_explorer_present_contract.cmake
        -DCOCOA_EXPLORER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tools/ex_platform_macos.m
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cocoa_explorer_present_contract_selftest.cmake)
    set_tests_properties(test_cocoa_explorer_present_contract_selftest PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_no_hidden_gl_fallback_contract COMMAND ${CMAKE_COMMAND}
        -DSCANNER=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_no_hidden_gl_fallback.cmake
        -DWHITELIST=${CMAKE_CURRENT_SOURCE_DIR}/tests/gl_fallback_whitelist.txt
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/no-hidden-gl-contract
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_no_hidden_gl_fallback_contract.cmake)
    set_tests_properties(test_no_hidden_gl_fallback_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_executable(test_rhi_capabilities tests/test_rhi_capabilities.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_RHI_TEST=1)
    target_include_directories(test_rhi_capabilities PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_PLATFORM_MACOS=1)
        target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_VULKAN=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_include_directories(test_rhi_capabilities PRIVATE
            ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        if(ENGINE_ENABLE_WAYLAND)
            target_compile_definitions(test_rhi_capabilities PRIVATE
                ENGINE_PLATFORM_WAYLAND=1)
        endif()
        if(ENGINE_VULKAN)
            target_compile_definitions(test_rhi_capabilities PRIVATE ENGINE_VULKAN=1)
        endif()
    endif()
    target_link_libraries(test_rhi_capabilities PRIVATE engine_rhi_headless m)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(test_rhi_capabilities PRIVATE
            -ffunction-sections -fdata-sections)
    endif()
    if(NOT APPLE AND NOT (WIN32 AND (MSVC OR CMAKE_C_COMPILER_ID MATCHES "Clang")))
        # macOS ld has no --gc-sections; dead-code stripping is the default.
        target_link_options(test_rhi_capabilities PRIVATE -Wl,--gc-sections)
    endif()
    add_test(NAME test_rhi_capabilities COMMAND test_rhi_capabilities)
    set_tests_properties(test_rhi_capabilities PROPERTIES
        LABELS "headless;platform_contract")

    add_executable(test_rhi_oracle tests/test_rhi_oracle.c tests/rhi_oracle.c
        src/core/log.c src/platform/platform_fs.c)
    target_include_directories(test_rhi_oracle PRIVATE ${TEST_INCLUDE_DIRS})
    # rhi_oracle_capture_presented references rhi_screenshot; the headless
    # backend resolves it (same pattern as the RHI contract tests above).
    target_link_libraries(test_rhi_oracle PRIVATE engine_rhi_headless m)
    add_test(NAME test_rhi_oracle COMMAND test_rhi_oracle)

    # OpenGL is kept as the reference backend for rendering comparison: pins
    # VK golden ~= GL golden. Pure CPU over the committed PPMs.
    add_executable(test_rhi_golden_parity tests/test_rhi_golden_parity.c)
    add_test(NAME test_rhi_golden_parity
        COMMAND test_rhi_golden_parity ${CMAKE_CURRENT_SOURCE_DIR}/tests/golden)
    set_tests_properties(test_rhi_golden_parity PROPERTIES
        LABELS "headless;platform_contract")

    add_executable(test_rhi_fault_injection tests/test_rhi_fault_injection.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_RHI_TEST=1)
    target_include_directories(test_rhi_fault_injection PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_PLATFORM_MACOS=1)
        target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_VULKAN=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_include_directories(test_rhi_fault_injection PRIVATE
            ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        if(ENGINE_ENABLE_WAYLAND)
            target_compile_definitions(test_rhi_fault_injection PRIVATE
                ENGINE_PLATFORM_WAYLAND=1)
        endif()
        if(ENGINE_VULKAN)
            target_compile_definitions(test_rhi_fault_injection PRIVATE ENGINE_VULKAN=1)
        endif()
    endif()
    target_link_libraries(test_rhi_fault_injection PRIVATE engine_rhi_headless m)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(test_rhi_fault_injection PRIVATE
            -ffunction-sections -fdata-sections)
    endif()
    if(NOT APPLE AND NOT (WIN32 AND (MSVC OR CMAKE_C_COMPILER_ID MATCHES "Clang")))
        # macOS ld has no --gc-sections; dead-code stripping is the default.
        target_link_options(test_rhi_fault_injection PRIVATE -Wl,--gc-sections)
    endif()
    add_test(NAME test_rhi_fault_injection COMMAND test_rhi_fault_injection)
    set_tests_properties(test_rhi_fault_injection PROPERTIES
        LABELS "headless;platform_contract")

    if(ENGINE_VULKAN)
        # Test-only failure seams are compiled only into this Vulkan backend
        # variant (plain single-backend shape, no namespace), so the shipped
        # engine_rhi_vulkan never carries them.
        add_library(engine_rhi_vulkan_alloc_fault STATIC EXCLUDE_FROM_ALL
            src/rhi/rhi_vk.c)
        target_include_directories(engine_rhi_vulkan_alloc_fault PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external)
        if(SHADERC_INCLUDE_DIR)
            target_include_directories(engine_rhi_vulkan_alloc_fault PRIVATE
                ${SHADERC_INCLUDE_DIR})
        endif()
        target_compile_definitions(engine_rhi_vulkan_alloc_fault
            PRIVATE ENGINE_VULKAN=1 PUBLIC BREAK_RHI_VK_TESTING=1)
        target_link_libraries(engine_rhi_vulkan_alloc_fault PUBLIC engine
            PRIVATE Vulkan::Vulkan ${SHADERC_LIB})
        add_executable(test_rhi_vk_alloc_fault tests/test_rhi_vk_alloc_fault.c)
        target_include_directories(test_rhi_vk_alloc_fault PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_rhi_vk_alloc_fault PRIVATE ENGINE_VULKAN=1)
        target_link_libraries(test_rhi_vk_alloc_fault PRIVATE
            engine_rhi_vulkan_alloc_fault engine m)
        add_test(NAME test_rhi_vk_alloc_fault COMMAND test_rhi_vk_alloc_fault)
        set_tests_properties(test_rhi_vk_alloc_fault PROPERTIES
            LABELS graphics SKIP_RETURN_CODE 77 TIMEOUT 60)
        add_executable(test_rhi_vk_device_lost tests/test_rhi_vk_device_lost.c)
        target_include_directories(test_rhi_vk_device_lost PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_rhi_vk_device_lost PRIVATE ENGINE_VULKAN=1)
        target_link_libraries(test_rhi_vk_device_lost PRIVATE
            engine_rhi_vulkan_alloc_fault engine m Vulkan::Vulkan)
        add_test(NAME test_rhi_vk_device_lost COMMAND test_rhi_vk_device_lost)
        set_tests_properties(test_rhi_vk_device_lost PROPERTIES
            LABELS graphics SKIP_RETURN_CODE 77 TIMEOUT 60)
        # Plan C Task 11: golden dump of VK push-constant uniform byte
        # offsets (pasted into test_rhi_metal_resources.c).
        add_executable(test_rhi_push_offset_dump
            tests/test_rhi_push_offset_dump.c)
        target_include_directories(test_rhi_push_offset_dump PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_rhi_push_offset_dump PRIVATE engine m)
        engine_link_rhi_backend(test_rhi_push_offset_dump)
        add_test(NAME test_rhi_push_offset_dump
            COMMAND test_rhi_push_offset_dump)
        set_tests_properties(test_rhi_push_offset_dump PROPERTIES
            LABELS graphics SKIP_RETURN_CODE 77 TIMEOUT 60)
    endif()

    add_executable(test_rhi_wsi_attach tests/test_rhi_wsi_attach.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_RHI_TEST=1)
    target_include_directories(test_rhi_wsi_attach PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_PLATFORM_MACOS=1)
        target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_VULKAN=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_include_directories(test_rhi_wsi_attach PRIVATE
            ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        if(ENGINE_ENABLE_WAYLAND)
            target_compile_definitions(test_rhi_wsi_attach PRIVATE
                ENGINE_PLATFORM_WAYLAND=1)
        endif()
        if(ENGINE_VULKAN)
            target_compile_definitions(test_rhi_wsi_attach PRIVATE ENGINE_VULKAN=1)
        endif()
    endif()
    target_link_libraries(test_rhi_wsi_attach PRIVATE engine_rhi_headless m)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(test_rhi_wsi_attach PRIVATE
            -ffunction-sections -fdata-sections)
    endif()
    if(NOT APPLE AND NOT (WIN32 AND (MSVC OR CMAKE_C_COMPILER_ID MATCHES "Clang")))
        target_link_options(test_rhi_wsi_attach PRIVATE -Wl,--gc-sections)
    endif()
    add_test(NAME test_rhi_wsi_attach COMMAND test_rhi_wsi_attach)
    set_tests_properties(test_rhi_wsi_attach PROPERTIES
        LABELS "headless;platform_contract")

    add_executable(test_rhi_error_contract tests/test_rhi_error_contract.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_RHI_TEST=1)
    target_include_directories(test_rhi_error_contract PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_PLATFORM_MACOS=1)
        target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_VULKAN=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_include_directories(test_rhi_error_contract PRIVATE
            ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        if(ENGINE_ENABLE_WAYLAND)
            target_compile_definitions(test_rhi_error_contract PRIVATE
                ENGINE_PLATFORM_WAYLAND=1)
        endif()
        if(ENGINE_VULKAN)
            target_compile_definitions(test_rhi_error_contract PRIVATE ENGINE_VULKAN=1)
        endif()
    endif()
    target_link_libraries(test_rhi_error_contract PRIVATE engine_rhi_headless m)
    add_test(NAME test_rhi_error_contract COMMAND test_rhi_error_contract)
    set_tests_properties(test_rhi_error_contract PROPERTIES
        LABELS "headless;platform_contract")

    add_executable(test_rhi_frame_lifecycle_contract
        tests/test_rhi_frame_lifecycle_contract.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_compile_definitions(test_rhi_frame_lifecycle_contract
        PRIVATE ENGINE_RHI_TEST=1)
    target_include_directories(test_rhi_frame_lifecycle_contract
        PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rhi_frame_lifecycle_contract
            PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rhi_frame_lifecycle_contract
            PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rhi_frame_lifecycle_contract
            PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rhi_frame_lifecycle_contract
            PRIVATE ENGINE_PLATFORM_MACOS=1 ENGINE_VULKAN=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_include_directories(test_rhi_frame_lifecycle_contract PRIVATE
            ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        if(ENGINE_ENABLE_WAYLAND)
            target_compile_definitions(test_rhi_frame_lifecycle_contract
                PRIVATE ENGINE_PLATFORM_WAYLAND=1)
        endif()
        if(ENGINE_VULKAN)
            target_compile_definitions(test_rhi_frame_lifecycle_contract
                PRIVATE ENGINE_VULKAN=1)
        endif()
    endif()
    target_link_libraries(test_rhi_frame_lifecycle_contract PRIVATE engine_rhi_headless m)
    add_test(NAME test_rhi_frame_lifecycle_contract
        COMMAND test_rhi_frame_lifecycle_contract)
    set_tests_properties(test_rhi_frame_lifecycle_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_executable(test_rhi_native tests/test_rhi_native.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_include_directories(test_rhi_native PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_rhi_native PRIVATE ENGINE_RHI_TEST=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rhi_native PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rhi_native PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rhi_native PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rhi_native PRIVATE ENGINE_PLATFORM_MACOS=1 ENGINE_VULKAN=1)
    endif()
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_include_directories(test_rhi_native PRIVATE
            ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        if(ENGINE_ENABLE_WAYLAND)
            target_compile_definitions(test_rhi_native PRIVATE
                ENGINE_PLATFORM_WAYLAND=1)
        endif()
        if(ENGINE_VULKAN)
            target_compile_definitions(test_rhi_native PRIVATE ENGINE_VULKAN=1)
        endif()
    endif()
    target_link_libraries(test_rhi_native PRIVATE engine_rhi_headless m)
    add_test(NAME test_rhi_native COMMAND test_rhi_native)
    set_tests_properties(test_rhi_native PROPERTIES
        LABELS "headless;platform_contract")
    if(TARGET Vulkan::Vulkan OR Vulkan_INCLUDE_DIR)
        add_executable(test_rhi_device_type tests/test_rhi_device_type.c
            ${RHI_CORE_SOURCES} src/core/log.c)
        target_include_directories(test_rhi_device_type PRIVATE
            ${TEST_INCLUDE_DIRS} ${Vulkan_INCLUDE_DIR})
        target_compile_definitions(test_rhi_device_type PRIVATE ENGINE_RHI_TEST=1)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_rhi_device_type PRIVATE
                ENGINE_PLATFORM_LINUX=1 ENGINE_PLATFORM_WAYLAND=1)
            target_include_directories(test_rhi_device_type PRIVATE
                ${WAYLAND_INCLUDE_DIRS} ${XKB_INCLUDE_DIRS})
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_rhi_device_type PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        elseif(ENGINE_PLATFORM STREQUAL "macos")
            target_compile_definitions(test_rhi_device_type PRIVATE ENGINE_PLATFORM_MACOS=1)
        elseif(ENGINE_PLATFORM STREQUAL "qnx")
            target_compile_definitions(test_rhi_device_type PRIVATE ENGINE_PLATFORM_QNX=1)
        endif()
        target_link_libraries(test_rhi_device_type PRIVATE engine_rhi_headless m)
        if(TARGET Vulkan::Vulkan)
            target_link_libraries(test_rhi_device_type PRIVATE Vulkan::Vulkan)
        endif()
        add_test(NAME test_rhi_device_type COMMAND test_rhi_device_type)
        set_tests_properties(test_rhi_device_type PROPERTIES
            LABELS "headless;platform_contract")
    endif()

    add_executable(test_rhi_tlas_instance_encode
        tests/test_rhi_tlas_instance_encode.c src/rhi/rhi_validation.c)
    target_include_directories(test_rhi_tlas_instance_encode PRIVATE
        ${TEST_INCLUDE_DIRS})
    add_test(NAME test_rhi_tlas_instance_encode
        COMMAND test_rhi_tlas_instance_encode)
    set_tests_properties(test_rhi_tlas_instance_encode PROPERTIES
        LABELS "headless;platform_contract")

    add_executable(test_myui_layout tests/test_myui_layout.c)
    target_include_directories(test_myui_layout PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_layout PRIVATE myui_core m)
    add_test(NAME test_myui_layout COMMAND test_myui_layout)

    add_executable(test_myui_css tests/test_myui_css.c)
    target_include_directories(test_myui_css PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_css PRIVATE myui_core m)
    add_test(NAME test_myui_css COMMAND test_myui_css)

    if(MYUI_UI_YAML)
        add_executable(test_myui_loader tests/test_myui_loader.c
            src/myui/mypal/dummy/my_pal_dummy.c)
        target_include_directories(test_myui_loader PRIVATE
            ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
        )
        target_link_libraries(test_myui_loader PRIVATE myui_core m)
        add_test(NAME test_myui_loader COMMAND test_myui_loader)
    else()
        add_executable(test_myui_loader_disabled tests/test_myui_loader_disabled.c)
        target_include_directories(test_myui_loader_disabled PRIVATE
            ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
        )
        target_link_libraries(test_myui_loader_disabled PRIVATE myui_core m)
        add_test(NAME test_myui_loader_disabled COMMAND test_myui_loader_disabled)
    endif()

    add_executable(test_myui_text_layout tests/test_myui_text_layout.c)
    target_include_directories(test_myui_text_layout PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_text_layout PRIVATE myui_core m)
    add_test(NAME test_myui_text_layout COMMAND test_myui_text_layout)

    add_executable(test_myui_metrics tests/test_myui_metrics.c)
    target_include_directories(test_myui_metrics PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_metrics PRIVATE myui_core m)
    add_test(NAME test_myui_metrics COMMAND test_myui_metrics)

    add_executable(test_myui_syntax tests/test_myui_syntax.c)
    target_include_directories(test_myui_syntax PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui
    )
    target_link_libraries(test_myui_syntax PRIVATE myui_core m)
    add_test(NAME test_myui_syntax COMMAND test_myui_syntax)
    add_test(NAME verify_myui_css_media_corpus
        COMMAND verify_myui_css_media
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_css_media_corpus.txt)
    foreach(_css_media_bad mismatch malformed_context malformed_case)
        add_test(NAME verify_myui_css_media_rejects_${_css_media_bad}
            COMMAND verify_myui_css_media
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_css_media_${_css_media_bad}.txt)
        set_tests_properties(verify_myui_css_media_rejects_${_css_media_bad}
            PROPERTIES WILL_FAIL TRUE)
    endforeach()
    add_test(NAME verify_myui_line_break_valid
        COMMAND verify_myui_line_break
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_line_break_verifier_valid.txt)
    add_test(NAME verify_myui_line_break_rejects_mismatch
        COMMAND verify_myui_line_break
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_line_break_verifier_invalid.txt)
    set_tests_properties(verify_myui_line_break_rejects_mismatch
        PROPERTIES WILL_FAIL TRUE)
    add_test(NAME verify_myui_line_break_rejects_malformed
        COMMAND verify_myui_line_break
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_line_break_verifier_malformed.txt)
    set_tests_properties(verify_myui_line_break_rejects_malformed
        PROPERTIES WILL_FAIL TRUE)
    foreach(_sa_builtin thai lao khmer burmese)
        add_test(NAME verify_myui_sa_dictionary_${_sa_builtin}_builtin
            COMMAND verify_myui_sa_dictionary
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_${_sa_builtin}_builtin.yaml)
    endforeach()
    foreach(_sa_bad builtin_mismatch builtin_unsupported unknown_dictionary)
        add_test(NAME verify_myui_sa_dictionary_rejects_${_sa_bad}
            COMMAND verify_myui_sa_dictionary
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_rejects_${_sa_bad}.yaml)
        set_tests_properties(verify_myui_sa_dictionary_rejects_${_sa_bad}
            PROPERTIES WILL_FAIL TRUE)
    endforeach()
    add_test(NAME verify_myui_sa_dictionary_valid
        COMMAND verify_myui_sa_dictionary
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_valid.yaml)
    add_test(NAME verify_myui_sa_dictionary_rejects_invalid
        COMMAND verify_myui_sa_dictionary
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_invalid.yaml)
    set_tests_properties(verify_myui_sa_dictionary_rejects_invalid
        PROPERTIES WILL_FAIL TRUE)
    add_test(NAME verify_myui_sa_dictionary_rejects_invalid_scalar
        COMMAND verify_myui_sa_dictionary
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_rejects_invalid_scalar.yaml)
    set_tests_properties(verify_myui_sa_dictionary_rejects_invalid_scalar
        PROPERTIES WILL_FAIL TRUE)
    add_test(NAME verify_myui_sa_dictionary_rejects_invalid_locale
        COMMAND verify_myui_sa_dictionary
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_rejects_invalid_locale.yaml)
    set_tests_properties(verify_myui_sa_dictionary_rejects_invalid_locale
        PROPERTIES WILL_FAIL TRUE)
    add_test(NAME verify_myui_sa_dictionary_rejects_mismatch
        COMMAND verify_myui_sa_dictionary
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_rejects_mismatch.yaml)
    set_tests_properties(verify_myui_sa_dictionary_rejects_mismatch
        PROPERTIES WILL_FAIL TRUE)
    add_test(NAME verify_myui_sa_dictionary_rejects_malformed
        COMMAND verify_myui_sa_dictionary
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/myui_sa_dictionary_rejects_malformed.yaml)
    set_tests_properties(verify_myui_sa_dictionary_rejects_malformed
        PROPERTIES WILL_FAIL TRUE)

    add_test(NAME test_myr_dependency_config
        COMMAND ${CMAKE_COMMAND}
            -DMYR_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/myr/CMakeLists.txt
            -DMYUI_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/myui/CMakeLists.txt
            -DMYC_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/myc/CMakeLists.txt
            -DMYMVVM_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/mymvvm/CMakeLists.txt
            -DMYMVVM_UI_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/mymvvm_myui/CMakeLists.txt
            -DMYPAL_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/mypal/CMakeLists.txt
            -DMYR_VULKAN_C=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/myr/my_vgcanvas_vulkan.c
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_myr_dependency_config.cmake)
    # macOS 上 engine configure 恒要求 shaderc+Vulkan（molten-vk 无
    # libvulkan.dylib，自动发现必败），把外层已解析的路径透传给嵌套
    # configure；其他平台这些变量未定义/为空时不传。BREAK_ENABLE_CRYPTO
    # 同样透传：无 OpenSSL 的主机外层以 =OFF 配置，嵌套 configure 沿用，
    # 否则会在 find_package(OpenSSL REQUIRED) 处失败，与被测的后端选择
    # 契约无关。
    set(_rhi_selector_toolchain_defs)
    foreach(_rhi_def Vulkan_LIBRARY Vulkan_INCLUDE_DIR SHADERC_LIB SHADERC_INCLUDE_DIR OPENSSL_ROOT_DIR)
        if(DEFINED ${_rhi_def} AND NOT "${${_rhi_def}}" STREQUAL "")
            list(APPEND _rhi_selector_toolchain_defs "-D${_rhi_def}=${${_rhi_def}}")
        endif()
    endforeach()
    add_test(NAME test_rhi_backend_selection
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DTEST_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/rhi-selector-contract
            -DENGINE_ENABLE_WAYLAND=${ENGINE_ENABLE_WAYLAND}
            -DBREAK_ENABLE_CRYPTO=${BREAK_ENABLE_CRYPTO}
            ${_rhi_selector_toolchain_defs}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_backend_selection.cmake)
    # Pure configure logic; the nested CMAKE_SYSTEM_NAME=QNX configure reuses
    # the host compiler, so it only runs in native Linux GCC/Clang trees.
    if(ENGINE_PLATFORM STREQUAL "linux" AND NOT CMAKE_CROSSCOMPILING)
        add_test(NAME test_qnx_rhi_backend_gate
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DTEST_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/qnx-rhi-gate-contract
                -DHOST_C_COMPILER=${CMAKE_C_COMPILER}
                -DHOST_CXX_COMPILER=${CMAKE_CXX_COMPILER}
                -DCMAKE_GENERATOR=${CMAKE_GENERATOR}
                -DBREAK_ENABLE_CRYPTO=${BREAK_ENABLE_CRYPTO}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_qnx_rhi_backend_gate.cmake)
        set_tests_properties(test_qnx_rhi_backend_gate PROPERTIES
            LABELS "headless;platform_contract" TIMEOUT 300)
    endif()
    add_test(NAME test_locked_dependencies
        COMMAND ${CMAKE_COMMAND}
            -DLOCK_JSON=${CMAKE_CURRENT_SOURCE_DIR}/external/locked_dependencies.json
            -DEXTERNAL_DIR=${CMAKE_CURRENT_SOURCE_DIR}/external
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_locked_dependencies.cmake)
    set_tests_properties(test_locked_dependencies PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_clean_room_build_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_clean_room_build_contract.cmake)
    set_tests_properties(test_clean_room_build_contract PROPERTIES
        LABELS "headless;platform_contract")
    # Receipt contract (plan F task 7): generate the sample receipt at
    # configure time so the schema validator is self-contained in every
    # build tree (docs/rhi_benchmark_receipt_schema.md).
    execute_process(
        COMMAND ${CMAKE_COMMAND}
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/sample_receipt.json
            -DPLATFORM=windows -DBACKEND=vulkan
            -DEVIDENCE_LEVEL=GPU_RUNTIME -DRUNNER=local
            "-DCOMMAND_STR=ctest -L graphics"
            -DGPU=(fill) -DDRIVER_VERSION=(fill) -DCPU=(fill) -DRAM=(fill)
            -DBUILD_CONFIG=Debug
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/make_evidence_receipt.cmake
        RESULT_VARIABLE _receipt_sample_rc)
    if(_receipt_sample_rc EQUAL 0)
        add_test(NAME test_evidence_receipt_schema
            COMMAND ${CMAKE_COMMAND}
                -DRECEIPT=${CMAKE_CURRENT_BINARY_DIR}/sample_receipt.json
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_evidence_receipt_schema.cmake)
        set_tests_properties(test_evidence_receipt_schema PROPERTIES
            LABELS "headless;platform_contract")
    else()
        message(WARNING "sample receipt generation failed (rc=${_receipt_sample_rc}); "
                "test_evidence_receipt_schema not registered")
    endif()
    add_test(NAME test_release_package_contract
        COMMAND ${CMAKE_COMMAND}
            -DPACKAGER=${CMAKE_CURRENT_SOURCE_DIR}/tools/package_release.sh
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_release_package_contract.cmake)
    set_tests_properties(test_release_package_contract PROPERTIES
        LABELS "headless;platform_contract;release_gate")
    # Shipped-binary contract: no remote/update surface in the runtime
    # binaries, test hooks held to a baseline allowlist, editor --remote fails
    # closed. Runs in every configuration; the Release tree is the one that
    # matters for shipping.
    if(CMAKE_NM)
        if(TARGET break_net)
            set(_release_break_net $<TARGET_FILE:break_net>)
        else()
            set(_release_break_net "")
        endif()
        add_test(NAME test_release_config_contract
            COMMAND ${CMAKE_COMMAND}
                -DNM=${CMAKE_NM}
                -DENGINE_DEMO=$<TARGET_FILE:engine_demo>
                -DDXX_BREAK=$<TARGET_FILE:dxx_break>
                -DEDITOR=$<TARGET_FILE:editor>
                -DBREAK_NET=${_release_break_net}
                -DBUILD_TYPE=${CMAKE_BUILD_TYPE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_release_config_contract.cmake)
        set_tests_properties(test_release_config_contract PROPERTIES
            LABELS "headless;platform_contract;release_gate")
    endif()
    option(RHI_EVIDENCE_REQUIRE_LOCAL_FROZEN
        "Require local frozen RHI evidence files in test_rhi_evidence_register" OFF)
    add_test(NAME test_rhi_evidence_register
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DEVIDENCE_DOC=${CMAKE_CURRENT_SOURCE_DIR}/../docs/rhi_backend_evidence.md
            -DRHI_EVIDENCE_REQUIRE_LOCAL_FROZEN=${RHI_EVIDENCE_REQUIRE_LOCAL_FROZEN}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_evidence_register.cmake)
    set_tests_properties(test_rhi_evidence_register PROPERTIES
        LABELS "platform_contract")
    add_test(NAME test_rhi_header_neutral
        COMMAND ${CMAKE_COMMAND}
            -DRHI_PUBLIC_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi.h
            -DRHI_VULKAN_NATIVE_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_native_vulkan.h
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_header_neutral.cmake)
    set_tests_properties(test_rhi_header_neutral PROPERTIES
        LABELS "platform_contract")
    add_test(NAME test_d3d12_sdk_lock
        COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_d3d12_sdk_lock.cmake)
    set_tests_properties(test_d3d12_sdk_lock PROPERTIES LABELS "headless;platform_contract")
    add_test(NAME test_d3d12_dependency_gate
        COMMAND ${CMAKE_COMMAND}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_d3d12_dependency_gate.cmake)
    # SKIP_REGULAR_EXPRESSION covers cmake < 3.29 hosts (no cmake_language
    # EXIT): the script's FATAL_ERROR fallback exits 1 but still prints the
    # UNAVAILABLE line, which ctest maps to SKIP. On cmake >= 3.29 the
    # SKIP_RETURN_CODE 77 path handles every skip site.
    set_tests_properties(test_d3d12_dependency_gate PROPERTIES
        SKIP_RETURN_CODE 77 SKIP_REGULAR_EXPRESSION "UNAVAILABLE"
        LABELS "platform_contract")
    add_test(NAME test_d3d12_shader_compile_gate
        COMMAND ${CMAKE_COMMAND}
            -DCMAKE_CURRENT_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_d3d12_shader_compile_gate.cmake)
    set_tests_properties(test_d3d12_shader_compile_gate PROPERTIES
        SKIP_RETURN_CODE 77 LABELS "platform_contract")
    add_executable(test_d3d12_lifetime_hresult_contract
        tests/test_d3d12_lifetime_hresult_contract.c)
    target_include_directories(test_d3d12_lifetime_hresult_contract PRIVATE
        ${TEST_INCLUDE_DIRS})
    add_test(NAME test_d3d12_lifetime_hresult_contract
        COMMAND test_d3d12_lifetime_hresult_contract)
    set_tests_properties(test_d3d12_lifetime_hresult_contract PROPERTIES
        LABELS "headless;platform_contract")
    if(WIN32 AND ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "d3d12")
        add_executable(test_d3d12_native_failure
            tests/test_d3d12_native_failure.c)
        target_include_directories(test_d3d12_native_failure PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_native_failure PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang")
            if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                set(_d3d12_sdk_quiet "/clang:-Wno-nonportable-include-path;/clang:-Wno-ignored-pragma-intrinsic;/clang:-Wno-pragma-pack;/clang:-Wno-unknown-pragmas;/clang:-Wno-microsoft-anon-tag")
            else()
                # clang in GNU mode does not accept /clang: pass-through options.
                set(_d3d12_sdk_quiet "-Wno-nonportable-include-path;-Wno-ignored-pragma-intrinsic;-Wno-pragma-pack;-Wno-unknown-pragmas;-Wno-microsoft-anon-tag")
            endif()
            set_source_files_properties(tests/test_d3d12_native_failure.c PROPERTIES
                COMPILE_OPTIONS "${_d3d12_sdk_quiet}")
        endif()
        add_test(NAME test_d3d12_native_failure COMMAND test_d3d12_native_failure)
        set_tests_properties(test_d3d12_native_failure PROPERTIES
            LABELS "headless;platform_contract")
        # Task 3: real-device contract. Exit 77 on hosts without a D3D12
        # adapter (CI), so SKIP_RETURN_CODE keeps those lanes green; on a
        # GPU host the assertions run against a live device (GPU_RUNTIME).
        add_executable(test_d3d12_device_contract
            tests/test_d3d12_device_contract.c)
        target_include_directories(test_d3d12_device_contract PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_device_contract PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_test(NAME test_d3d12_device_contract
            COMMAND test_d3d12_device_contract)
        set_tests_properties(test_d3d12_device_contract PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime")
        # Task 4: swapchain + frame-lifecycle contract on a live device.
        # Same SKIP 77 policy as the Task 3 device contract.
        add_executable(test_d3d12_swapchain_contract
            tests/test_d3d12_swapchain_contract.c)
        target_include_directories(test_d3d12_swapchain_contract PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_swapchain_contract PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_test(NAME test_d3d12_swapchain_contract
            COMMAND test_d3d12_swapchain_contract)
        set_tests_properties(test_d3d12_swapchain_contract PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime")
        # Task 5: committed-resource roundtrips (buffer staging upload +
        # readback, texture upload + readback) and the shared indirect ABI
        # rule on a live device. Same SKIP 77 policy as the Task 3/4
        # contracts. The sentinel HWND needs the test-only fallback-window
        # opt-in (Task 4 review gate), injected via ENVIRONMENT here so the
        # test source itself stays hermetic.
        add_executable(test_d3d12_pipeline_contract
            tests/test_d3d12_pipeline_contract.c)
        target_include_directories(test_d3d12_pipeline_contract PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_pipeline_contract PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        if(CMAKE_C_COMPILER_ID MATCHES "Clang")
            # The test includes rhi_d3d12.h (Windows SDK headers) for the
            # descriptor-allocator regression probes — same exemption set
            # as test_d3d12_native_failure.
            if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
                set(_d3d12_sdk_quiet "/clang:-Wno-nonportable-include-path;/clang:-Wno-ignored-pragma-intrinsic;/clang:-Wno-pragma-pack;/clang:-Wno-unknown-pragmas;/clang:-Wno-microsoft-anon-tag")
            else()
                set(_d3d12_sdk_quiet "-Wno-nonportable-include-path;-Wno-ignored-pragma-intrinsic;-Wno-pragma-pack;-Wno-unknown-pragmas;-Wno-microsoft-anon-tag")
            endif()
            set_source_files_properties(tests/test_d3d12_pipeline_contract.c PROPERTIES
                COMPILE_OPTIONS "${_d3d12_sdk_quiet}")
        endif()
        add_test(NAME test_d3d12_pipeline_contract
            COMMAND test_d3d12_pipeline_contract)
        set_tests_properties(test_d3d12_pipeline_contract PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime"
            ENVIRONMENT "BREAK_D3D12_TEST_FALLBACK_HWND=1")
        # Task 6: shader pipeline contract — hand-authored HLSL sidecars,
        # build-time dxc DXIL, root-constant push mapping with the
        # VK-parity byte-offset uniform location. Same SKIP 77 policy as
        # the Task 3/4/5 contracts (real device required, GPU_RUNTIME).
        add_executable(test_d3d12_shader_contract
            tests/test_d3d12_shader_contract.c)
        target_include_directories(test_d3d12_shader_contract PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_shader_contract PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_dependencies(test_d3d12_shader_contract engine_shaders_d3d12)
        add_test(NAME test_d3d12_shader_contract
            COMMAND test_d3d12_shader_contract)
        set_tests_properties(test_d3d12_shader_contract PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime"
            ENVIRONMENT "BREAK_D3D12_TEST_FALLBACK_HWND=1")
        # Task 7: DXR contract -- AS create is fail-closed below
        # raytracing tier 1.0 (fail-closed half runs, then SKIP 77); on a
        # DXR adapter the BLAS create + device-address path runs against
        # the live device (GPU_RUNTIME). Same SKIP 77 policy and
        # fallback-window opt-in as the Task 3-6 contracts.
        add_executable(test_d3d12_dxr_contract
            tests/test_d3d12_dxr_contract.c)
        target_include_directories(test_d3d12_dxr_contract PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_dxr_contract PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_test(NAME test_d3d12_dxr_contract
            COMMAND test_d3d12_dxr_contract)
        set_tests_properties(test_d3d12_dxr_contract PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime"
            ENVIRONMENT "BREAK_D3D12_TEST_FALLBACK_HWND=1")
        # Task 8: WARP-forced runtime floor for the windows-d3d12 lane.
        # ENGINE_D3D12_WARP=1 forces the WARP adapter so GPU-less runners
        # get a deterministic software GPU-runtime floor; the test asserts
        # the device identity honestly reports WARP (Microsoft Basic Render
        # Driver) instead of masquerading as hardware. The sentinel HWND
        # needs the test-only fallback-window opt-in, same as the Task 3-7
        # contracts. WARP receipts are recorded with gpu=WARP and never
        # upgrade the evidence level past GPU-runtime.
        add_executable(test_d3d12_warp_runtime
            tests/test_d3d12_warp_runtime.c)
        target_include_directories(test_d3d12_warp_runtime PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_warp_runtime PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_test(NAME test_d3d12_warp_runtime
            COMMAND test_d3d12_warp_runtime)
        set_tests_properties(test_d3d12_warp_runtime PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime"
            ENVIRONMENT "ENGINE_D3D12_WARP=1;BREAK_D3D12_TEST_FALLBACK_HWND=1")

        # R667: the myui break-RHI canvas on D3D12 -- the scale filter the
        # canvas advertises must reach the pixels (R666 made the RHISampler
        # count). Kept out of test_d3d12_warp_runtime so that suite stays
        # pure RHI.
        add_executable(test_d3d12_ui_canvas tests/test_d3d12_ui_canvas.c
            src/myui/myr/my_vgcanvas_break_rhi.c)
        target_include_directories(test_d3d12_ui_canvas PRIVATE
            ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
        target_link_libraries(test_d3d12_ui_canvas PRIVATE
            myui_core engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_test(NAME test_d3d12_ui_canvas COMMAND test_d3d12_ui_canvas)
        set_tests_properties(test_d3d12_ui_canvas PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime"
            ENVIRONMENT "ENGINE_D3D12_WARP=1;BREAK_D3D12_TEST_FALLBACK_HWND=1")

        # UAV view parameter matrix: each cell builds its own device because the
        # failure under investigation kills the device outright, and GetDevice-
        # RemovedReason keeps reporting healthy, so cells cannot share one.
        # headless rather than graphics-labelled: no swapchain is involved.
        add_executable(test_d3d12_uav_matrix tests/test_d3d12_uav_matrix.c)
        target_include_directories(test_d3d12_uav_matrix PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_d3d12_uav_matrix PRIVATE
            engine_rhi_d3d12 d3d12 dxgi dxguid)
        add_test(NAME test_d3d12_uav_matrix
            COMMAND test_d3d12_uav_matrix)
        set_tests_properties(test_d3d12_uav_matrix PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "platform_runtime"
            ENVIRONMENT "ENGINE_D3D12_WARP=1;BREAK_D3D12_TEST_FALLBACK_HWND=1")
    endif()
    add_test(NAME test_rhi_backend_internal_contract
        COMMAND ${CMAKE_COMMAND}
            -DRHI_INTERNAL_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_backend_internal.h
            -DRHI_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi.c
            -DRHI_OWNERSHIP_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_ownership.c
             -DRHI_VALIDATION_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_validation.c
             -DRHI_RESOURCES_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_resources.c
             -DRHI_PRESENT_HISTORY_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_present_history.c
             -DRHI_RT_TRACE_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/renderer/rt_trace.c
             -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DENGINE_NINJA_FILE=${CMAKE_CURRENT_BINARY_DIR}/build.ninja
            -DENGINE_SYSTEM_NAME=${CMAKE_SYSTEM_NAME}
            -DENGINE_C_COMPILER_ID=${CMAKE_C_COMPILER_ID}
            -DRHI_GL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_gl.c
            -DRHI_VK_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_vk.c
            -DRHI_HEADLESS_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_headless.c
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_backend_internal_contract.cmake)
    add_test(NAME test_renderer_backend_token_gate
        COMMAND ${CMAKE_COMMAND} -DENGINE_SRC=${CMAKE_CURRENT_SOURCE_DIR}/src
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_renderer_backend_token_gate.cmake)
    set_tests_properties(test_renderer_backend_token_gate PROPERTIES LABELS headless)
    add_test(NAME test_rhi_metal_ownership
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_metal_ownership.cmake)
    set_tests_properties(test_rhi_metal_ownership PROPERTIES LABELS "headless;platform_contract")
    # Plan C Task 3: Metal pixel-format mapping layer — pure C11, platform-free
    # header; runs on any host (the ordinal->MTLPixelFormat pinning lives in
    # rhi_metal.m via _Static_assert and is compile-checked on macOS only).
    add_executable(test_rhi_metal_format_mapping
        tests/test_rhi_metal_format_mapping.c
        src/core/shader_io.c src/core/log.c)
    target_include_directories(test_rhi_metal_format_mapping PRIVATE
        ${TEST_INCLUDE_DIRS})
    # Task 10: FNV hash vectors run everywhere; the GLSL<->MSL
    # reflection consistency cases read the engine/shaders sources
    # plus the pipeline-generated MSL (metal build only).
    target_compile_definitions(test_rhi_metal_format_mapping PRIVATE
        ENGINE_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders")
    if(APPLE AND ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal")
        target_compile_definitions(test_rhi_metal_format_mapping PRIVATE
            ENGINE_METAL_SHADER_MSL_DIR="${METAL_SHADER_OUT_DIR}/msl")
        add_dependencies(test_rhi_metal_format_mapping engine_metal_shaders)
    endif()
    add_test(NAME test_rhi_metal_format_mapping
        COMMAND test_rhi_metal_format_mapping)
    set_tests_properties(test_rhi_metal_format_mapping PROPERTIES
        LABELS "headless;platform_contract")
    # Plan C Task 3: real-device contract on a live Metal device. The
    # CAMetalLayer is created offscreen (no window); exit 77 = SKIP when
    # Metal is unavailable (GPU-less runner) or the build is not macOS+metal.
    # Task 4: RHI_CORE_SOURCES are compiled directly into the test (same
    # pattern as the headless RHI contract tests) so ENGINE_RHI_TEST arms the
    # rhi_test_set_device_status injection hook without relinking engine.
    if(APPLE AND ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "metal")
        add_executable(test_rhi_metal_device_contract
            tests/test_rhi_metal_device_contract.c tests/metal_test_layer.m
            ${RHI_CORE_SOURCES} src/core/log.c src/core/shader_io.c)
        target_include_directories(test_rhi_metal_device_contract PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_rhi_metal_device_contract PRIVATE
            ENGINE_RHI_BACKEND_METAL=1 ENGINE_RHI_TEST=1)
        if(ENGINE_PLATFORM STREQUAL "macos")
            target_compile_definitions(test_rhi_metal_device_contract PRIVATE
                ENGINE_PLATFORM_MACOS=1)
        endif()
        # Manual reference counting, same policy as src/platform/window_cocoa.m.
        set_source_files_properties(tests/metal_test_layer.m PROPERTIES
            COMPILE_OPTIONS "-fno-objc-arc")
        target_link_libraries(test_rhi_metal_device_contract PRIVATE
            m "-framework QuartzCore" "-framework Metal")
        engine_link_rhi_backend(test_rhi_metal_device_contract)
        add_test(NAME test_rhi_metal_device_contract
            COMMAND test_rhi_metal_device_contract)
        set_tests_properties(test_rhi_metal_device_contract PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime")
        # Plan C Task 5: frame lifecycle contract (acquire/present/resize,
        # two-slot pacing index sequence) on a live Metal device, same
        # offscreen-layer and direct-RHI_CORE_SOURCES pattern as above.
        add_executable(test_rhi_metal_frame_lifecycle
            tests/test_rhi_metal_frame_lifecycle.c tests/metal_test_layer.m
            ${RHI_CORE_SOURCES} src/core/log.c src/core/shader_io.c)
        target_include_directories(test_rhi_metal_frame_lifecycle PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_rhi_metal_frame_lifecycle PRIVATE
            ENGINE_RHI_BACKEND_METAL=1 ENGINE_RHI_TEST=1)
        if(ENGINE_PLATFORM STREQUAL "macos")
            target_compile_definitions(test_rhi_metal_frame_lifecycle PRIVATE
                ENGINE_PLATFORM_MACOS=1)
        endif()
        target_link_libraries(test_rhi_metal_frame_lifecycle PRIVATE
            m "-framework QuartzCore" "-framework Metal")
        engine_link_rhi_backend(test_rhi_metal_frame_lifecycle)
        add_test(NAME test_rhi_metal_frame_lifecycle
            COMMAND test_rhi_metal_frame_lifecycle)
        set_tests_properties(test_rhi_metal_frame_lifecycle PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime")
        # Plan C Task 7: resource contract (buffers/textures/samplers/
        # cubemaps/arrays, R587-R602 + R624 byte contracts) on a live Metal
        # device, same offscreen-layer and direct-RHI_CORE_SOURCES pattern.
        add_executable(test_rhi_metal_resources
            tests/test_rhi_metal_resources.c tests/metal_test_layer.m
            ${RHI_CORE_SOURCES} src/core/log.c src/core/shader_io.c)
        target_include_directories(test_rhi_metal_resources PRIVATE
            ${TEST_INCLUDE_DIRS})
        # Task 10: the manifest end-to-end case reads real GLSL from
        # the source tree.
        target_compile_definitions(test_rhi_metal_resources PRIVATE
            ENGINE_SHADER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders")
        target_compile_definitions(test_rhi_metal_resources PRIVATE
            ENGINE_RHI_BACKEND_METAL=1 ENGINE_RHI_TEST=1)
        if(ENGINE_PLATFORM STREQUAL "macos")
            target_compile_definitions(test_rhi_metal_resources PRIVATE
                ENGINE_PLATFORM_MACOS=1)
        endif()
        target_link_libraries(test_rhi_metal_resources PRIVATE
            m "-framework QuartzCore" "-framework Metal")
        engine_link_rhi_backend(test_rhi_metal_resources)
        add_test(NAME test_rhi_metal_resources
            COMMAND test_rhi_metal_resources)
        set_tests_properties(test_rhi_metal_resources PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime")
        # Plan C Task 13: consumer smoke (dxx_break/engine_demo/myui)
        # under the metal backend. engine_demo needs a window service;
        # SKIP_RETURN_CODE 77 covers SSH/CI runners without one.
        add_test(NAME test_macos_metal_consumer_smoke
            COMMAND ${CMAKE_COMMAND}
                -DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}
                -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DMETAL_LANE=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_macos_metal_consumer_smoke.cmake)
        set_tests_properties(test_macos_metal_consumer_smoke PROPERTIES
            SKIP_RETURN_CODE 77 LABELS "graphics;platform_runtime")
    endif()
    add_executable(test_platform_vk_instance_extensions
        tests/test_platform_vk_instance_extensions.c)
    target_include_directories(test_platform_vk_instance_extensions PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_platform_vk_instance_extensions PRIVATE engine m)
    engine_link_rhi_backend(test_platform_vk_instance_extensions)
    add_test(NAME test_platform_vk_instance_extensions COMMAND test_platform_vk_instance_extensions)
    set_tests_properties(test_platform_vk_instance_extensions PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_platform_vk_surface_contract
        COMMAND ${CMAKE_COMMAND}
            -DRHI_VK_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_vk.c
            -DVK_SURFACE_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/platform_vk_surface.c
            -DVK_SURFACE_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/platform_vk_surface.h
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_platform_vk_surface_contract.cmake)
    set_tests_properties(test_platform_vk_surface_contract PROPERTIES
        LABELS "platform_contract")
    add_test(NAME test_rhi_vk_screen_post_contract
        COMMAND ${CMAKE_COMMAND}
            -DRHI_VK_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_vk.c
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_vk_screen_post_contract.cmake)
    set_tests_properties(test_rhi_vk_screen_post_contract PROPERTIES
        LABELS "headless;platform_contract")
    # rhi_vk.c compiled as a QNX + Screen TU against the fake Screen SDK so
    # the guarded readback/post wiring is compiled on every Vulkan host.
    if(NOT ENGINE_PLATFORM STREQUAL "qnx" AND TARGET Vulkan::Vulkan AND
       SHADERC_INCLUDE_DIR)
        add_library(test_rhi_vk_qnx_screen_compile OBJECT EXCLUDE_FROM_ALL
            src/rhi/rhi_vk.c src/rhi/rhi_vk_screen_post.c)
        target_include_directories(test_rhi_vk_qnx_screen_compile PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/external
            ${SHADERC_INCLUDE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_qnx_screen)
        target_compile_definitions(test_rhi_vk_qnx_screen_compile PRIVATE
            ENGINE_VULKAN=1 ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1
            _POSIX_C_SOURCE=200112L)
        target_link_libraries(test_rhi_vk_qnx_screen_compile PRIVATE Vulkan::Vulkan)
        add_test(NAME test_rhi_vk_qnx_screen_compile
            COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_CURRENT_BINARY_DIR}"
                --target test_rhi_vk_qnx_screen_compile)
        set_tests_properties(test_rhi_vk_qnx_screen_compile PROPERTIES
            LABELS "headless;platform_contract"
            RESOURCE_LOCK engine_nested_build_tree)
    endif()
    # Plan C Task 14: CI lane separation contract (text-level).
    add_test(NAME test_ci_lane_separation
        COMMAND ${CMAKE_COMMAND}
            -DCI_YML=${CMAKE_CURRENT_SOURCE_DIR}/../.github/workflows/ci.yml
            -DEVIDENCE_MD=${CMAKE_CURRENT_SOURCE_DIR}/../docs/rhi_backend_evidence.md
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ci_lane_separation.cmake)
    set_tests_properties(test_ci_lane_separation PROPERTIES
        LABELS "platform_contract")
    add_test(NAME test_wayland_ci_migration_contract
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_wayland_ci_migration_contract.cmake)
    set_tests_properties(test_wayland_ci_migration_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_ci_image_contract
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ci_image_contract.cmake)
    set_tests_properties(test_ci_image_contract PROPERTIES
        LABELS "headless;platform_contract")
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    # Workflow contracts execute POSIX bash. On Windows, System32\bash.exe is
    # only the WSL launcher: with no distro disk it exits before -c runs, and
    # its UTF-8 diagnostic is not a GBK-decodable script result. Keep an
    # explicit working bash, otherwise use the bash that ships next to git.
    function(_engine_probe_posix_bash candidate ok_var)
        set(${ok_var} FALSE PARENT_SCOPE)
        if(NOT candidate OR NOT EXISTS "${candidate}")
            return()
        endif()
        execute_process(
            COMMAND "${candidate}" -c "echo posix-bash-ok"
            RESULT_VARIABLE _probe_rc
            OUTPUT_VARIABLE _probe_out
            ERROR_VARIABLE _probe_err
            OUTPUT_STRIP_TRAILING_WHITESPACE
            TIMEOUT 20)
        if(_probe_rc EQUAL 0 AND _probe_out MATCHES "^posix-bash-ok")
            set(${ok_var} TRUE PARENT_SCOPE)
        endif()
    endfunction()
    find_program(BASH_EXECUTABLE NAMES bash)
    set(_engine_bash_ok FALSE)
    if(BASH_EXECUTABLE)
        _engine_probe_posix_bash("${BASH_EXECUTABLE}" _engine_bash_ok)
    endif()
    if(WIN32 AND NOT _engine_bash_ok)
        find_program(_engine_git_for_bash NAMES git)
        if(_engine_git_for_bash)
            get_filename_component(_engine_git_dir "${_engine_git_for_bash}" DIRECTORY)
            get_filename_component(_engine_git_root "${_engine_git_dir}" DIRECTORY)
            foreach(_engine_bash_candidate
                    "${_engine_git_root}/bin/bash.exe"
                    "${_engine_git_root}/usr/bin/bash.exe"
                    "${_engine_git_dir}/bash.exe")
                _engine_probe_posix_bash("${_engine_bash_candidate}" _engine_bash_ok)
                if(_engine_bash_ok)
                    set(BASH_EXECUTABLE "${_engine_bash_candidate}" CACHE FILEPATH
                        "POSIX bash used by workflow contract tests" FORCE)
                    break()
                endif()
            endforeach()
        endif()
        unset(_engine_git_for_bash CACHE)
    endif()
    if(NOT BASH_EXECUTABLE OR NOT _engine_bash_ok)
        message(FATAL_ERROR
            "A working POSIX bash is required for workflow contract tests. "
            "Resolved '${BASH_EXECUTABLE}', which did not execute 'echo posix-bash-ok'. "
            "Windows System32 bash.exe is the WSL launcher and is not a substitute.")
    endif()
    add_test(NAME test_ci_image_fix2
        COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ci_image_fix2.py
            ${CMAKE_CURRENT_SOURCE_DIR}/..
            ${CMAKE_CURRENT_BINARY_DIR}/ci-image-fix2-contract
            "${BASH_EXECUTABLE}")
    set_tests_properties(test_ci_image_fix2 PROPERTIES
        LABELS "headless;platform_contract")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME test_ci_image_fix2_windows_launch
            COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ci_image_fix2.py
                ${CMAKE_CURRENT_SOURCE_DIR}/..
                ${CMAKE_CURRENT_BINARY_DIR}/ci-image-fix2-windows-contract
                "${BASH_EXECUTABLE}" --simulate-windows)
        set_tests_properties(test_ci_image_fix2_windows_launch PROPERTIES
            LABELS "headless;platform_contract" TIMEOUT 120)
    endif()
    add_test(NAME test_ci_execution_semantics
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_ci_execution_semantics.cmake)
    set_tests_properties(test_ci_execution_semantics PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_rollback_input_contract
        COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rollback_input_contract.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../.github/workflows/rollback-drill.yml
            ${CMAKE_CURRENT_BINARY_DIR}/rollback-input-contract
            "${BASH_EXECUTABLE}")
    set_tests_properties(test_rollback_input_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_receipt_device_contract
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/receipt-device-contract
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_receipt_device_contract.cmake)
    set_tests_properties(test_receipt_device_contract PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_static_call_order
        COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_static_call_order.py
            ${CMAKE_CURRENT_SOURCE_DIR}/..)
    set_tests_properties(test_static_call_order PROPERTIES
        LABELS "headless;platform_contract")
    add_test(NAME test_status_ledger
        COMMAND "${Python3_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_status_ledger.py
            ${CMAKE_CURRENT_SOURCE_DIR}/..)
    set_tests_properties(test_status_ledger PROPERTIES
        LABELS "headless;platform_contract")
    # Plan C Task 10: offline Metal shader pipeline contract (text-level,
    # platform-free; the real pipeline run is macOS-only).
    add_test(NAME test_metal_shader_pipeline
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_metal_shader_pipeline.cmake)
    set_tests_properties(test_metal_shader_pipeline PROPERTIES
        LABELS "platform_contract")
    add_test(NAME test_vulkan_isolation_gates
        COMMAND ${CMAKE_COMMAND}
            -DTEST_VULKAN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/test_vulkan.c
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DCI_WORKFLOW=${CMAKE_CURRENT_SOURCE_DIR}/../.github/workflows/ci.yml
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_vulkan_isolation_gates.cmake)
    set_tests_properties(test_vulkan_isolation_gates PROPERTIES
        LABELS "platform_contract")
    if(ENGINE_PLATFORM STREQUAL "linux")
        add_test(NAME test_x11_removal_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/x11-removal-contract
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_x11_removal_contract.cmake)
        set_tests_properties(test_x11_removal_contract PROPERTIES
            LABELS "headless;platform_contract" TIMEOUT 120)
        add_test(NAME test_rhi_glx_x11_removal_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DBREAK_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/..
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_rhi_glx_x11_removal_contract.cmake)
        set_tests_properties(test_rhi_glx_x11_removal_contract PROPERTIES
            LABELS "headless;platform_contract")
    endif()
    add_test(NAME test_platform_wsi_wiring_contract
        COMMAND ${CMAKE_COMMAND}
            -DPLATFORM_H=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/platform.h
            -DWSI_H=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/platform_wsi.h
            -DWIN32_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_win32.c
            -DWAYLAND_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_wayland.c
            -DCOCOA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_cocoa.m
            -DMOBILE_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_mobile.c
            -DRHI_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi.c
            -DRHI_INTERNAL_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/src/rhi/rhi_backend_internal.h
            -DMAIN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/main.c
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_platform_wsi_wiring_contract.cmake)
    set_tests_properties(test_platform_wsi_wiring_contract PROPERTIES
        LABELS "platform_contract")
    # platform_vk_surface.c compiled as a QNX build on the host: the
    # VK_QNX_screen_surface branch with the Screen layer, fail-closed without.
    foreach(_qnx_vk_case IN ITEMS screen headless)
        set(_qnx_vk_target test_platform_vk_surface_qnx_${_qnx_vk_case})
        add_executable(${_qnx_vk_target}
            tests/test_platform_vk_surface_qnx_screen.c
            src/platform/platform_vk_surface.c)
        target_include_directories(${_qnx_vk_target} PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(${_qnx_vk_target} PRIVATE ENGINE_PLATFORM_QNX=1)
        if(_qnx_vk_case STREQUAL "screen")
            target_compile_definitions(${_qnx_vk_target} PRIVATE ENGINE_QNX_SCREEN=1)
        endif()
        add_test(NAME ${_qnx_vk_target} COMMAND ${_qnx_vk_target})
        set_tests_properties(${_qnx_vk_target} PROPERTIES
            LABELS "headless;platform_contract")
    endforeach()
    # PVkScreenSurfaceCreateInfo pinned against the Khronos vulkan_screen.h
    # on the host; the fake Screen header only supplies the struct tags.
    # The real-SDP pin is test_platform_vk_surface_abi on qnx cross builds.
    if(NOT ENGINE_PLATFORM STREQUAL "qnx")
        find_path(ENGINE_VULKAN_SCREEN_INCLUDE_DIR vulkan/vulkan_screen.h)
    endif()
    if(ENGINE_VULKAN_SCREEN_INCLUDE_DIR)
        add_executable(test_platform_vk_surface_abi_qnx_screen
            tests/test_platform_vk_surface_abi.c)
        target_include_directories(test_platform_vk_surface_abi_qnx_screen PRIVATE
            ${TEST_INCLUDE_DIRS} ${ENGINE_VULKAN_SCREEN_INCLUDE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_qnx_screen)
        target_compile_definitions(test_platform_vk_surface_abi_qnx_screen PRIVATE
            ENGINE_PLATFORM_QNX=1 ENGINE_QNX_SCREEN=1)
        add_test(NAME test_platform_vk_surface_abi_qnx_screen
            COMMAND test_platform_vk_surface_abi_qnx_screen)
        set_tests_properties(test_platform_vk_surface_abi_qnx_screen PROPERTIES
            LABELS "headless;platform_contract")
    endif()
    if(TARGET Vulkan::Vulkan)
        add_executable(test_platform_vk_surface_abi
            tests/test_platform_vk_surface_abi.c)
        target_include_directories(test_platform_vk_surface_abi PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_platform_vk_surface_abi PRIVATE Vulkan::Vulkan)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_platform_vk_surface_abi PRIVATE
                ENGINE_PLATFORM_LINUX=1)
            target_include_directories(test_platform_vk_surface_abi PRIVATE
                ${WAYLAND_INCLUDE_DIRS})
            if(ENGINE_ENABLE_WAYLAND)
                target_compile_definitions(test_platform_vk_surface_abi PRIVATE
                    ENGINE_PLATFORM_WAYLAND=1)
                target_link_libraries(test_platform_vk_surface_abi PRIVATE
                    ${WAYLAND_LIBRARIES})
            endif()
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_platform_vk_surface_abi PRIVATE
                ENGINE_PLATFORM_WINDOWS=1)
        elseif(ENGINE_PLATFORM STREQUAL "macos")
            target_compile_definitions(test_platform_vk_surface_abi PRIVATE
                ENGINE_PLATFORM_MACOS=1)
        elseif(ENGINE_PLATFORM STREQUAL "qnx")
            target_compile_definitions(test_platform_vk_surface_abi PRIVATE
                ENGINE_PLATFORM_QNX=1)
            if(ENGINE_QNX_SCREEN AND ENGINE_QNX_SCREEN_INCLUDE_DIR AND
               ENGINE_QNX_SCREEN_LIBRARY)
                target_compile_definitions(test_platform_vk_surface_abi PRIVATE
                    ENGINE_QNX_SCREEN=1)
                target_include_directories(test_platform_vk_surface_abi PRIVATE
                    ${ENGINE_QNX_SCREEN_INCLUDE_DIR})
            endif()
        endif()
        add_test(NAME test_platform_vk_surface_abi
            COMMAND test_platform_vk_surface_abi)
        set_tests_properties(test_platform_vk_surface_abi PROPERTIES
            LABELS "headless;platform_contract")
    endif()
    add_test(NAME test_myui_subproject_config
        COMMAND ${CMAKE_COMMAND}
            -DMYUI_ROOT_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/CMakeLists.txt
            -DMYUI_ROOT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/myui
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/myui-subproject-contract
            -DTARGET_SYSTEM_NAME=${CMAKE_SYSTEM_NAME}
            "-DPROBE_GENERATOR=${CMAKE_GENERATOR}"
            "-DPROBE_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}"
            "-DPROBE_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}"
            "-DPROBE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DPROBE_BUILD_TYPE=${CMAKE_BUILD_TYPE}"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_myui_subproject_config.cmake)
    if(ENGINE_PLATFORM STREQUAL "linux")
        find_program(MYUI_TEST_ZIG_EXECUTABLE NAMES zig)
        if(MYUI_TEST_ZIG_EXECUTABLE)
            add_test(NAME test_myui_subproject_config_windows_cross
                COMMAND ${CMAKE_COMMAND}
                    -DMYUI_ROOT_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/CMakeLists.txt
                    -DMYUI_ROOT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/myui
                    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/myui-subproject-windows-contract
                    -DTARGET_SYSTEM_NAME=Windows
                    -DZIG_EXECUTABLE=${MYUI_TEST_ZIG_EXECUTABLE}
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_myui_subproject_config.cmake)
            add_test(NAME test_myui_subproject_config_darwin_cross
                COMMAND ${CMAKE_COMMAND}
                    -DMYUI_ROOT_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/CMakeLists.txt
                    -DMYUI_ROOT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/myui
                    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/myui-subproject-darwin-contract
                    -DTARGET_SYSTEM_NAME=Darwin
                    -DZIG_EXECUTABLE=${MYUI_TEST_ZIG_EXECUTABLE}
                    -DNATIVE_PAL_CONFIGURE_ONLY=ON
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_myui_subproject_config.cmake)
            set_tests_properties(
                test_myui_subproject_config_windows_cross
                test_myui_subproject_config_darwin_cross
                PROPERTIES LABELS "headless;platform_contract" TIMEOUT 120)
        endif()
    endif()
    # Vulkan SDK >= 1.4.321 renamed glslangValidator to glslang; accept both.
    find_program(MYUI_GLSLANG_VALIDATOR NAMES glslangValidator glslang)
    if(MYUI_GLSLANG_VALIDATOR)
        add_test(NAME test_myui_vulkan_shader_generator
            COMMAND ${CMAKE_COMMAND}
                -DCMAKE_BIN=${CMAKE_COMMAND}
                -DGLSLANG_VALIDATOR=${MYUI_GLSLANG_VALIDATOR}
                -DGENERATOR=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/myr/vulkan_shaders/generate_includes.cmake
                -DSHADER_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/myui/myr/vulkan_shaders
                -DOUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/myui-vulkan-generator-test
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_myui_vulkan_shader_generator.cmake)
    endif()
    add_test(NAME test_redis_dependency_config
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_LIST_FILE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_redis_dependency_config.cmake)

    # R434: test_shadow: CSM texel snapping — header-only csm.h, only needs math.c
    add_executable(test_shadow tests/test_shadow.c src/math/math.c)
    target_include_directories(test_shadow PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_shadow PRIVATE m)
    add_test(NAME test_shadow COMMAND test_shadow)

    # test_task: needs task.c + log.c
    add_executable(test_task_frame tests/test_task_frame.c src/task/task_frame.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_task_frame PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_task_frame PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_frame PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_task_frame PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_frame PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_task_frame PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_task_frame PRIVATE kernel32)
    else()
        target_link_libraries(test_task_frame PRIVATE m)
    endif()
    add_test(NAME test_task_frame COMMAND test_task_frame)

    add_executable(test_task tests/test_task.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_task PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_task PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_task PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_task PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_task PRIVATE kernel32)
    endif()
    add_test(NAME test_task COMMAND test_task)

    add_executable(test_task_trace tests/test_task_trace.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_task_trace PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_task_trace PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_trace PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_task_trace PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_trace PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_task_trace PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_task_trace PRIVATE kernel32)
    else()
        target_link_libraries(test_task_trace PRIVATE m)
    endif()
    add_test(NAME test_task_trace COMMAND test_task_trace)

    add_executable(test_task_steal tests/test_task_steal.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_task_steal PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_task_steal PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_steal PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_task_steal PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_steal PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_task_steal PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_task_steal PRIVATE kernel32)
    else()
        target_link_libraries(test_task_steal PRIVATE m)
    endif()
    add_test(NAME test_task_steal COMMAND test_task_steal)

    # test_task_singleton: validates the documented process-wide TaskSystem ownership.
    add_executable(test_task_singleton tests/test_task_singleton.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_task_singleton PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_task_singleton PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_singleton PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_task_singleton PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_task_singleton PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_task_singleton PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_task_singleton PRIVATE kernel32)
    endif()
    add_test(NAME test_task_singleton COMMAND test_task_singleton)

    # test_lod: needs lod.c + lod_gen.c (meshopt_c) + math.c
    add_executable(test_lod tests/test_lod.c src/renderer/lod.c src/renderer/lod_gen.c src/math/math.c)
    target_include_directories(test_lod PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_lod PRIVATE meshopt_c m)
    add_test(NAME test_lod COMMAND test_lod)

    # test_lod_cache: disk round-trip, keys, corruption guards, atomic writers
    add_executable(test_lod_cache tests/test_lod_cache.c src/renderer/lod_cache.c src/renderer/lod_gen.c)
    target_include_directories(test_lod_cache PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_lod_cache PRIVATE meshopt_c m)
    add_test(NAME test_lod_cache COMMAND test_lod_cache)

    # test_lod_skin: R707a skinned LOD (multi-pose simplification, measured error, bounds, cache)
    add_executable(test_lod_skin tests/test_lod_skin.c src/renderer/lod_skin.c src/renderer/lod_cache.c src/renderer/lod_gen.c)
    target_include_directories(test_lod_skin PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_lod_skin PRIVATE meshopt_c m)
    add_test(NAME test_lod_skin COMMAND test_lod_skin)

    # test_meshopt_c: invariants + bit-exact upstream v1.3 reference table
    add_executable(test_meshopt_c tests/test_meshopt_c.c)
    target_include_directories(test_meshopt_c PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_meshopt_c PRIVATE meshopt_c)
    if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
        # The procedural mesh generators must match the reference harness too.
        target_compile_options(test_meshopt_c PRIVATE -ffp-contract=off)
    endif()
    add_test(NAME test_meshopt_c COMMAND test_meshopt_c)

    # test_async_loader: needs async_loader.c + vfs.c + log.c
    add_executable(test_async_loader tests/test_async_loader.c
        src/asset/async_loader.c src/asset/decode_pipeline.c src/asset/vfs.c src/core/crc32.c src/core/log.c
        external/stb_image_impl.c)
    target_include_directories(test_async_loader PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_async_loader PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_async_loader PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_async_loader PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_async_loader PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_async_loader PRIVATE ENGINE_PLATFORM_WINDOWS=1 _CRT_SECURE_NO_WARNINGS)
        target_link_libraries(test_async_loader PRIVATE kernel32)
    endif()
    add_test(NAME test_async_loader COMMAND test_async_loader)
    # The burst case owns eight IO workers and waits against a wall-clock budget.
    # Other CTest jobs can starve those workers and cause a false timeout.
    set_tests_properties(test_async_loader PROPERTIES RUN_SERIAL TRUE)

    # The fake VFS blocks only I/O; the real heap, worker and completion code run.
    add_executable(test_async_loader_heap_capacity tests/test_async_loader_heap_capacity.c
        src/asset/async_loader.c src/asset/decode_pipeline.c src/core/log.c
        external/stb_image_impl.c)
    target_include_directories(test_async_loader_heap_capacity PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_async_loader_heap_capacity PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_async_loader_heap_capacity PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_async_loader_heap_capacity PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_async_loader_heap_capacity PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_async_loader_heap_capacity PRIVATE ENGINE_PLATFORM_WINDOWS=1 _CRT_SECURE_NO_WARNINGS)
        target_link_libraries(test_async_loader_heap_capacity PRIVATE kernel32)
    endif()
    add_test(NAME test_async_loader_heap_capacity COMMAND test_async_loader_heap_capacity)
    set_tests_properties(test_async_loader_heap_capacity PROPERTIES RUN_SERIAL TRUE TIMEOUT 60)

    # test_ecs: needs ecs.c + log.c
    add_executable(test_ecs tests/test_ecs.c src/ecs/ecs.c src/core/log.c)
    target_include_directories(test_ecs PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_ecs PRIVATE ECS_TESTING=1)
    if(NOT ENGINE_PLATFORM STREQUAL "windows")
        target_link_libraries(test_ecs PRIVATE m)
    endif()
    add_test(NAME test_ecs COMMAND test_ecs)

    foreach(kernel_test IN ITEMS actor items weapons actions move level area flow combat projectile)
        add_executable(test_break_kernel_${kernel_test} tests/test_break_kernel_${kernel_test}.c)
        if(kernel_test STREQUAL "actions")
            target_sources(test_break_kernel_${kernel_test} PRIVATE src/platform/input.c)
        endif()
        target_include_directories(test_break_kernel_${kernel_test} PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_kernel_${kernel_test} PRIVATE break_kernel)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_break_kernel_${kernel_test} PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
            target_link_libraries(test_break_kernel_${kernel_test} PRIVATE pthread m)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_break_kernel_${kernel_test} PRIVATE ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_break_kernel_${kernel_test} PRIVATE kernel32)
        endif()
        add_test(NAME test_break_kernel_${kernel_test} COMMAND test_break_kernel_${kernel_test})
        set_tests_properties(test_break_kernel_${kernel_test} PROPERTIES LABELS "headless;break_kernel")
    endforeach()

    add_executable(test_core_app_actions tests/test_core_app_actions.c
        apps/core_app/core_app_actions.c src/input/input_bindings.c src/platform/input.c)
    target_include_directories(test_core_app_actions PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(test_core_app_actions PRIVATE break_kernel)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_core_app_actions PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_core_app_actions PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_core_app_actions PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_core_app_actions PRIVATE kernel32)
    endif()
    add_test(NAME test_core_app_actions COMMAND test_core_app_actions)
    set_tests_properties(test_core_app_actions PROPERTIES LABELS "headless;core_app;input")

    add_executable(test_core_app_remote_input tests/test_core_app_remote_input.c
        apps/core_app/core_app_remote_input.c)
    set_property(TARGET test_core_app_remote_input PROPERTY C_STANDARD 11)
    target_include_directories(test_core_app_remote_input PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_compile_definitions(test_core_app_remote_input PRIVATE
        CORE_APP_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    target_link_libraries(test_core_app_remote_input PRIVATE
        core_app_input break_combat core_app_network m)
    add_test(NAME test_core_app_remote_input COMMAND test_core_app_remote_input)
    set_tests_properties(test_core_app_remote_input PROPERTIES
        LABELS "headless;core_app;network")

    foreach(flow_test IN ITEMS graph serial runtime)
        add_executable(test_break_flow_${flow_test} tests/test_break_flow_${flow_test}.c)
        target_include_directories(test_break_flow_${flow_test} PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_flow_${flow_test} PRIVATE break_flow)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_break_flow_${flow_test} PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
            target_link_libraries(test_break_flow_${flow_test} PRIVATE pthread m)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_break_flow_${flow_test} PRIVATE ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_break_flow_${flow_test} PRIVATE kernel32)
        endif()
        add_test(NAME test_break_flow_${flow_test} COMMAND test_break_flow_${flow_test})
        set_tests_properties(test_break_flow_${flow_test} PROPERTIES LABELS "headless;break_flow")
    endforeach()

    add_executable(test_core_app_combat tests/test_core_app_combat.c
        src/network/break_lag_compensation.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_core_app_combat PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(test_core_app_combat PRIVATE break_combat break_online)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_core_app_combat PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_core_app_combat PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_core_app_combat PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_core_app_combat PRIVATE kernel32)
    endif()
    add_test(NAME test_core_app_combat COMMAND test_core_app_combat)
    set_tests_properties(test_core_app_combat PROPERTIES
        LABELS "headless;core_app;combat" TIMEOUT 30)

    add_executable(test_break_combat_wire tests/test_break_combat_wire.c)
    target_include_directories(test_break_combat_wire PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_combat_wire PRIVATE break_combat)
    add_test(NAME test_break_combat_wire COMMAND test_break_combat_wire)
    set_tests_properties(test_break_combat_wire PROPERTIES
        LABELS "headless;network;combat" TIMEOUT 30)

    add_executable(test_core_app_remote_combat tests/test_core_app_remote_combat.c)
    target_include_directories(test_core_app_remote_combat PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(test_core_app_remote_combat PRIVATE core_app_remote_combat)
    add_test(NAME test_core_app_remote_combat COMMAND test_core_app_remote_combat)
    set_tests_properties(test_core_app_remote_combat PROPERTIES
        LABELS "headless;core_app;combat" TIMEOUT 30)

    add_executable(test_break_projectile_replica tests/test_break_projectile_replica.c)
    target_include_directories(test_break_projectile_replica PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_projectile_replica PRIVATE break_projectile_replica)
    add_test(NAME test_break_projectile_replica COMMAND test_break_projectile_replica)
    set_tests_properties(test_break_projectile_replica PROPERTIES
        LABELS "headless;network;combat" TIMEOUT 30)

    add_test(NAME test_break_kernel_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_kernel_target_contract.cmake)
    set_tests_properties(test_break_kernel_target_contract PROPERTIES
        LABELS "headless;break_kernel;platform_contract")

    set(_core_app_nm_capable FALSE)
    if(CMAKE_NM AND (NOT WIN32 OR MINGW))
        set(_core_app_nm_capable TRUE)
    endif()
    set(_core_app_nested_rhi_backend "${ENGINE_RHI_BACKEND_EFFECTIVE}")
    if(_core_app_nested_rhi_backend STREQUAL "headless")
        set(_core_app_nested_rhi_backend auto)
    endif()
    set(_core_app_nested_toolchain_defs
        "-DNESTED_ENGINE_RHI_BACKEND=${_core_app_nested_rhi_backend}"
        "-DNESTED_CMAKE_GENERATOR=${CMAKE_GENERATOR}"
        "-DNESTED_CMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
    foreach(_core_app_def Vulkan_LIBRARY Vulkan_INCLUDE_DIR SHADERC_LIB SHADERC_INCLUDE_DIR)
        if(DEFINED ${_core_app_def} AND NOT "${${_core_app_def}}" STREQUAL "")
            list(APPEND _core_app_nested_toolchain_defs
                "-D${_core_app_def}=${${_core_app_def}}")
        endif()
    endforeach()
    add_test(NAME test_core_app_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
            -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
            -DNETWORK_TRANSPORT=${_core_app_net_transport}
            -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_main
            -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
            -DNM=${CMAKE_NM}
            -DNM_CAPABLE=${_core_app_nm_capable}
            ${_core_app_nested_toolchain_defs}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_target_contract.cmake)
    add_test(NAME test_core_app_nm_missing
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
            -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
            -DNETWORK_TRANSPORT=${_core_app_net_transport}
            -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_nm_missing
            -DNM= -DNM_CAPABLE=FALSE
            ${_core_app_nested_toolchain_defs}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_target_contract.cmake)
    add_test(NAME test_core_app_nm_unsupported
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
            -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
            -DNETWORK_TRANSPORT=${_core_app_net_transport}
            -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_nm_unsupported
            -DNM=${CMAKE_COMMAND} -DNM_CAPABLE=TRUE
            ${_core_app_nested_toolchain_defs}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_target_contract.cmake)
    set_tests_properties(test_core_app_target_contract test_core_app_nm_missing
        test_core_app_nm_unsupported PROPERTIES
        LABELS "headless;core_app;platform_contract" SKIP_RETURN_CODE 77)
    add_test(NAME test_core_app_crash_build_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
            -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_crash_build_off
            ${_core_app_nested_toolchain_defs}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_crash_build_contract.cmake)
    set_tests_properties(test_core_app_crash_build_contract PROPERTIES
        LABELS "headless;core_app;crash;platform_contract" TIMEOUT 600)
    add_test(NAME test_core_app_nested_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
            -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
            -DNETWORK_TRANSPORT=${_core_app_net_transport}
            -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_nested
            -DNM=${CMAKE_NM}
            -DNM_CAPABLE=${_core_app_nm_capable}
            -DTARGET_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_target_contract.cmake
            -DNM_SYMBOL_MISSING_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nm_symbol_missing.cmake
            -DNM_WRAPPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nm_filter.cmake
            ${_core_app_nested_toolchain_defs}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nested_contract.cmake)
    set_tests_properties(test_core_app_nested_contract PROPERTIES
        LABELS "headless;core_app;platform_contract" TIMEOUT 300)
    if(_core_app_nm_capable)
        add_test(NAME test_core_app_nm_symbol_missing
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
                -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
                -DNETWORK_TRANSPORT=${_core_app_net_transport}
                -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_nm_symbol_missing
                -DNM=${CMAKE_NM}
                -DTARGET_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_target_contract.cmake
                -DNM_WRAPPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nm_filter.cmake
                ${_core_app_nested_toolchain_defs}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nm_symbol_missing.cmake)
        add_test(NAME test_core_app_nm_symbol_missing_unsupported
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
                -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
                -DNETWORK_TRANSPORT=${_core_app_net_transport}
                -DCONTRACT_BUILD_ROOT=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_nm_symbol_missing_unsupported
                -DNM=${CMAKE_COMMAND}
                -DTARGET_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_target_contract.cmake
                -DNM_WRAPPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nm_filter.cmake
                ${_core_app_nested_toolchain_defs}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_nm_symbol_missing.cmake)
        # The unique preflight token also maps the CMake < 3.29 FATAL_ERROR
        # fallback to SKIP; wrapped-contract UNVERIFIED output cannot match it.
        set_tests_properties(test_core_app_nm_symbol_missing
            test_core_app_nm_symbol_missing_unsupported PROPERTIES
            LABELS "headless;core_app;platform_contract"
            SKIP_RETURN_CODE 77
            SKIP_REGULAR_EXPRESSION "CORE_APP_NM_NEGATIVE_UNAVAILABLE")
    endif()

    add_executable(test_core_app_assets tests/test_core_app_assets.c)
    set_property(TARGET test_core_app_assets PROPERTY C_STANDARD 11)
    target_include_directories(test_core_app_assets PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_core_app_assets PRIVATE
        CORE_APP_ASSET_BAKE_EXECUTABLE="$<TARGET_FILE:core_app_asset_bake>"
        CORE_APP_FORMAL_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app")
    target_link_libraries(test_core_app_assets PRIVATE core_app_runtime m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_core_app_assets PRIVATE CORE_APP_TEST_WRAP_FS=1)
        target_link_options(test_core_app_assets PRIVATE
            "-Wl,--wrap=fsync" "-Wl,--wrap=write" "-Wl,--wrap=rename")
    endif()
    add_dependencies(test_core_app_assets core_app_asset_bake)
    add_test(NAME test_core_app_assets COMMAND test_core_app_assets)
    add_executable(test_core_app_assets_launch_diagnostic tests/test_core_app_assets.c)
    set_property(TARGET test_core_app_assets_launch_diagnostic PROPERTY C_STANDARD 11)
    target_include_directories(test_core_app_assets_launch_diagnostic PRIVATE ${TEST_INCLUDE_DIRS})
    set(CORE_APP_MISSING_BAKER
        "${CMAKE_CURRENT_BINARY_DIR}/core_app_asset_bake_diagnostic_missing${CMAKE_EXECUTABLE_SUFFIX}")
    target_compile_definitions(test_core_app_assets_launch_diagnostic PRIVATE
        CORE_APP_ASSET_BAKE_EXECUTABLE="${CORE_APP_MISSING_BAKER}"
        CORE_APP_FORMAL_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app")
    target_link_libraries(test_core_app_assets_launch_diagnostic PRIVATE core_app_runtime m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_core_app_assets_launch_diagnostic PRIVATE
            CORE_APP_TEST_WRAP_FS=1)
        target_link_options(test_core_app_assets_launch_diagnostic PRIVATE
            "-Wl,--wrap=fsync" "-Wl,--wrap=write" "-Wl,--wrap=rename")
    endif()
    add_test(NAME test_core_app_baker_diagnostics
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DCORE_APP_ASSET_BAKE=$<TARGET_FILE:core_app_asset_bake>
            -DCORE_APP_ASSET_TEST=$<TARGET_FILE:test_core_app_assets>
            -DCORE_APP_ASSET_LAUNCH_TEST=$<TARGET_FILE:test_core_app_assets_launch_diagnostic>
            -DCORE_APP_MISSING_BAKER=${CORE_APP_MISSING_BAKER}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_baker_diagnostics
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_baker_diagnostics.cmake)
    add_test(NAME test_core_app_formal_asset_tracking
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DGIT_EXECUTABLE=${BREAK_GIT_EXECUTABLE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_formal_assets.cmake)
    add_test(NAME test_core_app_checkout_attributes
        COMMAND ${CMAKE_COMMAND}
            -DREPOSITORY_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DGIT_EXECUTABLE=${BREAK_GIT_EXECUTABLE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_checkout_attributes.cmake)
    add_test(NAME test_core_app_checkout_attributes_dangling
        COMMAND ${CMAKE_COMMAND}
            -DREPOSITORY_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DCHECKOUT_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_checkout_attributes.cmake
            -DFORMAL_ASSET_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_formal_assets.cmake
            -DNAMING_CONTRACT=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_naming_contract.cmake
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DPLAN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/superpowers/plans/2026-11-03-core-app-integration.md
            -DDESIGN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/design/core_app_integration.md
            -DGIT_EXECUTABLE=${BREAK_GIT_EXECUTABLE}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_checkout_dangling
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_checkout_attributes_dangling.cmake)
    add_test(NAME test_core_app_naming_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DREPOSITORY_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DPLAN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/superpowers/plans/2026-11-03-core-app-integration.md
            -DDESIGN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/design/core_app_integration.md
            -DGIT_EXECUTABLE=${BREAK_GIT_EXECUTABLE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_naming_contract.cmake)
    add_test(NAME test_core_app_vfs_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_vfs_contract.cmake)
    set_tests_properties(test_core_app_vfs_contract PROPERTIES
        LABELS "headless;core_app")
    add_test(NAME test_repo_naming_contract
        COMMAND ${CMAKE_COMMAND}
            -DREPOSITORY_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -DSTAGE=4
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_repo_naming_contract.cmake)
    set_tests_properties(test_repo_naming_contract PROPERTIES
        LABELS "headless;platform_contract")
    set_tests_properties(test_core_app_assets test_core_app_baker_diagnostics
        test_core_app_formal_asset_tracking test_core_app_checkout_attributes
        test_core_app_checkout_attributes_dangling test_core_app_naming_contract
        PROPERTIES LABELS "headless;core_app;assets")
    set_tests_properties(test_core_app_nm_missing test_core_app_nm_unsupported
        test_core_app_formal_asset_tracking test_core_app_naming_contract
        PROPERTIES
            SKIP_RETURN_CODE 77
            SKIP_REGULAR_EXPRESSION "UNVERIFIED: core_app symbol scan skipped:|CORE_APP_TRACKING_UNVERIFIED")
    # The exact prefix also maps the pre-3.29 FATAL_ERROR fallback to SKIP.
    set_tests_properties(test_core_app_checkout_attributes PROPERTIES
        SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "UNVERIFIED: core_app checkout attribute probe skipped:")
    # A wrapped-contract skip must fail; only fixture capability may skip.
    set_tests_properties(test_core_app_checkout_attributes_dangling PROPERTIES
        SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "UNVERIFIED: core_app dangling [.]git fixture skipped:")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../.git")
        add_test(NAME test_core_app_contract_compat
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DREPOSITORY_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DPLAN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/superpowers/plans/2026-11-03-core-app-integration.md
                -DDESIGN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/design/core_app_integration.md
                -DGIT_EXECUTABLE=${BREAK_GIT_EXECUTABLE}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
                -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
                -DNETWORK_TRANSPORT=${_core_app_net_transport}
                -DCTEST_EXECUTABLE=${CMAKE_CTEST_COMMAND}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_contract_compat
                -DNM=${CMAKE_NM}
                -DNM_CAPABLE=${_core_app_nm_capable}
                "-DNESTED_CTEST_CONFIG=$<CONFIG>"
                ${_core_app_nested_toolchain_defs}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_contract_compat.cmake)
        set_tests_properties(test_core_app_contract_compat PROPERTIES
            LABELS "headless;core_app;platform_contract" TIMEOUT 300)
        add_test(NAME test_core_app_ctest_config_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DREPOSITORY_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DPLAN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/superpowers/plans/2026-11-03-core-app-integration.md
                -DDESIGN_FILE=${CMAKE_CURRENT_SOURCE_DIR}/../docs/design/core_app_integration.md
                -DGIT_EXECUTABLE=${BREAK_GIT_EXECUTABLE}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNETWORK_ENABLED=${CORE_APP_ENABLE_NETWORK}
                -DCRASH_ENABLED=${BREAK_ENABLE_CRASH}
                -DNETWORK_TRANSPORT=${_core_app_net_transport}
                -DCTEST_EXECUTABLE=${CMAKE_CTEST_COMMAND}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_ctest_config_contract
                -DNM=${CMAKE_NM}
                -DNM_CAPABLE=${_core_app_nm_capable}
                "-DNESTED_CTEST_CONFIG=$<CONFIG>"
                ${_core_app_nested_toolchain_defs}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_ctest_config_contract.cmake)
        # Five nested configure+build+CTest runs; macOS CI takes 340-570 s
        # under --parallel 4, so 600 s timed out on two runs.
        set_tests_properties(test_core_app_ctest_config_contract PROPERTIES
            LABELS "headless;core_app;platform_contract" TIMEOUT 1200)
    endif()

    set(_core_app_lifecycle_fault_library "")
    set(_core_app_lifecycle_fault_supported FALSE)
    set(_core_app_lifecycle_sanitizer_preload "")
    set(_core_app_crash_sanitizer_preload "")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(core_app_lifecycle_preload SHARED
            tests/test_core_app_lifecycle_preload.c)
        set_property(TARGET core_app_lifecycle_preload PROPERTY C_STANDARD 11)
        target_link_libraries(core_app_lifecycle_preload PRIVATE ${CMAKE_DL_LIBS})
        if(ENGINE_USE_TSAN)
            target_compile_options(core_app_lifecycle_preload PRIVATE -fno-sanitize=thread)
            target_link_options(core_app_lifecycle_preload PRIVATE -fno-sanitize=thread)
        endif()
        add_dependencies(core_app core_app_lifecycle_preload)
        set(_core_app_lifecycle_fault_library $<TARGET_FILE:core_app_lifecycle_preload>)
        set(_core_app_lifecycle_fault_supported TRUE)
        if(ENGINE_USE_ASAN)
            execute_process(COMMAND ${CMAKE_C_COMPILER} -print-file-name=libasan.so.8
                OUTPUT_VARIABLE _core_app_lifecycle_sanitizer_preload
                OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(NOT EXISTS "${_core_app_lifecycle_sanitizer_preload}")
                set(_core_app_lifecycle_sanitizer_preload "")
            endif()
        endif()
        if((ENGINE_USE_ASAN OR ENGINE_USE_TSAN) AND NOT (ENGINE_USE_ASAN AND ENGINE_USE_TSAN))
            if(ENGINE_USE_ASAN)
                set(_core_app_crash_sanitizer_library libasan.so.8)
            else()
                set(_core_app_crash_sanitizer_library libtsan.so.2)
            endif()
            execute_process(COMMAND ${CMAKE_C_COMPILER}
                -print-file-name=${_core_app_crash_sanitizer_library}
                OUTPUT_VARIABLE _core_app_crash_sanitizer_preload
                OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(NOT EXISTS "${_core_app_crash_sanitizer_preload}")
                set(_core_app_crash_sanitizer_preload "")
            endif()
        endif()
    endif()
    add_test(NAME test_core_app_lifecycle_load_unload
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/load_unload.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle
            -DFAULT_LIBRARY=${_core_app_lifecycle_fault_library}
            -DFAULT_SUPPORTED=${_core_app_lifecycle_fault_supported}
            -DSANITIZER_PRELOAD=${_core_app_lifecycle_sanitizer_preload}
            -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_load_unload PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 180)

    foreach(_core_app_input_mode IN ITEMS key touch cancel)
        add_test(NAME test_core_app_lifecycle_input_${_core_app_input_mode}
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DCOMPARE_SHOT=${_core_app_gpu_compare_shot}
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_input_${_core_app_input_mode}
                -DINPUT_MODE=${_core_app_input_mode}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
        set_tests_properties(test_core_app_lifecycle_input_${_core_app_input_mode} PROPERTIES
            LABELS "headless;core_app;lifecycle" TIMEOUT 120)
    endforeach()

    add_test(NAME test_core_app_lifecycle_script_flow
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_script_flow
            -DSCRIPT_MODE=flow
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_script_flow PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_lifecycle_simulation
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_simulation
            -DSIM_MODE=chase
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_simulation PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_level_users_vehicle
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_level_users_vehicle.scenario
            -DLOG=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_level_users_vehicle.log
            -DVIEW_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_level_users_vehicle_view.scenario
            -DVIEW_LOG=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_level_users_vehicle_view.log
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_level_users_vehicle
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_level_users_vehicle.cmake)
    set_tests_properties(test_core_app_level_users_vehicle PROPERTIES
        LABELS "headless;core_app" TIMEOUT 120)
    add_test(NAME test_core_app_level_users_area
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_level_users_area.scenario
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_level_users_area
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_level_users_area.cmake)
    set_tests_properties(test_core_app_level_users_area PROPERTIES
        LABELS "headless;core_app" TIMEOUT 120)
    add_test(NAME test_core_app_level_users_item
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_level_users_item.scenario
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_level_users_item
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_level_users_item.cmake)
    set_tests_properties(test_core_app_level_users_item PROPERTIES
        LABELS "headless;core_app" TIMEOUT 120)
    add_test(NAME test_core_app_lifecycle_locomotion
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_locomotion
            -DSIM_MODE=locomotion
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_locomotion PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_lifecycle_facial
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_facial
            -DSIM_MODE=facial
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_facial PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_lifecycle_vehicle
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_vehicle
            -DSIM_MODE=vehicle
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_vehicle PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_lifecycle_ragdoll
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_ragdoll
            -DSIM_MODE=ragdoll
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_ragdoll PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_lifecycle_render_record
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_render_record
            -DSIM_MODE=render
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_render_record PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_test(NAME test_core_app_lifecycle_roundtrip
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_lifecycle_roundtrip
            -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
            -DSIM_MODE=roundtrip
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_lifecycle.cmake)
    set_tests_properties(test_core_app_lifecycle_roundtrip PROPERTIES
        LABELS "headless;core_app;lifecycle" TIMEOUT 120)

    add_executable(test_core_app_identity_shared tests/test_core_app_identity_shared.c
        apps/core_app/core_app_identity_shared.c src/platform/keyring_lock.c
        src/platform/platform_fs.c)
    set_property(TARGET test_core_app_identity_shared PROPERTY C_STANDARD 11)
    target_include_directories(test_core_app_identity_shared PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_core_app_identity_shared PRIVATE
        CORE_APP_IDENTITY_SHARED_TESTING=1)
    if(TARGET break_crypto)
        target_compile_definitions(test_core_app_identity_shared PRIVATE SHARED_TEST_HAVE_CRYPTO=1)
        target_link_libraries(test_core_app_identity_shared PRIVATE break_crypto)
    endif()
    add_test(NAME test_core_app_identity_shared COMMAND test_core_app_identity_shared)
    set_tests_properties(test_core_app_identity_shared PROPERTIES
        LABELS "headless;core_app" TIMEOUT 60)
    find_program(CORE_APP_IDENTITY_SHARED_ZIG_EXECUTABLE NAMES zig)
    set(core_app_identity_shared_zig_arg)
    if(CORE_APP_IDENTITY_SHARED_ZIG_EXECUTABLE)
        set(core_app_identity_shared_zig_arg
            "-DZIG_EXECUTABLE=${CORE_APP_IDENTITY_SHARED_ZIG_EXECUTABLE}")
    endif()
    add_test(NAME test_core_app_identity_shared_windows_contract
        COMMAND ${CMAKE_COMMAND}
            -DSHARED_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app/core_app_identity_shared.c
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_identity_shared_windows_contract
            ${core_app_identity_shared_zig_arg}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_identity_shared_windows.cmake)
    set_tests_properties(test_core_app_identity_shared_windows_contract PROPERTIES
        LABELS "headless;core_app;platform_contract" TIMEOUT 180)
    if(UNIX)
        add_executable(test_core_app_identity_shared_process
            tests/test_core_app_identity_shared_process.c
            apps/core_app/core_app_identity_shared.c src/platform/keyring_lock.c
            src/platform/platform_fs.c)
        set_property(TARGET test_core_app_identity_shared_process PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_identity_shared_process PRIVATE ${TEST_INCLUDE_DIRS})
    endif()

    if(UNIX AND TARGET break_net AND BREAK_ENABLE_CRYPTO)
        add_executable(test_core_app_identity_directory_store
            tests/test_core_app_identity_directory_store.c
            apps/core_app/core_app_identity_directory_store.c
            src/platform/keyring_lock.c src/platform/platform_fs.c)
        set_property(TARGET test_core_app_identity_directory_store PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_identity_directory_store PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_core_app_identity_directory_store PRIVATE
            CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING=1)
        target_link_libraries(test_core_app_identity_directory_store PRIVATE break_net m)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            target_compile_definitions(test_core_app_identity_directory_store PRIVATE
                CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS=1)
            target_link_options(test_core_app_identity_directory_store PRIVATE
                "-Wl,--wrap=fsync" "-Wl,--wrap=rename")
        endif()
        add_test(NAME test_core_app_identity_directory_store
            COMMAND test_core_app_identity_directory_store)
        set_tests_properties(test_core_app_identity_directory_store PROPERTIES
            LABELS "headless;core_app;identity-directory" TIMEOUT 60)

        add_executable(test_core_app_identity_directory_store_process
            tests/test_core_app_identity_directory_store_process.c
            apps/core_app/core_app_identity_directory_store.c
            src/platform/keyring_lock.c src/platform/platform_fs.c)
        set_property(TARGET test_core_app_identity_directory_store_process PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_identity_directory_store_process PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_core_app_identity_directory_store_process PRIVATE break_net m)
        add_test(NAME test_core_app_identity_directory_store_process
            COMMAND test_core_app_identity_directory_store_process)
        set_tests_properties(test_core_app_identity_directory_store_process PROPERTIES
            LABELS "headless;core_app;identity-directory" TIMEOUT 60)

        find_program(CORE_APP_IDENTITY_DIRECTORY_OPENSSL_EXECUTABLE NAMES openssl REQUIRED)
        set(_identity_directory_cert_dir
            ${CMAKE_CURRENT_BINARY_DIR}/core_app_identity_directory_test_certs)
        set(_identity_directory_cert_outputs
            ${_identity_directory_cert_dir}/ca.pem
            ${_identity_directory_cert_dir}/server.pem
            ${_identity_directory_cert_dir}/server.key
            ${_identity_directory_cert_dir}/client.pem
            ${_identity_directory_cert_dir}/client.key
            ${_identity_directory_cert_dir}/no-ip-server.pem
            ${_identity_directory_cert_dir}/no-ip-server.key
            ${_identity_directory_cert_dir}/wrong-client.pem
            ${_identity_directory_cert_dir}/wrong-client.key)
        add_custom_command(OUTPUT ${_identity_directory_cert_outputs}
            COMMAND ${CMAKE_COMMAND}
                -DOPENSSL_EXECUTABLE=${CORE_APP_IDENTITY_DIRECTORY_OPENSSL_EXECUTABLE}
                -DOUTPUT_DIR=${_identity_directory_cert_dir}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/make_identity_directory_certs.cmake
            DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/make_identity_directory_certs.cmake
            COMMENT "Generating temporary identity-directory test certificates")
        # The certificates are short-lived, and add_custom_command only looks
        # at timestamps, so a build tree older than the validity window would
        # keep serving expired certificates and fail every TLS test. This
        # target re-checks the remaining validity on every build and
        # regenerates when it runs short.
        add_custom_target(core_app_identity_directory_test_certs
            COMMAND ${CMAKE_COMMAND}
                -DOPENSSL_EXECUTABLE=${CORE_APP_IDENTITY_DIRECTORY_OPENSSL_EXECUTABLE}
                -DOUTPUT_DIR=${_identity_directory_cert_dir}
                -DCHECK_ONLY=ON
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/make_identity_directory_certs.cmake
            DEPENDS ${_identity_directory_cert_outputs}
            VERBATIM)
        add_executable(core_app_identity_directory_test
            apps/core_app/core_app_identity_directory_main.c
            apps/core_app/core_app_identity_directory_server.c
            apps/core_app/core_app_identity_directory_store.c
            src/platform/keyring_lock.c src/platform/platform_fs.c)
        set_property(TARGET core_app_identity_directory_test PROPERTY C_STANDARD 11)
        target_include_directories(core_app_identity_directory_test PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(core_app_identity_directory_test PRIVATE
            CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING=1)
        target_link_libraries(core_app_identity_directory_test PRIVATE break_net m)
        add_executable(test_core_app_identity_directory_server
            tests/test_core_app_identity_directory_server.c
            apps/core_app/core_app_identity_directory_server.c
            apps/core_app/core_app_identity_directory_store.c
            src/platform/keyring_lock.c src/platform/platform_fs.c)
        set_property(TARGET test_core_app_identity_directory_server PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_identity_directory_server PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_core_app_identity_directory_server PRIVATE
            CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR="${_identity_directory_cert_dir}"
            CORE_APP_IDENTITY_DIRECTORY_TEST_EXECUTABLE="$<TARGET_FILE:core_app_identity_directory_test>"
            CORE_APP_IDENTITY_DIRECTORY_RELEASE_EXECUTABLE="$<TARGET_FILE:core_app_identity_directory>")
        target_link_libraries(test_core_app_identity_directory_server PRIVATE
            break_net_test OpenSSL::SSL OpenSSL::Crypto m)
        add_dependencies(test_core_app_identity_directory_server
            core_app_identity_directory_test_certs core_app_identity_directory_test
            core_app_identity_directory)
        add_test(NAME test_core_app_identity_directory_server
            COMMAND test_core_app_identity_directory_server)
        set_tests_properties(test_core_app_identity_directory_server PROPERTIES
            LABELS "headless;core_app;identity-directory;network;snowflake;tls"
            TIMEOUT 90)

        add_executable(test_break_identity_directory_cache
            tests/test_break_identity_directory_cache.c)
        set_property(TARGET test_break_identity_directory_cache PROPERTY C_STANDARD 11)
        target_include_directories(test_break_identity_directory_cache PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_identity_directory_cache PRIVATE break_net m)
        add_test(NAME test_break_identity_directory_cache
            COMMAND test_break_identity_directory_cache)
        set_tests_properties(test_break_identity_directory_cache PROPERTIES
            LABELS "headless;network;snowflake;identity-directory" TIMEOUT 60)

        add_executable(test_break_identity_directory_client
            tests/test_break_identity_directory_client.c
            apps/core_app/core_app_identity_directory_server.c
            apps/core_app/core_app_identity_directory_store.c
            src/platform/keyring_lock.c src/platform/platform_fs.c src/platform/time.c)
        set_property(TARGET test_break_identity_directory_client PROPERTY C_STANDARD 11)
        target_include_directories(test_break_identity_directory_client PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_identity_directory_client PRIVATE
            CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR="${_identity_directory_cert_dir}"
            BREAK_PLATFORM_TIME_TESTING=1 _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_break_identity_directory_client PRIVATE
            break_net_test OpenSSL::SSL OpenSSL::Crypto m)
        add_dependencies(test_break_identity_directory_client
            core_app_identity_directory_test_certs)
        add_test(NAME test_break_identity_directory_client
            COMMAND test_break_identity_directory_client)
        set_tests_properties(test_break_identity_directory_client PROPERTIES
            LABELS "headless;network;snowflake;identity-directory;tls" TIMEOUT 90)

        add_executable(test_core_app_identity_remote
            tests/test_core_app_identity_remote.c
            apps/core_app/core_app_identity_remote.c
            apps/core_app/core_app_identity_directory_server.c
            apps/core_app/core_app_identity_directory_store.c
            src/platform/keyring_lock.c src/platform/platform_fs.c src/platform/time.c)
        set_property(TARGET test_core_app_identity_remote PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_identity_remote PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_core_app_identity_remote PRIVATE
            CORE_APP_IDENTITY_REMOTE_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR="${_identity_directory_cert_dir}"
            _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_core_app_identity_remote PRIVATE
            break_net_test OpenSSL::SSL OpenSSL::Crypto m)
        add_dependencies(test_core_app_identity_remote
            core_app_identity_directory_test_certs)
        add_test(NAME test_core_app_identity_remote
            COMMAND test_core_app_identity_remote)
        set_tests_properties(test_core_app_identity_remote PROPERTIES
            LABELS "headless;core_app;network;snowflake;identity-directory;tls" TIMEOUT 90)
    endif()

    add_library(core_app_runtime_test STATIC
        apps/core_app/core_app.c
        apps/core_app/core_app_audio.c
        apps/core_app/core_app_voice.c
        apps/core_app/core_app_render.c
        apps/core_app/core_app_checkpoint.c
        apps/core_app/core_app_simulation.c)
    set_property(TARGET core_app_runtime_test PROPERTY C_STANDARD 11)
    target_include_directories(core_app_runtime_test PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(core_app_runtime_test PRIVATE
        CORE_APP_TESTING=1
        CORE_APP_NET_TRANSPORT=$<BOOL:${_core_app_net_transport}>)
    target_link_libraries(core_app_runtime_test PUBLIC
        engine break_kernel core_app_input break_ai break_flow break_lua_test
        break_kernel_lua runtime_core break_console core_app_movie)

    add_executable(test_core_app_runtime tests/test_core_app_runtime.c
        apps/core_app/core_app_gpu.c
        apps/core_app/core_app_mesh.c)
    target_include_directories(test_core_app_runtime PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_core_app_runtime PRIVATE core_app_runtime_test m)
    target_link_libraries(test_core_app_runtime PRIVATE engine)
    engine_link_rhi_backend(test_core_app_runtime)
    target_compile_definitions(test_core_app_runtime PRIVATE
        CORE_APP_TESTING=1
        BREAK_LUA_TESTING=1
        CORE_APP_SOURCE_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app"
        CORE_APP_NET_TRANSPORT=$<BOOL:${_core_app_net_transport}>)
    add_test(NAME test_core_app_runtime COMMAND test_core_app_runtime)
    set_tests_properties(test_core_app_runtime PROPERTIES
        LABELS "headless;core_app" TIMEOUT 60)

    add_executable(test_core_app_voice tests/test_core_app_voice.c)
    target_include_directories(test_core_app_voice PRIVATE ${TEST_INCLUDE_DIRS})
    # runtime_core references profiler_* from engine (the bus records drops),
    # and core_app_runtime lists runtime_core after engine; repeating both
    # here resolves them in single-pass archive linkers (GNU ld).
    target_link_libraries(test_core_app_voice PRIVATE core_app_runtime runtime_core engine m Threads::Threads)
    add_test(NAME test_core_app_voice COMMAND test_core_app_voice)
    set_tests_properties(test_core_app_voice PROPERTIES
        LABELS "headless;core_app;audio" TIMEOUT 300)

    add_executable(test_core_app_mesh tests/test_core_app_mesh.c
        apps/core_app/core_app_mesh.c src/math/math.c)
    target_include_directories(test_core_app_mesh PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_core_app_mesh PRIVATE m)
    add_test(NAME test_core_app_mesh COMMAND test_core_app_mesh)
    set_tests_properties(test_core_app_mesh PROPERTIES
        LABELS "headless;core_app" TIMEOUT 60)

    add_executable(test_core_app_network tests/test_core_app_network.c src/core/clock_offset.c)
    target_include_directories(test_core_app_network PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_core_app_network PRIVATE core_app_network m)
    add_test(NAME test_core_app_network COMMAND test_core_app_network)
    set_tests_properties(test_core_app_network PROPERTIES
        LABELS "headless;core_app;network" TIMEOUT 60)

    # Offline determinism and (without the transport) a symbol scan proving
    # the offline executable links no network code.
    add_test(NAME test_core_app_network_offline
        COMMAND ${CMAKE_COMMAND}
            -DMODE=offline
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_offline
            -DNETWORK_TRANSPORT=${_core_app_net_transport}
            -DNM=${CMAKE_NM}
            -DNM_CAPABLE=${_core_app_nm_capable}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
    set_tests_properties(test_core_app_network_offline PROPERTIES
        LABELS "headless;core_app;network" TIMEOUT 300 SKIP_RETURN_CODE 77)
    if(_core_app_net_transport AND NOT WIN32)
        # Real TLS + AUTH-v2 loopback against the real core_app process.
        add_executable(test_core_app_net_client tests/test_core_app_net_client.c
            src/network/network.c src/core/clock_offset.c src/core/trace_core_app.c
            src/physics/physics_replay_context.c src/physics/physics_sync.c
            src/physics/physics.c src/physics/character.c
            src/physics/bvh.c src/math/math.c src/core/log.c src/platform/time.c)
        set_property(TARGET test_core_app_net_client PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_net_client PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(test_core_app_net_client PRIVATE _POSIX_C_SOURCE=200809L)
        target_link_libraries(test_core_app_net_client PRIVATE core_app_network break_combat
            break_projectile_session break_net core_app_character_prediction break_online m)
        add_executable(test_core_app_remote_aspect tests/test_core_app_remote_aspect.c)
        set_property(TARGET test_core_app_remote_aspect PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_remote_aspect PRIVATE
            ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
        target_link_libraries(test_core_app_remote_aspect PRIVATE
            core_app_remote_aspect core_app_remote_combat m)
        add_test(NAME test_core_app_remote_aspect COMMAND test_core_app_remote_aspect)
        set_tests_properties(test_core_app_remote_aspect PROPERTIES
            LABELS "headless;core_app;combat;aspect" TIMEOUT 30)
        add_library(core_app_remote_test STATIC EXCLUDE_FROM_ALL apps/core_app/core_app_remote.c
            apps/core_app/core_app_remote_input.c apps/core_app/core_app_voice.c)
        set_property(TARGET core_app_remote_test PROPERTY C_STANDARD 11)
        target_include_directories(core_app_remote_test PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
        target_link_libraries(core_app_remote_test PUBLIC
            break_net break_ecs_replication break_projectile_session core_app_network engine
            core_app_input core_app_remote_combat core_app_remote_aspect break_online
            core_app_character_prediction core_app_remote_voice)
        target_compile_definitions(core_app_remote_test PUBLIC CORE_APP_REMOTE_TESTING=1)
        target_compile_definitions(core_app_remote_test PRIVATE
            CORE_APP_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
        add_executable(test_core_app_remote_driver tests/test_core_app_remote_driver.c)
        set_property(TARGET test_core_app_remote_driver PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_remote_driver PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(test_core_app_remote_driver PRIVATE core_app_remote_test core_app_network break_net
            core_app_character_prediction engine m runtime_core engine)
        target_compile_definitions(test_core_app_remote_driver PRIVATE
            CORE_APP_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
        add_executable(test_core_app_remote_peer tests/test_core_app_remote_peer.c)
        set_property(TARGET test_core_app_remote_peer PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_remote_peer PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(test_core_app_remote_peer PRIVATE BREAK_NET_TESTING=1)
        target_link_libraries(test_core_app_remote_peer PRIVATE
            break_net_test core_app_network break_ecs_replication break_projectile_replica
            break_combat break_online m)
        add_test(NAME test_core_app_network_remote_auth
            COMMAND ${CMAKE_COMMAND}
                -DMODE=auth
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_auth
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DOPENSSL_EXECUTABLE=${OPENSSL_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote.cmake)
        set_tests_properties(test_core_app_network_remote_auth PROPERTIES
            LABELS "network;snowflake;core_app;tls" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_world
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_world
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_reload.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DOPENSSL_EXECUTABLE=${OPENSSL_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote.cmake)
        set_tests_properties(test_core_app_network_remote_world PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_projectile
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile.cmake)
        set_tests_properties(test_core_app_network_remote_projectile PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_combat
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_combat
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_combat.cmake)
        set_tests_properties(test_core_app_network_remote_combat PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_uplink
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_uplink
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_uplink.cmake)
        set_tests_properties(test_core_app_network_remote_voice_uplink PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_upload
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_upload
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_upload.cmake)
        set_tests_properties(test_core_app_network_remote_voice_upload PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_mix
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_mix
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice.cmake)
        set_tests_properties(test_core_app_network_remote_voice_mix PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_server
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_server
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_server.cmake)
        set_tests_properties(test_core_app_network_remote_voice_server PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_server_playback
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_server_playback
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_server_playback.cmake)
        set_tests_properties(test_core_app_network_remote_voice_server_playback PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_server_null
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_server_null
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_server_null.cmake)
        set_tests_properties(test_core_app_network_remote_voice_server_null PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_remote_voice_playback_unit
                 COMMAND test_core_app_remote_driver --voice-playback-self-test)
        set_tests_properties(test_core_app_remote_voice_playback_unit PROPERTIES
            LABELS "headless;core_app;voice" TIMEOUT 20)
        add_test(NAME test_core_app_network_remote_voice_playback
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_playback
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_playback.cmake)
        set_tests_properties(test_core_app_network_remote_voice_playback PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_voice_playback_null
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_voice_playback_null
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_playback_null.cmake)
        set_tests_properties(test_core_app_network_remote_voice_playback_null PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_remote_voice_options
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_remote_voice_options
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_voice_options.cmake)
        set_tests_properties(test_core_app_remote_voice_options PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 60)
        add_test(NAME test_core_app_network_remote_combat_aspect
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_combat_aspect
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_combat_aspect.cmake)
        set_tests_properties(test_core_app_network_remote_combat_aspect PROPERTIES
            LABELS "network;snowflake;core_app;combat;aspect" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_combat_aspect_identity
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_combat_aspect_identity
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_combat_aspect_identity.cmake)
        set_tests_properties(test_core_app_network_remote_combat_aspect_identity PROPERTIES
            LABELS "network;snowflake;core_app;combat;aspect" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_aspect_level
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_aspect_level
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_aspect_level.cmake)
        set_tests_properties(test_core_app_network_remote_aspect_level PROPERTIES
            LABELS "network;snowflake;core_app;combat;aspect" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_production.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_auto_fire
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_auto_fire_production.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_auto_fire
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_auto_fire.cmake)
        set_tests_properties(test_core_app_network_remote_auto_fire PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire_spread
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_production.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_spread
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DSERVER_SPREAD=1
                -DPYTHON=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_spread PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire_spread_jump
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_jump_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_jump.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_spread_jump
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DSERVER_SPREAD=1
                -DSPREAD_IN_AIR=1
                -DPYTHON=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_spread_jump PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire_crouch
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_crouch_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_production.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_crouch
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DSERVER_SPREAD=1
                -DSPREAD_CROUCH=1
                -DPYTHON=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_crouch PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire_vehicle
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_vehicle_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_vehicle.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_vehicle
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DEXPECT_VEHICLE=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_vehicle PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_revive
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_revive.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_revive
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DEXPECT_REVIVE=1
                -DPYTHON=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_revive PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire_sequence
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_sequence.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_sequence
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DSERVER_SPREAD=1
                -DEXPECT_SPREAD_SEQUENCE=1
                -DPYTHON=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_sequence PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_turn_move
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_turn_move.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_turn_move
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_turn_move.cmake)
        set_tests_properties(test_core_app_network_remote_turn_move PROPERTIES
            LABELS "core_app;network;prediction;snowflake" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_client_view
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_client_view.scenario
                -DEXPECTED_YAW=4294904776
                -DEXPECTED_PITCH=3126
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_client_view
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_client_view.cmake)
        set_tests_properties(test_core_app_network_remote_client_view PROPERTIES
            LABELS "core_app;network;prediction;snowflake" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_client_view_shared_psk
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_client_view.scenario
                -DEXPECTED_YAW=4294904776
                -DEXPECTED_PITCH=3126
                -DDUAL=1
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_client_view_shared_psk
                -DPYTHON=${Python3_EXECUTABLE}
                -DSUPERVISOR=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_vehicle_view_supervisor.py
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_client_view.cmake)
        set_tests_properties(test_core_app_network_remote_client_view_shared_psk PROPERTIES
            LABELS "core_app;network;prediction;snowflake" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_vehicle_view
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_vehicle_view_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_vehicle_view.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_vehicle_view
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DPYTHON=${Python3_EXECUTABLE}
                -DSUPERVISOR=${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_vehicle_view_supervisor.py
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_vehicle_view.cmake)
        set_tests_properties(test_core_app_network_remote_vehicle_view PROPERTIES
            LABELS "network;snowflake;core_app;prediction" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_level_user_move
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_level_user_move.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_level_user_move
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_level_user_move.cmake)
        set_tests_properties(test_core_app_network_remote_level_user_move PROPERTIES
            LABELS "network;snowflake;core_app;prediction" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_level_user_item
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_level_user_item_server.scenario
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_level_user_item.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_level_user_item
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_level_user_item.cmake)
        set_tests_properties(test_core_app_network_remote_level_user_item PROPERTIES
            LABELS "network;snowflake;core_app;prediction" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_input_fire_peer
            COMMAND ${CMAKE_COMMAND}
                -DPEER_MODE=fire
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_single.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_peer
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_peer PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 60)
        add_test(NAME test_core_app_network_remote_input_fire_reload
            COMMAND ${CMAKE_COMMAND}
                -DPEER_MODE=fire_reload
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_reload.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_reload
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_reload PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 60)
        add_test(NAME test_core_app_network_remote_input_fire_timeout
            COMMAND ${CMAKE_COMMAND}
                -DPEER_MODE=fire_timeout
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_single.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_timeout
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_timeout PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 60)
        foreach(remote_fire_mode IN ITEMS trace_sent stale zero_frame)
            add_test(NAME test_core_app_network_remote_input_fire_${remote_fire_mode}
                COMMAND ${CMAKE_COMMAND}
                    -DPEER_MODE=fire_${remote_fire_mode}
                    -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                    -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                    -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_single.scenario
                    -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                    -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_${remote_fire_mode}
                    -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                    -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
            set_tests_properties(test_core_app_network_remote_input_fire_${remote_fire_mode}
                PROPERTIES LABELS "network;snowflake;core_app;combat" TIMEOUT 60)
        endforeach()
        add_test(NAME test_core_app_network_remote_input_fire_eof
            COMMAND ${CMAKE_COMMAND}
                -DPEER_MODE=fire_eof
                -DREMOTE_PEER=$<TARGET_FILE:test_core_app_remote_peer>
                -DREMOTE_CLIENT=$<TARGET_FILE:test_core_app_remote_driver>
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_single.scenario
                -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_eof
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
        set_tests_properties(test_core_app_network_remote_input_fire_eof PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 60)
        add_test(NAME test_core_app_network_remote_projectile_production
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile_production.cmake)
        set_tests_properties(test_core_app_network_remote_projectile_production PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_projectile_production_aspect_identity
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_view_server.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production_aspect_identity
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DASPECT_IDENTITY=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile_production.cmake)
        set_tests_properties(test_core_app_network_remote_projectile_production_aspect_identity PROPERTIES
            LABELS "network;snowflake;core_app;combat;aspect" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_projectile_production_reload
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_projectile_lifecycle.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production_reload
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DRELOAD=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile_production.cmake)
        set_tests_properties(test_core_app_network_remote_projectile_production_reload PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_projectile_production_inflight
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_projectile_lifecycle.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production_inflight
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DRELOAD=0
                -DINFLIGHT=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile_production.cmake)
        set_tests_properties(test_core_app_network_remote_projectile_production_inflight PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_remote_projectile_production_lethal
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production_lethal
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -DLETHAL=1
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile_production.cmake)
        set_tests_properties(test_core_app_network_remote_projectile_production_lethal PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        foreach(_identity_directory_mode IN ITEMS remote recovery concurrent)
            add_test(NAME test_core_app_network_identity_directory_${_identity_directory_mode}
                COMMAND "${Python3_EXECUTABLE}"
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_identity_directory_remote.py
                    --mode ${_identity_directory_mode}
                    --work-dir ${CMAKE_CURRENT_BINARY_DIR}/core_app_network_identity_directory_${_identity_directory_mode}
                    --directory $<TARGET_FILE:core_app_identity_directory>
                    --core-app $<TARGET_FILE:core_app>
                    --net-client $<TARGET_FILE:test_core_app_net_client>)
            set_tests_properties(test_core_app_network_identity_directory_${_identity_directory_mode}
                PROPERTIES LABELS "network;snowflake;core_app;identity_directory" TIMEOUT 180)
        endforeach()
        add_test(NAME test_core_app_network_loopback
            COMMAND ${CMAKE_COMMAND}
                -DMODE=loopback
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_loopback
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_loopback PROPERTIES
            LABELS "network;snowflake;core_app" TIMEOUT 180)
        add_test(NAME test_core_app_network_aspect
            COMMAND ${CMAKE_COMMAND}
                -DMODE=aspect
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_aspect
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_aspect PROPERTIES
            LABELS "network;snowflake;core_app;aspect" TIMEOUT 180)
        add_test(NAME test_core_app_network_aspect_identity
            COMMAND ${CMAKE_COMMAND}
                -DMODE=aspect_identity
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_aspect_identity
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_aspect_identity PROPERTIES
            LABELS "network;snowflake;core_app;aspect" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_combat_reload.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_origin_tamper
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_origin_tamper
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_origin_tamper
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_combat_reload.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_origin_tamper PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_projectile
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_projectile
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_projectile PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_projectile_spread_tamper
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_projectile_spread_tamper
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile_spread_tamper
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_projectile_spread_tamper PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_revive
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_revive
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_revive
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_revive PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_projectile_spread
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_projectile_spread
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile_spread
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_projectile_spread PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_spread
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_spread
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_spread
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_spread PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_projectile_origin_tamper
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_projectile_origin_tamper
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile_origin_tamper
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_projectile_origin_tamper PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_projectile_drop
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_projectile_drop
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile_drop
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_projectile_drop PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_combat_projectile_lifecycle
            COMMAND ${CMAKE_COMMAND}
                -DMODE=combat_projectile_lifecycle
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_combat_projectile_lifecycle
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_projectile_lifecycle.scenario
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_combat_projectile_lifecycle PROPERTIES
            LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
        add_test(NAME test_core_app_network_world
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_reliable
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_reliable
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_reliable
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_reliable PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_prediction
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_prediction
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_prediction
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_prediction PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_shared_identity
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DKEYRING=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_shared_identity/server.keyring
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_shared_identity
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network_shared_identity.cmake)
        set_tests_properties(test_core_app_network_shared_identity PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_shared_identity_faults
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DIDENTITY_PROCESS=$<TARGET_FILE:test_core_app_identity_shared_process>
                "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DKEYRING=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_shared_identity_faults/server.keyring
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_shared_identity_faults
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network_shared_identity_faults.cmake)
        set_tests_properties(test_core_app_network_shared_identity_faults PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_prediction_anonymous
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_prediction_anonymous
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_prediction_anonymous
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_prediction_anonymous PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_client_view
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_client_view
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_client_view
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_client_view PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_level_users
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_level_users
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_level_users
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_level_users PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_prediction_context
            COMMAND ${CMAKE_COMMAND}
                -DMODE=prediction_context
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_prediction_context.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_prediction_context
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_prediction_context PROPERTIES
            LABELS "network;snowflake;core_app;prediction" TIMEOUT 180)
        add_test(NAME test_core_app_network_character_prediction
            COMMAND ${CMAKE_COMMAND}
                -DMODE=character_prediction
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_character_prediction
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_character_prediction PROPERTIES
            LABELS "network;snowflake;core_app;prediction" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_reliable_prediction
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_reliable_prediction
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_reliable_prediction
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_reliable_prediction PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_reliable_prediction_interest
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_reliable_prediction_interest
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_reliable_prediction_interest
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_reliable_prediction_interest PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_prediction_interest
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_prediction_interest
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_prediction_interest
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_prediction_interest PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_prediction_identity_self_only
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_prediction_identity_self_only
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_prediction_identity_self_only
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_prediction_identity_self_only PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_reliable_prediction_identity_self_only
            COMMAND ${CMAKE_COMMAND}
                -DMODE=world_reliable_prediction_identity_self_only
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_reliable_prediction_identity_self_only
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_world_reliable_prediction_identity_self_only PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_identity
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_identity
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network_world_identity.cmake)
        set_tests_properties(test_core_app_network_world_identity PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_world_identity_reliable
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_world_identity_reliable
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network_world_identity_reliable.cmake)
        set_tests_properties(test_core_app_network_world_identity_reliable PROPERTIES
            LABELS "network;snowflake;core_app;world" TIMEOUT 180)
        add_test(NAME test_core_app_network_prediction
            COMMAND ${CMAKE_COMMAND}
                -DMODE=prediction
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_prediction
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_prediction PROPERTIES
            LABELS "network;snowflake;core_app;prediction" TIMEOUT 180)
        # one connection, one session: the peer document names exactly one,
        # so trace_merge aligns the two traces with no --session
        add_test(NAME test_core_app_network_single_session
            COMMAND ${CMAKE_COMMAND}
                -DMODE=single
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DTRACE_CONVERT=$<TARGET_FILE:trace_convert>
                -DTRACE_MERGE=$<TARGET_FILE:trace_merge>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_single
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_single_session PROPERTIES
            LABELS "network;snowflake;core_app" TIMEOUT 180)
        # the same single peer against a --keyring-file server
        add_test(NAME test_core_app_network_keyring
            COMMAND ${CMAKE_COMMAND}
                -DMODE=keyring
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_keyring
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_keyring PROPERTIES
            LABELS "network;snowflake;core_app" TIMEOUT 180)
        add_test(NAME test_core_app_network_enrollment
            COMMAND ${CMAKE_COMMAND}
                -DMODE=enrollment
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_enrollment
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_enrollment PROPERTIES
            LABELS "network;snowflake;core_app;security" TIMEOUT 300)
        add_test(NAME test_core_app_network_late_auth
            COMMAND ${CMAKE_COMMAND}
                -DMODE=late_auth
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_late_auth.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_late_auth
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_late_auth PROPERTIES
            LABELS "network;snowflake;core_app" TIMEOUT 180)
        add_test(NAME test_core_app_network_voice
            COMMAND ${CMAKE_COMMAND}
                -DMODE=voice
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_voice
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_voice PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_voice_relay
            COMMAND ${CMAKE_COMMAND}
                -DMODE=voice_relay
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_voice_relay
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_voice_relay PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_voice_relay_off
            COMMAND ${CMAKE_COMMAND}
                -DMODE=voice_relay_off
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_voice_relay_off
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_voice_relay_off PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_voice_mute
            COMMAND ${CMAKE_COMMAND}
                -DMODE=voice_mute
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_voice_mute
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_voice_mute PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_voice_flood
            COMMAND ${CMAKE_COMMAND}
                -DMODE=voice_flood
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_voice_flood
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_voice_flood PROPERTIES
            LABELS "network;snowflake;core_app;voice" TIMEOUT 180)
        add_test(NAME test_core_app_network_start_failure
            COMMAND ${CMAKE_COMMAND}
                -DMODE=start_failure
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario
                -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_start_failure
                -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
                -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_network.cmake)
        set_tests_properties(test_core_app_network_start_failure PROPERTIES
            LABELS "network;snowflake;core_app" TIMEOUT 180)
        # Transport unit test: drives the real hooks against break_net_test so
        # a step held on another thread forces the reactor stop to time out.
        add_executable(test_core_app_net_transport tests/test_core_app_net_transport.c
            apps/core_app/core_app_net_transport.c apps/core_app/core_app_combat.c
            src/network/break_lag_compensation.c apps/core_app/core_app_identity_shared.c
            apps/core_app/core_app_identity_remote.c
            src/network/network.c src/platform/platform_fs.c
            src/platform/keyring_lock.c
            src/core/trace_core_app.c src/core/clock_offset.c
            src/platform/time.c src/physics/physics_sync.c src/physics/physics.c
            src/physics/physics_replay_context.c apps/core_app/core_app_simulation.c
            src/physics/character.c src/physics/bvh.c src/math/math.c src/core/log.c src/core/profiler.c)
        set_property(TARGET test_core_app_net_transport PROPERTY C_STANDARD 11)
        target_include_directories(test_core_app_net_transport PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_core_app_net_transport PRIVATE
            CORE_APP_NET_TRANSPORT=1 CORE_APP_NET_TRANSPORT_TESTING=1
            CORE_APP_IDENTITY_SHARED_TESTING=1 CORE_APP_IDENTITY_REMOTE_TESTING=1
            CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR="${_identity_directory_cert_dir}"
            CORE_APP_IDENTITY_DIRECTORY_EXECUTABLE="$<TARGET_FILE:core_app_identity_directory>"
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200809L
            CORE_APP_TEST_SSL_FIXTURE_DIR=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl)
        add_dependencies(test_core_app_net_transport core_app_identity_directory_test_certs
            core_app_identity_directory core_app_input)
        # runtime_core: the transport publishes reactor events on the bus,
        # and the bus records drops through the engine profiler.
        target_link_libraries(test_core_app_net_transport PRIVATE
            core_app_network core_app_prediction_context core_app_character_prediction
            break_combat break_net_test break_online break_ecs_replication
            runtime_core runtime_world_session_test $<TARGET_FILE:core_app_input>
            m Threads::Threads)
        add_test(NAME test_core_app_net_transport COMMAND test_core_app_net_transport)
        set_tests_properties(test_core_app_net_transport PROPERTIES
            LABELS "network;snowflake;core_app" TIMEOUT 30)
    endif()

    # Real-device capture lanes. These create a window and a device, so they
    # are labelled gpu and report UNAVAILABLE (not a pass) on a host without
    # a display or device.
    # Only a build that actually selected that backend can create it: a
    # headless-only or d3d12-only build has no device for either lane, so
    # registering the test there would report a defect that cannot exist.
    set(_core_app_gpu_backends "")
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "vulkan" OR ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        list(APPEND _core_app_gpu_backends vulkan)
    endif()
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "opengl" OR ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        list(APPEND _core_app_gpu_backends opengl)
    endif()
    foreach(_core_app_gpu_backend IN LISTS _core_app_gpu_backends)
        # Only the OpenGL case compares against the Vulkan capture; the Vulkan
        # case passes an empty value so its script skips the comparison.
        set(_core_app_gpu_compare_shot "")
        if(_core_app_gpu_backend STREQUAL "opengl")
            set(_core_app_gpu_compare_shot
                "${CMAKE_CURRENT_BINARY_DIR}/core_app_gpu_vulkan/gpu.ppm")
        endif()
        add_test(NAME test_core_app_gpu_${_core_app_gpu_backend}
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DBACKEND=${_core_app_gpu_backend}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_gpu_${_core_app_gpu_backend}
                -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_BINARY_DIR}/core_app_gpu_${_core_app_gpu_backend}/gpu.scenario
                -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_gpu.cmake)
        set_tests_properties(test_core_app_gpu_${_core_app_gpu_backend} PROPERTIES
            LABELS "gpu;core_app" TIMEOUT 420 RUN_SERIAL TRUE)
        # The --movie camera hand-over drawn by the device.
        add_test(NAME test_core_app_movie_gpu_${_core_app_gpu_backend}
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DBACKEND=${_core_app_gpu_backend}
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_movie_gpu_${_core_app_gpu_backend}
                -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_movie_gpu.cmake)
        set_tests_properties(test_core_app_movie_gpu_${_core_app_gpu_backend} PROPERTIES
            LABELS "gpu;core_app;movie" TIMEOUT 600 RUN_SERIAL TRUE)
    endforeach()
    # Real audio device lane: opens the default playback device and plays the
    # probe tone. Labelled audio_device (not headless) and skipped with 77 on
    # a host that only reaches miniaudio's Null backend.
    add_test(NAME test_core_app_audio_device
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_audio_device
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_audio_device.cmake)
    set_tests_properties(test_core_app_audio_device PROPERTIES
        LABELS "audio_device;core_app" TIMEOUT 180 RUN_SERIAL TRUE SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "CORE_APP_AUDIO_DEVICE_UNAVAILABLE")
    add_test(NAME test_core_app_named_device
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_named_device
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_named_device.cmake)
    set_tests_properties(test_core_app_named_device PROPERTIES
        LABELS "audio_device;core_app" TIMEOUT 300 RUN_SERIAL TRUE SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "CORE_APP_NAMED_DEVICE_UNAVAILABLE")
    add_test(NAME test_core_app_voice_device
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_voice_device
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_voice_device.cmake)
    set_tests_properties(test_core_app_voice_device PROPERTIES
        LABELS "audio_device;core_app" TIMEOUT 180 RUN_SERIAL TRUE SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "CORE_APP_VOICE_DEVICE_UNAVAILABLE")
    # Real PulseAudio devices race inside libpulse (miniaudio's worker and the
    # opening thread both run pa_* calls). The suppressions use
    # called_from_lib, so only interceptor reports whose caller is libpulse
    # are silenced; race_top does not match because the top frame is libtsan.
    add_test(NAME test_core_app_voice_lane
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            "-DCORE_APP_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_voice_lane
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_voice_lane.cmake)
    set_tests_properties(test_core_app_voice_lane PROPERTIES
        LABELS "headless;core_app;audio" TIMEOUT 240)
    # The "no microphone" branch: a forced Null capture backend must read as
    # unavailable, exit 77 only when the device is required, and never report
    # the lane ready.
    add_test(NAME test_core_app_voice_null
        COMMAND ${CMAKE_COMMAND}
            -DCORE_APP=$<TARGET_FILE:core_app>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_voice_null
            -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_voice_null.cmake)
    set_tests_properties(test_core_app_voice_null PROPERTIES
        LABELS "audio_device;core_app" TIMEOUT 180 RUN_SERIAL TRUE SKIP_RETURN_CODE 77
        SKIP_REGULAR_EXPRESSION "CORE_APP_VOICE_NULL_UNAVAILABLE")
    # The Null capture test still opens the real playback device, so it races
    # inside libpulse like the two device tests.
    if(ENGINE_USE_TSAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_property(TEST test_core_app_audio_device test_core_app_voice_device
            test_core_app_voice_null test_core_app_named_device APPEND
            PROPERTY ENVIRONMENT
            "TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/core_app_audio_device_tsan.supp")
    endif()
    # Creation-time fallback: --render=auto with the Vulkan entry forced to
    # fail must land on OpenGL through the runtime chain. Only the
    # multi-backend shape has a chain to fall back through.
    if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        add_test(NAME test_core_app_gpu_fallback
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DBACKEND=auto
                -DEXPECT_BACKEND=opengl
                -DFAIL_VULKAN=ON
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_gpu_fallback
                -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DSCENARIO=${CMAKE_CURRENT_BINARY_DIR}/core_app_gpu_fallback/gpu.scenario
                -DPython3_EXECUTABLE=${Python3_EXECUTABLE}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_gpu.cmake)
        set_tests_properties(test_core_app_gpu_fallback PROPERTIES
            LABELS "gpu;core_app" TIMEOUT 420 RUN_SERIAL TRUE)
    endif()
    # Sanitizer trees: the real-device lanes load third-party driver and layer
    # code. Suppress only by module name (NVIDIA ICD caches kept mapped so LSan
    # can name them; the NVIDIA EGL vendor's GL module is unloaded before exit,
    # so slow unwinding is needed to reach the still-mapped libEGL_nvidia
    # frames; races inside the Khronos validation layer's own worker thread).
    # Allocations and accesses in engine code still fail the test.
    set(_core_app_gpu_tests "")
    foreach(_core_app_gpu_backend IN LISTS _core_app_gpu_backends)
        list(APPEND _core_app_gpu_tests test_core_app_gpu_${_core_app_gpu_backend}
            test_core_app_movie_gpu_${_core_app_gpu_backend})
    endforeach()
    if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        list(APPEND _core_app_gpu_tests test_core_app_gpu_fallback)
    endif()
    if(_core_app_gpu_tests AND ENGINE_USE_ASAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_property(TEST ${_core_app_gpu_tests} APPEND PROPERTY ENVIRONMENT
            "VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1"
            "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/core_app_gpu_lsan.supp:fast_unwind_on_malloc=0")
    endif()
    if(_core_app_gpu_tests AND ENGINE_USE_TSAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_property(TEST ${_core_app_gpu_tests} APPEND PROPERTY ENVIRONMENT
            "TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/core_app_gpu_tsan.supp")
    endif()

    foreach(ai_test IN ITEMS nav_bake nav_query nav_query_concurrent nav_follow perception behavior steer ai_dynamic steer_velocity steer_occupancy ai_agents ai_formation ai_smart_object)
        add_executable(test_break_${ai_test} tests/test_break_${ai_test}.c)
        target_include_directories(test_break_${ai_test} PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_${ai_test} PRIVATE break_ai)
        add_test(NAME test_break_${ai_test} COMMAND test_break_${ai_test})
        set_tests_properties(test_break_${ai_test} PROPERTIES LABELS "headless;break_ai")
    endforeach()
    add_test(NAME test_break_ai_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_ai_target_contract.cmake)
    set_tests_properties(test_break_ai_target_contract PROPERTIES
        LABELS "headless;break_ai;platform_contract")
    add_test(NAME test_break_ai_hot_path_contract
        COMMAND ${CMAKE_COMMAND}
            -DAI_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src/ai
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_ai_hot_path_contract.cmake)
    set_tests_properties(test_break_ai_hot_path_contract PROPERTIES
        LABELS "headless;break_ai;platform_contract")

    add_executable(test_core_style_prototype tests/test_core_style_prototype.c
        src/physics/character.c src/physics/physics.c src/physics/bvh.c
        src/math/math.c src/core/log.c
        src/animation/anim_locomotion.c src/animation/animation.c)
    target_include_directories(test_core_style_prototype PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_core_style_prototype PRIVATE break_kernel break_ai m)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_link_libraries(test_core_style_prototype PRIVATE pthread)
    endif()
    add_test(NAME test_core_style_prototype COMMAND test_core_style_prototype)
    set_tests_properties(test_core_style_prototype PROPERTIES LABELS "headless;break_kernel;break_ai")

    foreach(world_test IN ITEMS vegetation time_of_day visarea world_stream)
        add_executable(test_${world_test} tests/test_${world_test}.c src/renderer/${world_test}.c src/math/math.c)
        target_include_directories(test_${world_test} PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_${world_test} PRIVATE m)
        add_test(NAME test_${world_test} COMMAND test_${world_test})
        set_tests_properties(test_${world_test} PROPERTIES LABELS "headless;world")
    endforeach()

    add_executable(test_decal tests/test_decal.c src/renderer/decal.c src/math/math.c)
    target_include_directories(test_decal PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_decal PRIVATE m)
    add_test(NAME test_decal COMMAND test_decal)
    set_tests_properties(test_decal PROPERTIES LABELS "headless;world")

    add_executable(test_voxel tests/test_voxel.c src/renderer/voxel.c src/math/math.c)
    target_include_directories(test_voxel PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_voxel PRIVATE m)
    add_test(NAME test_voxel COMMAND test_voxel)
    set_tests_properties(test_voxel PROPERTIES LABELS "headless;world")

    add_executable(test_road tests/test_road.c src/renderer/road.c src/math/math.c)
    target_include_directories(test_road PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_road PRIVATE m)
    add_test(NAME test_road COMMAND test_road)
    set_tests_properties(test_road PROPERTIES LABELS "headless;world")

    add_executable(test_mesh_stage tests/test_mesh_stage.c
        src/renderer/mesh_stage.c src/math/math.c)
    target_include_directories(test_mesh_stage PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mesh_stage PRIVATE m)
    add_test(NAME test_mesh_stage COMMAND test_mesh_stage)
    set_tests_properties(test_mesh_stage PROPERTIES LABELS "headless;world")

    add_executable(test_mesh_buffer tests/test_mesh_buffer.c
        src/renderer/mesh_buffer.c src/renderer/mesh_stage.c src/math/math.c src/rhi/rhi_validation.c)
    target_include_directories(test_mesh_buffer PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mesh_buffer PRIVATE m)
    add_test(NAME test_mesh_buffer COMMAND test_mesh_buffer)
    set_tests_properties(test_mesh_buffer PROPERTIES LABELS "headless;world")

    add_executable(test_mesh_gpu tests/test_mesh_gpu.c
        src/renderer/mesh_gpu.c src/renderer/mesh_buffer.c src/renderer/mesh_stage.c
        src/math/math.c src/rhi/rhi_validation.c)
    target_include_directories(test_mesh_gpu PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_mesh_gpu PRIVATE engine_rhi_headless m)
    add_test(NAME test_mesh_gpu COMMAND test_mesh_gpu)
    set_tests_properties(test_mesh_gpu PROPERTIES LABELS "headless;world")

    add_executable(test_world_mesh_fake tests/test_world_mesh_fake.c tests/world_fake_rhi.c
        src/renderer/mesh_gpu.c src/renderer/mesh_buffer.c src/renderer/mesh_stage.c
        src/math/math.c src/rhi/rhi_validation.c)
    target_include_directories(test_world_mesh_fake PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_world_mesh_fake PRIVATE m)
    add_test(NAME test_world_mesh_fake COMMAND test_world_mesh_fake)
    set_tests_properties(test_world_mesh_fake PROPERTIES LABELS "headless;world;fake_rhi")

    add_executable(test_world_presentation tests/test_world_presentation.c
        src/renderer/world_presentation.c src/renderer/mesh_buffer.c src/renderer/mesh_stage.c src/renderer/visarea.c
        src/renderer/vegetation.c src/renderer/time_of_day.c src/renderer/lod.c
        src/math/math.c src/rhi/rhi_validation.c)
    target_include_directories(test_world_presentation PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_world_presentation PRIVATE m)
    add_test(NAME test_world_presentation COMMAND test_world_presentation)
    set_tests_properties(test_world_presentation PROPERTIES LABELS "headless;world")

    add_executable(test_world_presenter_fake tests/test_world_presenter_fake.c tests/world_fake_rhi.c
        src/renderer/world_presenter.c src/renderer/mesh_gpu.c src/renderer/mesh_buffer.c src/renderer/mesh_stage.c
        src/math/math.c src/rhi/rhi_validation.c)
    target_include_directories(test_world_presenter_fake PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_world_presenter_fake PRIVATE m)
    add_test(NAME test_world_presenter_fake COMMAND test_world_presenter_fake)
    set_tests_properties(test_world_presenter_fake PROPERTIES LABELS "headless;world;fake_rhi")

    add_executable(test_rope tests/test_rope.c
        src/physics/rope.c src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_rope PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_rope PRIVATE m)
    add_test(NAME test_rope COMMAND test_rope)
    set_tests_properties(test_rope PROPERTIES LABELS "headless;physics")

    add_executable(test_cloth tests/test_cloth.c
        src/physics/cloth.c src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_cloth PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_cloth PRIVATE m)
    add_test(NAME test_cloth COMMAND test_cloth)
    set_tests_properties(test_cloth PROPERTIES LABELS "headless;physics")

    add_executable(test_destructible tests/test_destructible.c
        src/physics/destructible.c src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_destructible PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_destructible PRIVATE m)
    add_test(NAME test_destructible COMMAND test_destructible)
    set_tests_properties(test_destructible PROPERTIES LABELS "headless;physics")

    add_executable(test_physics_extended_golden tests/test_physics_extended_golden.c
        src/physics/cloth.c src/physics/rope.c src/physics/soft_body.c
        src/physics/destructible.c src/physics/vehicle.c src/physics/character.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_extended_golden PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_extended_golden PRIVATE m)
    add_test(NAME test_physics_extended_golden COMMAND test_physics_extended_golden)
    set_tests_properties(test_physics_extended_golden PROPERTIES LABELS "headless;physics")

    add_executable(test_physics_slider tests/test_physics_slider.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_slider PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_slider PRIVATE m)
    add_test(NAME test_physics_slider COMMAND test_physics_slider)
    set_tests_properties(test_physics_slider PROPERTIES LABELS "headless;physics")

    add_executable(test_soft_body tests/test_soft_body.c
        src/physics/soft_body.c src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_soft_body PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_soft_body PRIVATE m)
    add_test(NAME test_soft_body COMMAND test_soft_body)
    set_tests_properties(test_soft_body PROPERTIES LABELS "headless;physics")

    add_executable(test_world_stream_job tests/test_world_stream_job.c
        src/renderer/world_stream_job.c src/renderer/world_stream.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_world_stream_job PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_world_stream_job PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_world_stream_job PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_world_stream_job PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_world_stream_job PRIVATE kernel32)
    else()
        target_link_libraries(test_world_stream_job PRIVATE m)
    endif()
    add_test(NAME test_world_stream_job COMMAND test_world_stream_job)
    set_tests_properties(test_world_stream_job PROPERTIES LABELS "headless;world")

    add_executable(test_world_stream_world tests/test_world_stream_world.c
        src/renderer/world_stream_world.c src/ecs/ecs.c src/asset/vfs.c src/core/crc32.c src/core/log.c)
    target_include_directories(test_world_stream_world PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_world_stream_world PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_world_stream_world PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_world_stream_world PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_world_stream_world PRIVATE kernel32)
    else()
        target_link_libraries(test_world_stream_world PRIVATE m)
    endif()
    add_test(NAME test_world_stream_world COMMAND test_world_stream_world)
    set_tests_properties(test_world_stream_world PROPERTIES LABELS "headless;world")

    # Focused ECS snapshot/schema/delta/AoI API coverage links the formal
    # non-Snowflake library. Fault injection remains test-target-only.
    add_library(break_ecs_replication_test STATIC
        src/ecs/ecs.c
        src/ecs/replication_schema.c
        src/ecs/world_snapshot.c
        src/ecs/world_snapshot_publication.c
        src/ecs/world_snapshot_log.c
        src/ecs/world_merge.c
        src/ecs/world_delta.c
        src/ecs/world_delta_wire.c
        src/ecs/net_entity_map.c
        src/network/break_aoi.c
        src/core/log.c
        tests/break_world_delta_test_hooks.c)
    set_property(TARGET break_ecs_replication_test PROPERTY C_STANDARD 11)
    target_include_directories(break_ecs_replication_test PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_ecs_replication_test PUBLIC Threads::Threads)
    target_compile_definitions(break_ecs_replication_test PRIVATE BREAK_WORLD_DELTA_TESTING=1)
    if(NOT ENGINE_PLATFORM STREQUAL "windows")
        target_link_libraries(break_ecs_replication_test PUBLIC m)
    endif()

    # test_asset_graph: asset dependency graph (load order, missing and cyclic
    # dependencies, dependents, external ids; docs/design/runtime_asset_streaming.md).
    add_executable(test_asset_graph tests/test_asset_graph.c)
    target_include_directories(test_asset_graph PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_asset_graph PRIVATE runtime_core)
    add_test(NAME test_asset_graph COMMAND test_asset_graph)
    set_tests_properties(test_asset_graph PROPERTIES TIMEOUT 30 LABELS "headless;asset")

    # test_scene_manifest_graph: a loaded scene's resource manifest declared
    # as an asset dependency graph with reload paths.
    add_executable(test_scene_manifest_graph tests/test_scene_manifest_graph.c)
    target_include_directories(test_scene_manifest_graph PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_scene_manifest_graph PRIVATE runtime_core)
    add_test(NAME test_scene_manifest_graph COMMAND test_scene_manifest_graph)
    set_tests_properties(test_scene_manifest_graph PROPERTIES TIMEOUT 30 LABELS "headless;asset")

    # test_world_merge: authoritative merge of peer-written World state
    # (docs/design/ecs_snapshot_replication_aoi.md "权威合并").
    add_executable(test_world_merge tests/test_world_merge.c)
    target_include_directories(test_world_merge PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_world_merge PRIVATE break_ecs_replication)
    add_test(NAME test_world_merge COMMAND test_world_merge)
    set_tests_properties(test_world_merge PROPERTIES
        TIMEOUT 30 LABELS "headless;ecs;replication")

    # test_world_snapshot_log: reliable per-epoch broadcast of World
    # snapshots (docs/design/ecs_snapshot_replication_aoi.md).
    add_executable(test_world_snapshot_log tests/test_world_snapshot_log.c)
    target_include_directories(test_world_snapshot_log PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_world_snapshot_log PRIVATE break_ecs_replication)
    add_test(NAME test_world_snapshot_log COMMAND test_world_snapshot_log)
    set_tests_properties(test_world_snapshot_log PROPERTIES
        TIMEOUT 60 LABELS "headless;ecs;replication")

    add_executable(test_world_snapshot_publication tests/test_world_snapshot_publication.c)
    target_include_directories(test_world_snapshot_publication PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_world_snapshot_publication PRIVATE break_ecs_replication)
    add_test(NAME test_world_snapshot_publication COMMAND test_world_snapshot_publication)
    set_tests_properties(test_world_snapshot_publication PROPERTIES
        TIMEOUT 30 LABELS "headless;ecs;replication")

    add_executable(test_ecs_replication tests/test_ecs_replication.c)
    target_include_directories(test_ecs_replication PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_ecs_replication PRIVATE BREAK_WORLD_DELTA_TESTING=1)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(test_ecs_replication PRIVATE -Wno-missing-field-initializers)
    endif()
    target_link_libraries(test_ecs_replication PRIVATE break_ecs_replication_test)
    add_test(NAME test_ecs_replication COMMAND test_ecs_replication)

    add_executable(test_world_snapshot_filter tests/test_world_snapshot_filter.c)
    target_include_directories(test_world_snapshot_filter PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_world_snapshot_filter PRIVATE BREAK_WORLD_DELTA_TESTING=1)
    target_link_libraries(test_world_snapshot_filter PRIVATE break_ecs_replication_test)
    add_test(NAME test_world_snapshot_filter COMMAND test_world_snapshot_filter)
    set_tests_properties(test_world_snapshot_filter PROPERTIES
        TIMEOUT 20 LABELS "headless;ecs;replication")

    add_executable(test_net_entity_map tests/test_net_entity_map.c)
    target_include_directories(test_net_entity_map PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_net_entity_map PRIVATE BREAK_WORLD_DELTA_TESTING=1)
    target_link_libraries(test_net_entity_map PRIVATE break_ecs_replication_test)
    add_test(NAME test_net_entity_map COMMAND test_net_entity_map)
    set_tests_properties(test_net_entity_map PROPERTIES
        TIMEOUT 20 LABELS "headless;ecs;replication")

    add_executable(test_world_delta_wire tests/test_world_delta_wire.c)
    target_include_directories(test_world_delta_wire PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_world_delta_wire PRIVATE BREAK_WORLD_DELTA_TESTING=1)
    target_link_libraries(test_world_delta_wire PRIVATE break_ecs_replication_test)
    add_test(NAME test_world_delta_wire COMMAND test_world_delta_wire)
    set_tests_properties(test_world_delta_wire PROPERTIES
        TIMEOUT 20 LABELS "ecs;replication;wire")

    add_test(NAME test_replication_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_replication_target_contract.cmake)
    set_tests_properties(test_replication_target_contract PROPERTIES
        LABELS "headless;replication;platform_contract")
    if(CMAKE_NM AND (NOT WIN32 OR MINGW))
        add_test(NAME test_replication_hook_symbol_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DNM=${CMAKE_NM}
                -DECS_ARCHIVE=$<TARGET_FILE:break_ecs_replication>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_replication_target_contract.cmake)
        set_tests_properties(test_replication_hook_symbol_contract PROPERTIES
            LABELS "headless;replication;platform_contract")
    endif()

    # Runtime Core lifecycle coordinator focused tests link the formal
    # top-level runtime_core target (defined independent of
    # ENGINE_BUILD_TESTS); engine/engine_demo/dxx_break never link it.
    add_executable(test_runtime_core tests/test_runtime_core.c)
    target_include_directories(test_runtime_core PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_runtime_core PRIVATE runtime_core)
    add_test(NAME test_runtime_core COMMAND test_runtime_core)
    add_test(NAME test_runtime_core_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_runtime_core_target_contract.cmake)
    set_tests_properties(test_runtime_core_target_contract PROPERTIES
        LABELS "headless;runtime_core;platform_contract")

    # Stage 3 Lua runtime facade (Task 1: VM ownership and lifecycle;
    # Task 2: module load + versioned reload with old-version retention;
    # Task 3: value marshalling, module calls, frame lifecycle with a stable
    # registry snapshot, bounded hook error records, and an opt-in
    # instruction budget; Task 4: bounded ECS batch + config host bindings
    # and the whitelisted module sandbox; P9: host handles and bounded tables)
    # focused tests. The test-only break_lua_test variant compiles the same
    # sources with BREAK_LUA_TESTING=1 hooks (allocation failure injection
    # covering the struct calloc AND the Lua allocator, double-destroy
    # fail-stop registry, type-erased VM state accessor, module registry /
    # environment / state-table probes, frame-error record and
    # hooks-disabled probes, and a test-only mid-frame reloader binding),
    # mirroring the runtime_core_test /
    # BREAK_RUNTIME_TESTING pattern; the production break_lua target
    # (top-level, defined independent of ENGINE_BUILD_TESTS) stays hook-free
    # and is never linked into engine, engine_demo, or dxx_break.
    add_library(break_lua_test STATIC src/script/break_lua_runtime.c src/script/break_lua_module.c src/script/break_lua_value.c src/script/break_lua_binding.c src/script/break_lua_table.c)
    set_property(TARGET break_lua_test PROPERTY C_STANDARD 11)
    target_include_directories(break_lua_test PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(break_lua_test PRIVATE BREAK_LUA_TESTING=1)
    target_link_libraries(break_lua_test PUBLIC lua)

    add_executable(test_break_lua_runtime tests/test_break_lua_runtime.c)
    target_include_directories(test_break_lua_runtime PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_runtime PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_runtime PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_runtime PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_runtime PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_runtime PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_runtime PRIVATE break_lua_test)
    add_test(NAME test_break_lua_runtime COMMAND test_break_lua_runtime)
    set_tests_properties(test_break_lua_runtime PROPERTIES
        LABELS "headless;break_lua")

    add_executable(test_break_lua_module tests/test_break_lua_module.c)
    target_include_directories(test_break_lua_module PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_module PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_module PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_module PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_module PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_module PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_module PRIVATE break_lua_test)
    add_test(NAME test_break_lua_module COMMAND test_break_lua_module)
    set_tests_properties(test_break_lua_module PROPERTIES
        LABELS "headless;break_lua")

    # Task 3: value marshalling, module calls, frame lifecycle (hook
    # snapshot, bounded error records, instruction budget).
    add_executable(test_break_lua_value tests/test_break_lua_value.c)
    target_include_directories(test_break_lua_value PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_value PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_value PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_value PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_value PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_value PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_value PRIVATE break_lua_test)
    add_test(NAME test_break_lua_value COMMAND test_break_lua_value)
    set_tests_properties(test_break_lua_value PROPERTIES
        LABELS "headless;break_lua")

    # Task 4: host bindings (bounded ECS batch commands + config) and the
    # whitelisted module sandbox.
    add_executable(test_break_lua_binding tests/test_break_lua_binding.c)
    target_include_directories(test_break_lua_binding PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_binding PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_binding PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_binding PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_binding PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_binding PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_binding PRIVATE break_lua_test)
    add_test(NAME test_break_lua_binding COMMAND test_break_lua_binding)
    set_tests_properties(test_break_lua_binding PROPERTIES
        LABELS "headless;break_lua")

    add_executable(test_break_lua_handle tests/test_break_lua_handle.c)
    target_include_directories(test_break_lua_handle PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_handle PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_handle PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_handle PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_handle PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_handle PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_handle PRIVATE break_lua_test)
    add_test(NAME test_break_lua_handle COMMAND test_break_lua_handle)
    set_tests_properties(test_break_lua_handle PROPERTIES
        LABELS "headless;break_lua")

    add_executable(test_break_lua_table tests/test_break_lua_table.c)
    target_include_directories(test_break_lua_table PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_table PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_table PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_table PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_table PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_table PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_table PRIVATE break_lua_test)
    add_test(NAME test_break_lua_table COMMAND test_break_lua_table)
    set_tests_properties(test_break_lua_table PROPERTIES
        LABELS "headless;break_lua")

    add_library(break_lua_debug_test STATIC src/script/break_lua_debug.c)
    set_property(TARGET break_lua_debug_test PROPERTY C_STANDARD 11)
    target_include_directories(break_lua_debug_test PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(break_lua_debug_test PRIVATE BREAK_LUA_TESTING=1)
    target_link_libraries(break_lua_debug_test PUBLIC break_lua_test)

    add_executable(test_break_lua_debug tests/test_break_lua_debug.c)
    target_include_directories(test_break_lua_debug PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_lua_debug PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_lua_debug PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_lua_debug PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_lua_debug PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_lua_debug PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_lua_debug PRIVATE break_lua_debug_test)
    add_test(NAME test_break_lua_debug COMMAND test_break_lua_debug)
    set_tests_properties(test_break_lua_debug PROPERTIES
        LABELS "headless;break_lua")

    add_library(break_kernel_lua_test STATIC src/kernel/break_kernel_lua.c)
    set_property(TARGET break_kernel_lua_test PROPERTY C_STANDARD 11)
    target_include_directories(break_kernel_lua_test PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(break_kernel_lua_test PUBLIC break_kernel break_lua_test)

    add_executable(test_break_kernel_lua tests/test_break_kernel_lua.c)
    target_include_directories(test_break_kernel_lua PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_break_kernel_lua PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_break_kernel_lua PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_kernel_lua PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_kernel_lua PRIVATE kernel32)
    endif()
    target_link_libraries(test_break_kernel_lua PRIVATE break_kernel_lua_test)
    add_test(NAME test_break_kernel_lua COMMAND test_break_kernel_lua)
    set_tests_properties(test_break_kernel_lua PROPERTIES
        LABELS "headless;break_kernel;break_lua")

    # test_break_lua_ecs_apply: drained Lua ECS records applied to a World.
    add_executable(test_break_lua_ecs_apply tests/test_break_lua_ecs_apply.c
        src/script/break_lua_ecs_apply.c src/ecs/ecs.c src/core/log.c)
    target_include_directories(test_break_lua_ecs_apply PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_lua_ecs_apply PRIVATE break_lua_test)
    if(NOT ENGINE_PLATFORM STREQUAL "windows")
        target_link_libraries(test_break_lua_ecs_apply PRIVATE m)
    endif()
    add_test(NAME test_break_lua_ecs_apply COMMAND test_break_lua_ecs_apply)
    set_tests_properties(test_break_lua_ecs_apply PROPERTIES
        LABELS "headless;break_lua")

    add_test(NAME test_break_lua_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_lua_target_contract.cmake)
    set_tests_properties(test_break_lua_target_contract PROPERTIES
        LABELS "headless;break_lua;platform_contract")

    # Stage 4 scene editor Phase 1 Task 1+2+3 + Phase 2 Task 1+2 + Phase 3
    # Task 1+2 focused
    # tests. The test-only
    # break_editor_test variant compiles the same production translation units
    # with BREAK_EDITOR_TESTING=1 hooks (allocation failure injection
    # covering every editor-owned allocation: doc struct, name-slot block,
    # stack struct, stack entry array, command objects — including the
    # component commands and the gizmo's drag command, sidecar read buffer,
    # the viewport pick's proxy AABB array / entity-id map / BVH
    # struct, the assets model's struct / 4096-entry cache /
    # visible-index array, and the Lua console struct), mirroring the
    # break_lua_test / BREAK_LUA_TESTING pattern; the
    # production break_editor target (top-level, defined independent of
    # ENGINE_BUILD_TESTS) stays hook-free and is never linked into engine,
    # engine_demo, or dxx_break. The variant links break_lua_test (not
    # break_lua) so console-core tests share the Lua-side injection hooks.
    add_library(break_editor_test STATIC src/editor/editor_doc.c src/editor/editor_audio.c src/audio/audio_edit.c src/audio/audio_wav.c src/editor/editor_cmd.c src/editor/editor_scene.c src/editor/editor_components.c src/editor/editor_viewport.c src/editor/editor_gizmo.c src/scene/scene_serial.c src/physics/bvh.c src/math/math.c src/editor/editor_assets.c src/editor/editor_lua.c src/editor/editor_i18n.c src/editor/editor_i18n_tables.c src/editor/editor_image.c src/editor/editor_scene_textures.c src/editor/editor_flow.c src/editor/editor_plugin_cmds.c src/editor/editor_plugin_host.c src/editor/editor_plugin_manifest.c src/editor/editor_plugin_sections.c src/editor/editor_plugin_panels.c src/editor/editor_scene_deps.c)
    set_property(TARGET break_editor_test PROPERTY C_STANDARD 11)
    target_include_directories(break_editor_test PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(break_editor_test PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(break_editor_test PUBLIC break_ecs_replication)
    target_link_libraries(break_editor_test PUBLIC break_lua_test)
    target_link_libraries(break_editor_test PUBLIC break_flow)
    target_link_libraries(break_editor_test PUBLIC runtime_core)
    target_link_libraries(break_editor_test PRIVATE stb_image)

    add_executable(test_editor_doc tests/test_editor_doc.c)
    target_include_directories(test_editor_doc PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_doc PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_doc PRIVATE break_editor_test)
    add_test(NAME test_editor_doc COMMAND test_editor_doc)
    set_tests_properties(test_editor_doc PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_cmd tests/test_editor_cmd.c)
    target_include_directories(test_editor_cmd PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_cmd PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_cmd PRIVATE break_editor_test)
    add_test(NAME test_editor_cmd COMMAND test_editor_cmd)
    set_tests_properties(test_editor_cmd PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_audio tests/test_editor_audio.c)
    target_include_directories(test_editor_audio PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_audio PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_audio PRIVATE break_editor_test m)
    add_test(NAME test_editor_audio COMMAND test_editor_audio)
    set_tests_properties(test_editor_audio PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_plugin_cmds tests/test_editor_plugin_cmds.c)
    target_include_directories(test_editor_plugin_cmds PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_plugin_cmds PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_plugin_cmds PRIVATE break_editor_test)
    add_test(NAME test_editor_plugin_cmds COMMAND test_editor_plugin_cmds)
    set_tests_properties(test_editor_plugin_cmds PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_plugin_host tests/test_editor_plugin_host.c)
    target_include_directories(test_editor_plugin_host PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_plugin_host PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_plugin_host PRIVATE break_editor_test)
    add_test(NAME test_editor_plugin_host COMMAND test_editor_plugin_host)
    set_tests_properties(test_editor_plugin_host PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_plugin_sections tests/test_editor_plugin_sections.c)
    target_include_directories(test_editor_plugin_sections PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_plugin_sections PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_plugin_sections PRIVATE break_editor_test)
    add_test(NAME test_editor_plugin_sections COMMAND test_editor_plugin_sections)
    set_tests_properties(test_editor_plugin_sections PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_plugin_panels tests/test_editor_plugin_panels.c)
    target_include_directories(test_editor_plugin_panels PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_plugin_panels PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_plugin_panels PRIVATE break_editor_test)
    add_test(NAME test_editor_plugin_panels COMMAND test_editor_plugin_panels)
    set_tests_properties(test_editor_plugin_panels PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_plugin_manifest tests/test_editor_plugin_manifest.c)
    target_include_directories(test_editor_plugin_manifest PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_plugin_manifest PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_plugin_manifest PRIVATE break_editor_test)
    add_test(NAME test_editor_plugin_manifest COMMAND test_editor_plugin_manifest)
    set_tests_properties(test_editor_plugin_manifest PROPERTIES LABELS "headless;editor")
    add_test(NAME test_editor_plugin_manifest_cli
        COMMAND ${CMAKE_COMMAND}
            -DEDITOR=$<TARGET_FILE:editor>
            "-DEDITOR_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/editor-plugin-manifest-cli
            -DPLUGINS=${BREAK_EDITOR_PLUGINS}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_editor_plugin_manifest_cli.cmake)
    set_tests_properties(test_editor_plugin_manifest_cli PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_flow tests/test_editor_flow.c)
    target_include_directories(test_editor_flow PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_flow PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_flow PRIVATE break_editor_test)
    add_test(NAME test_editor_flow COMMAND test_editor_flow)
    set_tests_properties(test_editor_flow PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_scene tests/test_editor_scene.c)
    target_include_directories(test_editor_scene PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_scene PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_scene PRIVATE break_editor_test)
    add_test(NAME test_editor_scene COMMAND test_editor_scene)
    set_tests_properties(test_editor_scene PROPERTIES LABELS "headless;editor")

    # Mutation fuzzer for the editor load + re-save path (kept non-editor
    # chunks are spliced back on save). Manual, like the other fuzz_* targets: build it
    # in an ASan/UBSan tree and run `./fuzz_editor_scene 20000 <seed>`.
    add_executable(fuzz_editor_scene EXCLUDE_FROM_ALL tests/fuzz_editor_scene.c)
    target_include_directories(fuzz_editor_scene PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_editor_scene PRIVATE break_editor_test)

    add_executable(test_editor_components tests/test_editor_components.c)
    target_include_directories(test_editor_components PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_components PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_components PRIVATE break_editor_test)
    add_test(NAME test_editor_components COMMAND test_editor_components)
    set_tests_properties(test_editor_components PROPERTIES LABELS "headless;editor")

    # Stage 4 scene editor Phase 2 Task 1: viewport CPU core (camera math,
    # screen->ray unprojection, BVH picking, focus/orbit/pan/zoom). Pure
    # CPU — no RHI; the bvh.c/math.c copies come from break_editor_test.
    add_executable(test_editor_viewport tests/test_editor_viewport.c)
    target_include_directories(test_editor_viewport PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_viewport PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_viewport PRIVATE break_editor_test)
    add_test(NAME test_editor_viewport COMMAND test_editor_viewport)
    set_tests_properties(test_editor_viewport PROPERTIES LABELS "headless;editor")

    # Stage 4 scene editor Phase 2 Task 2: gizmo state machine (modes,
    # handles, hit-test, drag math, single-command undo semantics). Pure CPU
    # — the drag command lives in break_editor_test's editor_gizmo.c copy.
    add_executable(test_editor_gizmo tests/test_editor_gizmo.c)
    target_include_directories(test_editor_gizmo PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_gizmo PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_gizmo PRIVATE break_editor_test)
    add_test(NAME test_editor_gizmo COMMAND test_editor_gizmo)
    set_tests_properties(test_editor_gizmo PROPERTIES LABELS "headless;editor")

    # Stage 4 scene editor Phase 3 Task 1: asset browser model +
    # platform_list_dir. platform_fs.c's single production owner is the
    # engine target (its platform siblings live there); break_editor and
    # break_editor_test deliberately do NOT compile it — the editor
    # executable resolves platform_list_dir from libengine.a, and this test
    # compiles the production TU inline (the test_scene_serial /
    # test_editor_shell inline-copy precedent). Exactly one definition per
    # binary.
    add_executable(test_editor_assets tests/test_editor_assets.c src/platform/platform_fs.c)
    target_include_directories(test_editor_assets PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_assets PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_assets PRIVATE break_editor_test)
    add_test(NAME test_editor_assets COMMAND test_editor_assets)
    set_tests_properties(test_editor_assets PROPERTIES LABELS "headless;editor")

    # Editor UI translations (docs/design/editor_i18n.md): table coverage,
    # UTF-8 validity, format-shape parity, tag parsing and env priority.
    add_executable(test_editor_i18n tests/test_editor_i18n.c)
    target_include_directories(test_editor_i18n PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_i18n PRIVATE BREAK_EDITOR_TESTING=1)
    target_link_libraries(test_editor_i18n PRIVATE break_editor_test)
    add_test(NAME test_editor_i18n COMMAND test_editor_i18n)
    set_tests_properties(test_editor_i18n PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_input_script tests/test_editor_input_script.c
        apps/editor/editor_input_script.c src/platform/input.c
        src/platform/platform_text.c)
    target_include_directories(test_editor_input_script PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor)
    add_test(NAME test_editor_input_script COMMAND test_editor_input_script)
    set_tests_properties(test_editor_input_script PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_image tests/test_editor_image.c)
    target_include_directories(test_editor_image PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_editor_image PRIVATE break_editor_test stb_image_write)
    add_test(NAME test_editor_image COMMAND test_editor_image)
    set_tests_properties(test_editor_image PROPERTIES LABELS "headless;editor")

    # Editor scene dependency graph: the kept RESOURCES chunk declared in a
    # BreakAssetGraph (docs/design/runtime_asset_streaming.md "编辑器的场景依赖图").
    add_executable(test_editor_scene_deps tests/test_editor_scene_deps.c)
    target_include_directories(test_editor_scene_deps PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_editor_scene_deps PRIVATE break_editor_test)
    add_test(NAME test_editor_scene_deps COMMAND test_editor_scene_deps)
    set_tests_properties(test_editor_scene_deps PROPERTIES LABELS "headless;editor")

    add_executable(test_editor_scene_textures tests/test_editor_scene_textures.c)
    target_include_directories(test_editor_scene_textures PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_editor_scene_textures PRIVATE break_editor_test)
    add_test(NAME test_editor_scene_textures COMMAND test_editor_scene_textures)
    set_tests_properties(test_editor_scene_textures PROPERTIES LABELS "headless;editor")

    # Editor UI font discovery: distro layouts simulated under a temp root,
    # plus a real-system check (fontconfig when available).
    add_executable(test_editor_fonts tests/test_editor_fonts.c
        apps/editor/editor_fonts.c)
    target_include_directories(test_editor_fonts PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_editor_fonts PRIVATE break_editor_test)
    target_compile_definitions(test_editor_fonts PRIVATE
        BREAK_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(BREAK_EDITOR_FONTCONFIG_FOUND)
        target_compile_definitions(test_editor_fonts PRIVATE BREAK_EDITOR_FONTCONFIG=1)
        target_link_libraries(test_editor_fonts PRIVATE PkgConfig::BREAK_EDITOR_FONTCONFIG)
    endif()
    add_test(NAME test_editor_fonts COMMAND test_editor_fonts)
    set_tests_properties(test_editor_fonts PROPERTIES LABELS "headless;editor")

    # Editor UI preferences file (theme / language / active tabs).
    add_executable(test_editor_settings tests/test_editor_settings.c
        apps/editor/editor_settings.c)
    target_include_directories(test_editor_settings PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor)
    target_link_libraries(test_editor_settings PRIVATE break_editor_test engine)
    add_test(NAME test_editor_settings COMMAND test_editor_settings)
    set_tests_properties(test_editor_settings PROPERTIES LABELS "headless;editor")

    # Mojibake guard: UTF-8 text decoded as GBK and saved again (rhi.h had
    # ~30 such comments). Scans engine sources, shaders and docs.
    add_test(NAME test_source_encoding
        COMMAND ${CMAKE_COMMAND}
            -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_source_encoding.cmake)
    set_tests_properties(test_source_encoding PROPERTIES
        LABELS "headless;platform_contract")

    # Stage 4 scene editor Phase 3 Task 2: Lua console core. Links BOTH test
    # variants: break_editor_test (BREAK_EDITOR_TESTING=1 editor allocation
    # hooks) and break_lua_test (BREAK_LUA_TESTING=1 Lua-side hooks — the
    # console's runtime/batch allocations are injected through its budget).
    # platform_thread.h drives the owner-thread rejection probe (the
    # test_break_lua_runtime precedent).
    add_executable(test_editor_lua tests/test_editor_lua.c)
    target_include_directories(test_editor_lua PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_editor_lua PRIVATE BREAK_EDITOR_TESTING=1)
    target_compile_definitions(test_editor_lua PRIVATE BREAK_LUA_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_editor_lua PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_editor_lua PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_editor_lua PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_editor_lua PRIVATE kernel32)
    endif()
    target_link_libraries(test_editor_lua PRIVATE break_editor_test break_lua_test)
    add_test(NAME test_editor_lua COMMAND test_editor_lua)
    set_tests_properties(test_editor_lua PROPERTIES LABELS "headless;editor")

    # Stage 4 scene editor Phase 1 Task 4: headless shell test. Compiles the
    # production editor_panels.c translation unit directly (the
    # test_scene_serial inline-copy precedent) plus the dummy PAL port (the
    # test_myui_window_manager precedent — MYUI_PAL=dummy keeps the port out
    # of myui_core); links the hook-instrumented break_editor_test like the
    # other editor tests.
    # Phase 2 Task 3: + editor_viewport3d.c (the viewport panel widget and
    # its pointer routing are headless-tested; the GPU render path is a
    # guarded no-op without a device) + my_vgcanvas_break_rhi.c (hosts the
    # Task 3 additive blit the widget's on_paint calls — linked for the
    # symbol, never exercised on the dummy-PAL canvas) + shader_io.c (the
    # viewport's shader-source lookup) + rhi_stubs.c (the renderer TUs
    # reference rhi_* symbols; no device exists so none are called).
    # Phase 3 Task 3: + the three panel TUs (editor_panel_assets.c /
    # editor_panel_lua.c / editor_panel_profiler.c) and their support TUs
    # compiled inline — platform_fs.c (the assets model's platform_list_dir;
    # the test_editor_assets precedent), profiler.c + time.c (the profiler
    # panel reads profiler_last_frame; the engine target keeps sole
    # production ownership of all three — exactly one definition per
    # binary). break_lua symbols arrive transitively: break_editor_test
    # links break_lua_test PUBLIC (Phase 3 Task 2).
    # Phase 4 Task 1: + editor_remote.c (the remote session host the shell
    # tick drives — the test exercises the plaintext seam over loopback) and
    # a break_net link when BREAK_ENABLE_SNOWFLAKE=ON (the editor-remote
    # tests are compiled only then — see the target_compile_definitions
    # below; with snowflake OFF the suite is byte-identical to Phase 3).
    # Phase 4 Task 3: + editor_panel_network.c (network diagnostics panel,
    # pure view over the remote's read-only accessors).
    add_executable(test_editor_shell tests/test_editor_shell.c
        apps/editor/editor_panels.c apps/editor/editor_viewport3d.c apps/editor/editor_shader_source.c apps/editor/editor_shader_reload.c apps/editor/editor_image_preview.c apps/editor/editor_scene_textures.c apps/editor/editor_theme.c apps/editor/editor_settings.c
        apps/editor/editor_panel_assets.c apps/editor/editor_panel_lua.c apps/editor/editor_panel_console.c
        apps/editor/editor_fonts.c
        apps/editor/editor_panel_flow.c apps/editor/editor_panel_profiler.c apps/editor/editor_panel_audio.c apps/editor/editor_audio_preview.c
        apps/editor/editor_remote.c apps/editor/editor_panel_network.c
        apps/editor/editor_panel_render.c apps/editor/editor_hot_reload.c
        src/platform/platform_fs.c src/core/profiler.c src/platform/time.c src/platform/platform_memory.c
        src/asset/vfs.c src/platform/filewatch.c src/platform/filewatch_backend.c
        src/platform/platform_fs.c src/core/profiler.c src/platform/time.c
        src/asset/vfs.c src/core/crc32.c src/platform/filewatch.c src/platform/filewatch_backend.c
        src/myui/myr/my_vgcanvas_break_rhi.c src/core/shader_io.c
        src/myui/mypal/dummy/my_pal_dummy.c tests/rhi_stubs.c)
    set_property(TARGET test_editor_shell PROPERTY C_STANDARD 11)
    target_include_directories(test_editor_shell PRIVATE
        ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor)
    # Phase 4 Task 3: the network panel pure-view source-scan pin reads the
    # panel TU in place (the test_rhi_metal_* source-read precedent).
    target_compile_definitions(test_editor_shell PRIVATE
        BREAK_EDITOR_SHELL_TESTING=1
        BREAK_TEST_ENGINE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        BREAK_EDITOR_NETWORK_PANEL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/apps/editor/editor_panel_network.c
        BREAK_EDITOR_RENDER_PANEL_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/apps/editor/editor_panel_render.c)
    # Phase 3 Task 3: time.c needs the same platform feature macros the
    # engine target carries PUBLIC (the test_editor_lua precedent).
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_editor_shell PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L
            BREAK_EDITOR_SHELL_THREAD_TESTS=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_editor_shell PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    if(BREAK_ENABLE_SNOWFLAKE)
        # Phase 4 Task 2: TLS + AUTH-v2 remote tests reference the pinned
        # Snowflake self-signed fixtures in place (test-only; the
        # test_break_net_tls BREAK_TEST_SSL_FIXTURE_DIR idiom).
        target_compile_definitions(test_editor_shell PRIVATE BREAK_EDITOR_REMOTE_TESTS=1
            BREAK_TEST_SSL_FIXTURE_DIR=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl)
        target_link_libraries(test_editor_shell PRIVATE break_net)
    else()
        target_sources(test_editor_shell PRIVATE src/network/break_keyring.c)
    endif()
    # editor_hot_reload.c: Runtime Core coordinator (test variant) + the VFS
    # and legacy file watcher compiled inline (exactly one definition each).
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_link_libraries(test_editor_shell PRIVATE pthread)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_link_libraries(test_editor_shell PRIVATE kernel32)
    endif()
    target_link_libraries(test_editor_shell PRIVATE runtime_core_test)
    target_link_libraries(test_editor_shell PRIVATE break_editor_test myui_core break_console stb_image_write m)
    add_test(NAME test_editor_shell COMMAND test_editor_shell)
    set_tests_properties(test_editor_shell PROPERTIES LABELS "headless;editor")

    add_test(NAME test_break_editor_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_editor_target_contract.cmake)
    set_tests_properties(test_break_editor_target_contract PROPERTIES
        LABELS "headless;editor;platform_contract")

    # Formal facade (owned message / bounded queue / formal task submit)
    # focused tests. The test-only runtime_core_test variant compiles the new
    # runtime_core sources with BREAK_RUNTIME_TESTING=1 hooks (allocation
    # failure injection, double-release registry), mirroring the
    # break_ecs_replication_test / BREAK_WORLD_DELTA_TESTING pattern; the
    # production runtime_core target stays hook-free.
    add_library(runtime_core_test STATIC
        src/runtime/runtime_message.c
        src/runtime/runtime_bus.c
        src/runtime/runtime_queue.c
        src/runtime/runtime_task.c
        src/runtime/runtime_thread.c
        src/runtime/runtime_io.c
        src/runtime/runtime_reload.c
        src/runtime/runtime_profiler.c
        src/runtime/runtime_metrics.c
        src/runtime/runtime_mainloop.c
        src/runtime/runtime_reload_deps.c
        src/asset/asset_graph.c
        src/asset/scene_manifest_graph.c)
    set_property(TARGET runtime_core_test PROPERTY C_STANDARD 11)
    target_include_directories(runtime_core_test PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(runtime_core_test PRIVATE BREAK_RUNTIME_TESTING=1)

    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../framework/common"
        "${CMAKE_CURRENT_BINARY_DIR}/framework/common")
    add_executable(test_framework_runtime_bus tests/test_framework_runtime_bus.cpp)
    set_property(TARGET test_framework_runtime_bus PROPERTY CXX_STANDARD 20)
    set_property(TARGET test_framework_runtime_bus PROPERTY CXX_STANDARD_REQUIRED ON)
    target_link_libraries(test_framework_runtime_bus PRIVATE
        common_runtime Threads::Threads)
    if(ENGINE_PLATFORM STREQUAL "windows")
        target_link_libraries(test_framework_runtime_bus PRIVATE kernel32)
    elseif(UNIX)
        target_link_libraries(test_framework_runtime_bus PRIVATE m)
    endif()
    add_test(NAME test_framework_runtime_bus COMMAND test_framework_runtime_bus)
    set_tests_properties(test_framework_runtime_bus PROPERTIES
        LABELS "headless;runtime_core;framework")

    add_executable(test_runtime_facade tests/test_runtime_facade.c
        src/task/task.c src/platform/platform_cpu.c src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_facade PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_runtime_facade PRIVATE BREAK_RUNTIME_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_facade PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_facade PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_facade PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_facade PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_facade PRIVATE runtime_core_test)
    add_test(NAME test_runtime_facade COMMAND test_runtime_facade)
    set_tests_properties(test_runtime_facade PROPERTIES
        LABELS "headless;runtime_core")

    add_executable(test_runtime_bus tests/test_runtime_bus.c
        src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_bus PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_runtime_bus PRIVATE BREAK_RUNTIME_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_bus PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_bus PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_bus PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_bus PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_bus PRIVATE runtime_core_test)
    add_test(NAME test_runtime_bus COMMAND test_runtime_bus)
    set_tests_properties(test_runtime_bus PROPERTIES
        LABELS "headless;runtime_core")

    add_executable(test_runtime_metrics tests/test_runtime_metrics.c
        src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_metrics PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_runtime_metrics PRIVATE BREAK_RUNTIME_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_metrics PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_metrics PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_metrics PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_metrics PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_metrics PRIVATE runtime_core_test)
    add_test(NAME test_runtime_metrics COMMAND test_runtime_metrics)
    set_tests_properties(test_runtime_metrics PROPERTIES
        LABELS "headless;runtime_core")

    add_executable(test_runtime_mainloop tests/test_runtime_mainloop.c
        src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_mainloop PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_mainloop PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_mainloop PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_mainloop PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_mainloop PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_mainloop PRIVATE runtime_core_test)
    add_test(NAME test_runtime_mainloop COMMAND test_runtime_mainloop)
    set_tests_properties(test_runtime_mainloop PROPERTIES
        LABELS "headless;runtime_core")

    # The platform adapter against the display-free mobile platform layer.
    add_executable(test_runtime_mainloop_platform tests/test_runtime_mainloop_platform.c
        src/runtime/runtime_mainloop_platform.c
        tests/runtime_mainloop_mobile_layer.c src/platform/input.c
        src/platform/input_extended.c src/platform/platform_config.c
        src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_mainloop_platform PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_mainloop_platform PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_mainloop_platform PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_mainloop_platform PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_mainloop_platform PRIVATE kernel32)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_runtime_mainloop_platform PRIVATE ENGINE_PLATFORM_MACOS=1)
    endif()
    target_link_libraries(test_runtime_mainloop_platform PRIVATE runtime_core_test)
    add_test(NAME test_runtime_mainloop_platform COMMAND test_runtime_mainloop_platform)
    set_tests_properties(test_runtime_mainloop_platform PROPERTIES
        LABELS "headless;runtime_core")

    # Formal thread + IO/VFS facade focused tests (Task 5). vfs.c/log.c are
    # compiled beside the test: the facade reads through a borrowed VFS whose
    # symbols resolve at this final link (same pattern as the task facade
    # resolving the legacy TaskSystem). The compatibility async loader is not
    # involved in this facade test.
    add_executable(test_runtime_io tests/test_runtime_io.c
        src/asset/vfs.c src/core/crc32.c src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_io PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_runtime_io PRIVATE BREAK_RUNTIME_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_io PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_io PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_io PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_io PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_io PRIVATE runtime_core_test)
    add_test(NAME test_runtime_io COMMAND test_runtime_io)
    set_tests_properties(test_runtime_io PROPERTIES
        LABELS "headless;runtime_core")

    if(NOT WIN32)
        add_executable(test_fork_deadline tests/test_fork_deadline.c)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_fork_deadline PRIVATE _POSIX_C_SOURCE=199309L)
        endif()
        add_test(NAME test_fork_deadline COMMAND test_fork_deadline)
        set_tests_properties(test_fork_deadline PROPERTIES
            LABELS "headless" TIMEOUT 30)
    else()
        add_executable(test_tmp_abort tests/test_tmp_abort.c)
        target_compile_definitions(test_tmp_abort PRIVATE _CRT_SECURE_NO_WARNINGS)
        add_test(NAME test_tmp_root_overflow
            COMMAND ${CMAKE_COMMAND}
                "-DPROBE=$<TARGET_FILE:test_tmp_abort>" -DMODE=root
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_tmp_abort.cmake")
        add_test(NAME test_tmp_path_overflow
            COMMAND ${CMAKE_COMMAND}
                "-DPROBE=$<TARGET_FILE:test_tmp_abort>" -DMODE=tmp
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_tmp_abort.cmake")
        set_tests_properties(test_tmp_root_overflow test_tmp_path_overflow
            PROPERTIES LABELS "headless" TIMEOUT 40)
    endif()

    # Reload coordinator + profiler bridge focused tests (Task 6). vfs.c,
    # log.c, profiler.c and time.c are compiled beside the test: the
    # coordinator reads through a borrowed VFS and the profiler bridge hands
    # off to the existing profiler singleton — both resolve at this final
    # link (same pattern as test_runtime_io). The compatibility
    # filewatch.c/hotreload.c are NOT compiled here and stay unchanged; the
    # only seams are break_runtime_reload_notify_file_event() and the
    # owner-thread commit hook.
    add_executable(test_runtime_reload tests/test_runtime_reload.c
        src/asset/vfs.c src/core/crc32.c src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_reload PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_runtime_reload PRIVATE BREAK_RUNTIME_TESTING=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_reload PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_reload PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_reload PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_reload PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_reload PRIVATE runtime_core_test)
    add_test(NAME test_runtime_reload COMMAND test_runtime_reload)
    set_tests_properties(test_runtime_reload PROPERTIES
        LABELS "headless;runtime_core")

    # test_runtime_reload_deps: dependency-driven hot reload through the real
    # coordinator (docs/design/runtime_hot_reload.md).
    add_executable(test_runtime_reload_deps tests/test_runtime_reload_deps.c
        src/asset/vfs.c src/core/crc32.c src/core/log.c src/core/profiler.c src/platform/time.c)
    target_include_directories(test_runtime_reload_deps PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_runtime_reload_deps PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_runtime_reload_deps PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_runtime_reload_deps PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_runtime_reload_deps PRIVATE kernel32)
    endif()
    target_link_libraries(test_runtime_reload_deps PRIVATE runtime_core)
    add_test(NAME test_runtime_reload_deps COMMAND test_runtime_reload_deps)
    set_tests_properties(test_runtime_reload_deps PROPERTIES
        TIMEOUT 60 LABELS "headless;runtime_core;asset")

    # test_ecs_system: needs ecs.c + ecs_system.c + task.c + log.c
    add_executable(test_ecs_system tests/test_ecs_system.c
        src/ecs/ecs.c src/ecs/ecs_system.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_ecs_system PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_ecs_system PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_ecs_system PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_ecs_system PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_ecs_system PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_ecs_system PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_ecs_system PRIVATE kernel32)
    endif()
    add_test(NAME test_ecs_system COMMAND test_ecs_system)

    # test_render_graph: needs render_graph.c + log.c
    add_executable(test_render_graph tests/test_render_graph.c
        src/renderer/render_graph.c src/core/log.c src/math/math.c)
    target_include_directories(test_render_graph PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_render_graph PRIVATE m)
    add_test(NAME test_render_graph COMMAND test_render_graph)

    # test_packet: needs packet.c (no other deps)
    add_executable(test_packet tests/test_packet.c src/network/packet.c)
    target_include_directories(test_packet PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_packet PRIVATE m)
    add_test(NAME test_packet COMMAND test_packet)

    # test_network: needs network.c (BSD sockets / Winsock)
    add_executable(test_network tests/test_network.c src/network/network.c)
    target_include_directories(test_network PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(test_network PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_network PRIVATE
            ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L)
        if(ENGINE_HAVE_LIBSOCKET)
            target_link_libraries(test_network PRIVATE socket)
        endif()
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_network PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_network PRIVATE ws2_32)
    endif()
    add_test(NAME test_network COMMAND test_network)

    add_executable(test_break_online_lobby tests/test_break_online_lobby.c)
    target_include_directories(test_break_online_lobby PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_online_lobby PRIVATE break_online Threads::Threads)
    add_test(NAME test_break_online_lobby COMMAND test_break_online_lobby)
    set_tests_properties(test_break_online_lobby PROPERTIES
        TIMEOUT 20 LABELS "network;online;lobby")

    if(BREAK_ENABLE_CRYPTO)
        add_executable(test_break_online_nat tests/test_break_online_nat.c
            src/network/network.c src/platform/time.c)
        target_include_directories(test_break_online_nat PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_online_nat PRIVATE
            break_online Threads::Threads break_crypto)
        if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
           ENGINE_PLATFORM STREQUAL "harmonyos")
            target_compile_definitions(test_break_online_nat PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_break_online_nat PRIVATE ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_break_online_nat PRIVATE ws2_32)
        endif()
        add_test(NAME test_break_online_nat COMMAND test_break_online_nat)
        set_tests_properties(test_break_online_nat PROPERTIES
            TIMEOUT 30 LABELS "network;online;nat")
    endif()

    if(NOT BREAK_ENABLE_CRYPTO)
        add_executable(test_break_online_nat_nocrypto
            tests/test_break_online_nat_nocrypto.c src/network/network.c)
        target_include_directories(test_break_online_nat_nocrypto PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_online_nat_nocrypto PRIVATE
            break_online Threads::Threads)
        if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
           ENGINE_PLATFORM STREQUAL "harmonyos")
            target_compile_definitions(test_break_online_nat_nocrypto PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_break_online_nat_nocrypto PRIVATE
                ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_break_online_nat_nocrypto PRIVATE ws2_32)
        endif()
        add_test(NAME test_break_online_nat_nocrypto COMMAND test_break_online_nat_nocrypto)
        set_tests_properties(test_break_online_nat_nocrypto PROPERTIES
            TIMEOUT 20 LABELS "network;online;nat;no_crypto")
    endif()

    add_executable(test_break_online_voice tests/test_break_online_voice.c)
    target_include_directories(test_break_online_voice PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_online_voice PRIVATE break_online Threads::Threads m)
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(test_break_online_voice PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_online_voice PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    add_test(NAME test_break_online_voice COMMAND test_break_online_voice)
    set_tests_properties(test_break_online_voice PROPERTIES
        TIMEOUT 20 LABELS "network;online;voice")

    # Mixes the relayed voice of several peers (break_voice_mixer.h).
    add_executable(test_break_voice_mixer tests/test_break_voice_mixer.c
        src/network/network.c)
    target_include_directories(test_break_voice_mixer PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_voice_mixer PRIVATE break_online Threads::Threads m)
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(test_break_voice_mixer PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_break_voice_mixer PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_break_voice_mixer PRIVATE ws2_32)
    endif()
    add_test(NAME test_break_voice_mixer COMMAND test_break_voice_mixer)
    set_tests_properties(test_break_voice_mixer PROPERTIES
        TIMEOUT 20 LABELS "network;online;voice")

    # Mutation fuzzer for BRV1/BRV2 voice datagrams with a reference decoder
    # and a shadow jitter buffer; run by the fuzz smoke lane.
    add_executable(fuzz_break_online_voice EXCLUDE_FROM_ALL
        tests/fuzz_break_online_voice.c src/network/network.c)
    target_include_directories(fuzz_break_online_voice PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_break_online_voice PRIVATE break_online Threads::Threads m)
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(fuzz_break_online_voice PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(fuzz_break_online_voice PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(fuzz_break_online_voice PRIVATE ws2_32)
    endif()

    # Network voice into the mixer: the real receiver feeds an audio PCM
    # stream rendered by the FAKE (device-free) backend.
    add_executable(test_voice_playback tests/test_voice_playback.c
        src/audio/audio.c src/audio/audio_extended.c src/audio/audio_dsp.c src/audio/audio_hrtf.c
        src/network/network.c)
    target_include_directories(test_voice_playback PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_voice_playback PRIVATE break_online Threads::Threads m
        ${CMAKE_DL_LIBS})
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(test_voice_playback PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_voice_playback PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_voice_playback PRIVATE ws2_32)
    endif()
    add_test(NAME test_voice_playback COMMAND test_voice_playback)
    set_tests_properties(test_voice_playback PROPERTIES
        TIMEOUT 20 LABELS "headless;audio;voice")

    add_library(break_online_aspect_test STATIC src/network/break_online_aspect.c)
    set_property(TARGET break_online_aspect_test PROPERTY C_STANDARD 11)
    target_include_directories(break_online_aspect_test PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_compile_definitions(break_online_aspect_test PUBLIC BREAK_ASPECT_TESTING=1)
    target_link_libraries(break_online_aspect_test PUBLIC
        Threads::Threads break_replication_core)

    add_executable(test_break_online_aspect tests/test_break_online_aspect.c)
    target_include_directories(test_break_online_aspect PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_online_aspect PRIVATE break_online_aspect_test m)
    add_test(NAME test_break_online_aspect COMMAND test_break_online_aspect)
    set_tests_properties(test_break_online_aspect PROPERTIES
        TIMEOUT 20 LABELS "network;online;aspect;replication")

    add_executable(test_break_online_aspect_replication
        tests/test_break_online_aspect_replication.c)
    target_include_directories(test_break_online_aspect_replication PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_online_aspect_replication PRIVATE
        break_online break_replication_core m)
    add_test(NAME test_break_online_aspect_replication COMMAND test_break_online_aspect_replication)
    set_tests_properties(test_break_online_aspect_replication PROPERTIES
        TIMEOUT 20 LABELS "network;online;aspect;replication")

    # Focused fragmentation coverage links the formal non-Snowflake core.
    add_executable(test_break_replication_fragment tests/test_break_replication_fragment.c)
    target_include_directories(test_break_replication_fragment PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_replication_fragment PRIVATE break_replication_core)
    add_test(NAME test_break_replication_fragment COMMAND test_break_replication_fragment)
    set_tests_properties(test_break_replication_fragment PROPERTIES
        TIMEOUT 20 LABELS "network;replication;fragmentation")

    add_executable(test_break_replication_wire tests/test_break_replication_wire.c)
    target_include_directories(test_break_replication_wire PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_replication_wire PRIVATE break_replication_core)
    add_test(NAME test_break_replication_wire COMMAND test_break_replication_wire)
    set_tests_properties(test_break_replication_wire PROPERTIES
        TIMEOUT 20 LABELS "network;replication;fragmentation")

    add_executable(test_break_cell_handoff tests/test_break_cell_handoff.c)
    target_include_directories(test_break_cell_handoff PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cell_handoff PRIVATE break_replication_core)
    add_test(NAME test_break_cell_handoff COMMAND test_break_cell_handoff)
    set_tests_properties(test_break_cell_handoff PROPERTIES
        TIMEOUT 120 LABELS "network;replication;world")

    add_executable(test_break_cell_partition tests/test_break_cell_partition.c)
    target_include_directories(test_break_cell_partition PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cell_partition PRIVATE break_replication_core)
    add_test(NAME test_break_cell_partition COMMAND test_break_cell_partition)
    set_tests_properties(test_break_cell_partition PROPERTIES
        TIMEOUT 60 LABELS "network;replication;world")

    add_executable(test_break_cell_balance tests/test_break_cell_balance.c)
    target_include_directories(test_break_cell_balance PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cell_balance PRIVATE break_replication_core)
    add_test(NAME test_break_cell_balance COMMAND test_break_cell_balance)
    set_tests_properties(test_break_cell_balance PROPERTIES
        TIMEOUT 60 LABELS "network;replication;world")

    add_executable(test_break_cell_view tests/test_break_cell_view.c)
    target_include_directories(test_break_cell_view PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cell_view PRIVATE break_replication_core)
    add_test(NAME test_break_cell_view COMMAND test_break_cell_view)
    set_tests_properties(test_break_cell_view PROPERTIES
        TIMEOUT 60 LABELS "network;replication;world")

    if(TARGET break_cell_link)
        add_executable(test_break_cell_link tests/test_break_cell_link.c src/platform/time.c
            src/network/break_cell_link.c src/network/break_replay_window.c src/network/network.c)
        set_property(TARGET test_break_cell_link PROPERTY C_STANDARD 11)
        target_include_directories(test_break_cell_link PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_cell_link PRIVATE BREAK_CELL_LINK_TESTING=1)
        target_link_libraries(test_break_cell_link PRIVATE break_replication_core break_crypto)
        if(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_break_cell_link PRIVATE ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_break_cell_link PRIVATE ws2_32)
        else()
            target_compile_definitions(test_break_cell_link PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
        endif()
        add_test(NAME test_break_cell_link COMMAND test_break_cell_link)
        set_tests_properties(test_break_cell_link PROPERTIES
            TIMEOUT 60 LABELS "network;replication;world;security")
    endif()

    # Adapter-backed test executables link the formal top-level break_net
    # target (defined independent of ENGINE_BUILD_TESTS when
    # BREAK_ENABLE_SNOWFLAKE=ON); engine_demo and dxx_break do not link it.
    if(BREAK_ENABLE_SNOWFLAKE)
        add_executable(test_break_net_adapter tests/test_break_net_adapter.c)
        target_include_directories(test_break_net_adapter PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_net_adapter PRIVATE break_net_test)
        add_test(NAME test_break_net_adapter COMMAND test_break_net_adapter)
        set_tests_properties(test_break_net_adapter PROPERTIES
            TIMEOUT 20 LABELS "network;snowflake")

        add_executable(test_break_net_registry tests/test_break_net_registry.c)
        target_include_directories(test_break_net_registry PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_net_registry PRIVATE break_net_test)
        add_test(NAME test_break_net_registry COMMAND test_break_net_registry)
        set_tests_properties(test_break_net_registry PROPERTIES
            TIMEOUT 20 LABELS "network;snowflake;registry")

        if(BREAK_ENABLE_CRYPTO)
            add_executable(test_break_identity_directory_wire
                tests/test_break_identity_directory_wire.c)
            target_include_directories(test_break_identity_directory_wire PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
            target_link_libraries(test_break_identity_directory_wire PRIVATE break_net_test)
            add_test(NAME test_break_identity_directory_wire
                COMMAND test_break_identity_directory_wire)
            set_tests_properties(test_break_identity_directory_wire PROPERTIES
                TIMEOUT 20 LABELS "network;snowflake;identity-directory")
        endif()

        add_executable(test_break_replication tests/test_break_replication.c)
        target_include_directories(test_break_replication PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_replication PRIVATE break_net_test)
        add_test(NAME test_break_replication COMMAND test_break_replication)
        set_tests_properties(test_break_replication PROPERTIES
            TIMEOUT 20 LABELS "network;snowflake;replication")

        add_executable(test_break_session tests/test_break_session.c)
        target_include_directories(test_break_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
            target_compile_options(test_break_session PRIVATE -Wno-type-limits
                $<$<C_COMPILER_ID:GNU>:-Wno-maybe-uninitialized>)
        endif()
        target_link_libraries(test_break_session PRIVATE break_net_test break_online)
        add_test(NAME test_break_session COMMAND test_break_session)
        set_tests_properties(test_break_session PROPERTIES
            TIMEOUT 20 LABELS "network;snowflake;session")

        add_executable(test_break_replication_session
            tests/test_break_replication_session.c)
        target_include_directories(test_break_replication_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_replication_session PRIVATE
            break_net_test break_online)
        add_test(NAME test_break_replication_session COMMAND test_break_replication_session)
        set_tests_properties(test_break_replication_session PROPERTIES
            TIMEOUT 30 LABELS "network;snowflake;session;replication")

        add_executable(test_break_online_aspect_session
            tests/test_break_online_aspect_session.c)
        target_include_directories(test_break_online_aspect_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_online_aspect_session PRIVATE
            break_net_test break_online)
        add_test(NAME test_break_online_aspect_session COMMAND test_break_online_aspect_session)
        set_tests_properties(test_break_online_aspect_session PROPERTIES
            TIMEOUT 30 LABELS "network;snowflake;session;replication;aspect")

        add_executable(test_break_prediction_session tests/test_break_prediction_session.c)
        target_include_directories(test_break_prediction_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_prediction_session PRIVATE break_net_test break_online)
        add_test(NAME test_break_prediction_session COMMAND test_break_prediction_session)
        set_tests_properties(test_break_prediction_session PROPERTIES
            TIMEOUT 30 LABELS "network;snowflake;session")

        add_executable(test_break_combat_session tests/test_break_combat_session.c)
        target_include_directories(test_break_combat_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_combat_session PRIVATE break_combat break_net_test)
        add_test(NAME test_break_combat_session COMMAND test_break_combat_session)
        set_tests_properties(test_break_combat_session PROPERTIES
            TIMEOUT 30 LABELS "network;snowflake;session;combat")

        add_executable(test_break_projectile_session tests/test_break_projectile_session.c)
        target_include_directories(test_break_projectile_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_projectile_session PRIVATE break_projectile_session)
        add_test(NAME test_break_projectile_session COMMAND test_break_projectile_session)
        set_tests_properties(test_break_projectile_session PROPERTIES
            TIMEOUT 30 LABELS "network;snowflake;session;combat")

        add_executable(test_world_session tests/test_world_session.c)
        target_include_directories(test_world_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_world_session PRIVATE BREAK_WORLD_DELTA_TESTING=1)
        target_link_libraries(test_world_session PRIVATE
            break_net_test break_ecs_replication_test)
        add_test(NAME test_world_session COMMAND test_world_session)
        set_tests_properties(test_world_session PROPERTIES
            TIMEOUT 30 LABELS "ecs;replication;session;wire")

        add_executable(test_world_session_recovery tests/test_world_session_recovery.c)
        target_include_directories(test_world_session_recovery PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_world_session_recovery PRIVATE
            break_net_test break_ecs_replication_test)
        add_test(NAME test_world_session_recovery COMMAND test_world_session_recovery)
        set_tests_properties(test_world_session_recovery PROPERTIES
            TIMEOUT 30 LABELS "ecs;replication;session;wire;recovery")

        add_library(runtime_world_session_test STATIC EXCLUDE_FROM_ALL
            src/runtime/runtime_world_session.c
            src/runtime/runtime_world_session_lifecycle.c)
        set_property(TARGET runtime_world_session_test PROPERTY C_STANDARD 11)
        target_include_directories(runtime_world_session_test PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(runtime_world_session_test PUBLIC BREAK_RUNTIME_TESTING=1)
        target_link_libraries(runtime_world_session_test PUBLIC
            runtime_core_test break_net_test break_ecs_replication_test)

        add_executable(test_world_session_loopback tests/test_world_session_loopback.c
            src/core/log.c src/core/profiler.c src/platform/time.c)
        target_include_directories(test_world_session_loopback PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_world_session_loopback PRIVATE BREAK_WORLD_DELTA_TESTING=1)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_world_session_loopback PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
            target_link_libraries(test_world_session_loopback PRIVATE pthread m)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_world_session_loopback PRIVATE
                ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_world_session_loopback PRIVATE kernel32)
        endif()
        target_link_libraries(test_world_session_loopback PRIVATE
            break_ecs_replication_test runtime_world_session_test runtime_core)
        add_test(NAME test_world_session_loopback COMMAND test_world_session_loopback)
        set_tests_properties(test_world_session_loopback PROPERTIES
            TIMEOUT 60 LABELS "ecs;replication;session;wire;recovery;loopback")

        add_executable(test_runtime_world_session tests/test_runtime_world_session.c
            src/core/log.c src/core/profiler.c src/platform/time.c)
        target_include_directories(test_runtime_world_session PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(test_runtime_world_session PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
            target_link_libraries(test_runtime_world_session PRIVATE pthread m)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(test_runtime_world_session PRIVATE
                ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(test_runtime_world_session PRIVATE kernel32)
        endif()
        target_link_libraries(test_runtime_world_session PRIVATE
            runtime_world_session_test runtime_core)
        add_test(NAME test_runtime_world_session COMMAND test_runtime_world_session)
        set_tests_properties(test_runtime_world_session PROPERTIES
            TIMEOUT 60 LABELS "headless;runtime_core;ecs;replication;session")
        add_test(NAME test_runtime_world_session_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DADAPTER_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/runtime/runtime_world_session.c
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_runtime_world_session_target_contract.cmake)
        set_tests_properties(test_runtime_world_session_target_contract PROPERTIES
            LABELS "headless;runtime_core;platform_contract")

        add_executable(test_break_online_aspect_session_link
            tests/test_break_online_aspect_session_link.c)
        target_include_directories(test_break_online_aspect_session_link PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_online_aspect_session_link PRIVATE
            break_net_test)
        add_test(NAME test_break_online_aspect_session_link
            COMMAND test_break_online_aspect_session_link)
        set_tests_properties(test_break_online_aspect_session_link PROPERTIES
            TIMEOUT 30 LABELS "network;snowflake;session;replication;aspect")

        # Stage 5 Phase D Task 2: TLS transport mode. The self-signed PEM
        # fixtures are referenced in place from the pinned Snowflake tree
        # (no copies); the macro mirrors snow's SNOW_TEST_SSL_FIXTURE_DIR
        # stringize idiom.
        add_executable(test_break_net_tls tests/test_break_net_tls.c)
        target_include_directories(test_break_net_tls PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_net_tls PRIVATE
            BREAK_TEST_SSL_FIXTURE_DIR=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl)
        target_link_libraries(test_break_net_tls PRIVATE break_net_test)
        add_test(NAME test_break_net_tls COMMAND test_break_net_tls)
        set_tests_properties(test_break_net_tls PROPERTIES
            TIMEOUT 20 LABELS "network;snowflake;tls")
    endif()

    # test_net_loop: platform-optimal event loop (kqueue/epoll/IOCP).
    # Backend source is selected the same way the engine target does it.
    add_executable(test_net_loop tests/test_net_loop.c
        src/network/network.c src/platform/time.c ${NET_LOOP_BACKEND_SRC})
    target_include_directories(test_net_loop PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "android" OR
       ENGINE_PLATFORM STREQUAL "harmonyos")
        target_compile_definitions(test_net_loop PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
        target_compile_definitions(test_net_loop PRIVATE ENGINE_NET_LOOP_TESTING=1)
        target_link_libraries(test_net_loop PRIVATE pthread)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_net_loop PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_net_loop PRIVATE ws2_32 mswsock)
    elseif(ENGINE_PLATFORM STREQUAL "macos" OR ENGINE_PLATFORM STREQUAL "ios")
        target_compile_definitions(test_net_loop PRIVATE ENGINE_PLATFORM_MACOS=1)
        target_compile_definitions(test_net_loop PRIVATE ENGINE_NET_LOOP_TESTING=1)
        target_link_libraries(test_net_loop PRIVATE pthread)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_net_loop PRIVATE
            ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L ENGINE_NET_LOOP_TESTING=1)
        if(ENGINE_HAVE_LIBSOCKET)
            target_link_libraries(test_net_loop PRIVATE socket)
        endif()
    endif()
    if(ENGINE_NET_IOURING AND ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_net_loop PRIVATE ENGINE_NET_IOURING=1)
    endif()
    add_test(NAME test_net_loop COMMAND test_net_loop)

    # QNX net_loop coverage on host: the poll backend is plain POSIX, so the
    # generic semantics suite plus the QNX fault-injection section run
    # unchanged on the linux/macos headless lanes. On a real QNX target the
    # primary target above already compiles the poll backend.
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "macos")
        add_executable(test_net_loop_qnx tests/test_net_loop.c
            src/network/network.c src/platform/time.c src/network/net_loop_poll.c)
        target_include_directories(test_net_loop_qnx PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_net_loop_qnx PRIVATE
            ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L ENGINE_NET_LOOP_TESTING=1)
        target_link_libraries(test_net_loop_qnx PRIVATE pthread)
        add_test(NAME test_net_loop_qnx COMMAND test_net_loop_qnx)
        set_tests_properties(test_net_loop_qnx PROPERTIES
            LABELS "headless;platform_contract")
    endif()

    # QNX efficiency smoke: portable throughput floors for the subsystems a
    # QNX headless deployment exercises — the poll net_loop backend, the task
    # system, and the myui offscreen draw pipeline. Compiled with the QNX
    # platform define so the poll backend is the code under test; the same
    # binary shape runs on a QNX target (docs/qnx_compat.md).
    # POSIX-only (poll, BSD sockets, clock_gettime): not built on Windows.
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "macos"
       OR ENGINE_PLATFORM STREQUAL "qnx")
        add_executable(test_qnx_perf_smoke tests/test_qnx_perf_smoke.c
            src/network/network.c src/platform/time.c src/network/net_loop_poll.c
            src/task/task.c src/platform/platform_cpu.c src/core/log.c)
        target_include_directories(test_qnx_perf_smoke PRIVATE
            ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
        target_compile_definitions(test_qnx_perf_smoke PRIVATE
            ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200809L)
        if(ENGINE_PLATFORM STREQUAL "macos")
            # _POSIX_C_SOURCE hides sysconf(_SC_NPROCESSORS_ONLN) on Darwin.
            target_compile_definitions(test_qnx_perf_smoke PRIVATE _DARWIN_C_SOURCE)
        endif()
        target_link_libraries(test_qnx_perf_smoke PRIVATE myui_core m)
        if(NOT ENGINE_PLATFORM STREQUAL "qnx")
            # QNX 8 folds pthread into libc; hosts still need -lpthread.
            target_link_libraries(test_qnx_perf_smoke PRIVATE pthread)
        endif()
        if(ENGINE_HAVE_LIBSOCKET)
            target_link_libraries(test_qnx_perf_smoke PRIVATE socket)
        endif()
        add_test(NAME test_qnx_perf_smoke COMMAND test_qnx_perf_smoke)
        set_tests_properties(test_qnx_perf_smoke PROPERTIES
            LABELS "headless;platform_contract" TIMEOUT 90)
    endif()

    # test_net_replication: transform snapshot broadcast over UDP loopback
    add_executable(test_net_replication tests/test_net_replication.c
        src/network/net_replication.c src/core/string.c src/network/packet.c src/network/network.c
        src/platform/time.c)
    target_include_directories(test_net_replication PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_net_replication PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_net_replication PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L)
        # QNX libm provides __isfinitef; glibc inlines isfinite so the linux
        # branch above links no math library.
        target_link_libraries(test_net_replication PRIVATE m)
        if(ENGINE_HAVE_LIBSOCKET)
            target_link_libraries(test_net_replication PRIVATE socket)
        endif()
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_net_replication PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_net_replication PRIVATE ws2_32)
    endif()
    add_test(NAME test_net_replication COMMAND test_net_replication)

    # R389: mutation fuzzer for the replication receive path (remote input).
    # Same usage as fuzz_scene_serial / fuzz_vfs_pak: EXCLUDE_FROM_ALL, build
    # explicitly and run by hand under ASan/UBSan.
    add_executable(fuzz_net_packet EXCLUDE_FROM_ALL tests/fuzz_net_packet.c
        src/network/net_replication.c src/core/string.c src/network/packet.c src/network/network.c
        src/platform/time.c src/core/log.c)
    target_include_directories(fuzz_net_packet PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(fuzz_net_packet PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=200112L)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(fuzz_net_packet PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=200112L)
        target_link_libraries(fuzz_net_packet PRIVATE m)
        if(ENGINE_HAVE_LIBSOCKET)
            target_link_libraries(fuzz_net_packet PRIVATE socket)
        endif()
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(fuzz_net_packet PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(fuzz_net_packet PRIVATE ws2_32)
    endif()

    # test_string: needs string.c (no other deps)
    add_executable(test_string tests/test_string.c src/core/string.c)
    target_include_directories(test_string PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_string PRIVATE m)
    add_test(NAME test_string COMMAND test_string)

    # test_alloc: needs alloc.c + log.c
    add_executable(test_alloc tests/test_alloc.c src/core/alloc.c src/core/log.c)
    target_include_directories(test_alloc PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_alloc PRIVATE m)
    add_test(NAME test_alloc COMMAND test_alloc)

    # test_break_version: product version/build identity (core TU, like log.c)
    add_executable(test_break_version tests/test_break_version.c src/core/break_version.c)
    target_include_directories(test_break_version PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_break_version PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
    target_link_libraries(test_break_version PRIVATE m)
    add_test(NAME test_break_version COMMAND test_break_version)

    # Tool-only recursive traversal shares the PAL implementation but keeps
    # its own fault-injection executable; production has no test globals.
    add_executable(test_pak_tree tests/test_pak_tree.c tools/pak_tree.c
        src/platform/platform_fs.c)
    target_include_directories(test_pak_tree PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_pak_tree PRIVATE m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_pak_tree PRIVATE PAK_TREE_TEST_WRAP_FS=1)
        target_link_options(test_pak_tree PRIVATE "-Wl,--wrap=readdir")
    endif()
    add_test(NAME test_pak_tree COMMAND test_pak_tree)
    set_tests_properties(test_pak_tree PROPERTIES LABELS "headless;asset;platform")

    # Stage 5 Phase A Task 3: write-side PAL (PlatformAtomicWriter /
    # platform_mkdir / platform_file_size). platform_fs.c's single production
    # owner is the engine target; this test compiles the TU inline (the
    # test_editor_assets precedent — exactly one definition per binary).
    add_executable(test_platform_fs_write tests/test_platform_fs_write.c src/platform/platform_fs.c)
    target_include_directories(test_platform_fs_write PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_platform_fs_write PRIVATE m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_platform_fs_write PRIVATE KERNEL_TEST_WRAP_FS=1)
        target_link_options(test_platform_fs_write PRIVATE
            "-Wl,--wrap=fsync" "-Wl,--wrap=rename" "-Wl,--wrap=readdir")
    endif()
    add_test(NAME test_platform_fs_write COMMAND test_platform_fs_write)
    set_tests_properties(test_platform_fs_write PROPERTIES LABELS "headless;platform")

    add_executable(test_log tests/test_log.c src/core/log.c)
    target_include_directories(test_log PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_log COMMAND test_log)
    set_tests_properties(test_log PROPERTIES LABELS "headless;core")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(test_log_threads tests/test_log.c src/core/log.c)
        target_include_directories(test_log_threads PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_log_threads PRIVATE LOG_TEST_THREADS=1)
        target_link_libraries(test_log_threads PRIVATE Threads::Threads)
        add_test(NAME test_log_threads COMMAND test_log_threads)
        set_tests_properties(test_log_threads PROPERTIES LABELS "headless;core")
    endif()

    add_executable(test_break_cvar tests/test_break_cvar.c
        src/platform/platform_fs.c)
    target_include_directories(test_break_cvar PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cvar PRIVATE break_console)
    add_test(NAME test_break_cvar COMMAND test_break_cvar)
    set_tests_properties(test_break_cvar PROPERTIES LABELS "headless;system")

    add_executable(test_break_console tests/test_break_console.c
        src/platform/platform_fs.c)
    target_include_directories(test_break_console PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_console PRIVATE break_console)
    add_test(NAME test_break_console COMMAND test_break_console)
    set_tests_properties(test_break_console PROPERTIES LABELS "headless;system")

    add_executable(test_break_cvar_group tests/test_break_cvar_group.c
        src/platform/platform_fs.c)
    target_include_directories(test_break_cvar_group PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_cvar_group PRIVATE break_console)
    add_test(NAME test_break_cvar_group COMMAND test_break_cvar_group)
    set_tests_properties(test_break_cvar_group PROPERTIES LABELS "headless;system")

    add_executable(test_break_system_event tests/test_break_system_event.c)
    target_include_directories(test_break_system_event PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_system_event PRIVATE break_console)
    add_test(NAME test_break_system_event COMMAND test_break_system_event)
    set_tests_properties(test_break_system_event PROPERTIES LABELS "headless;system")

    add_test(NAME test_break_console_target_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
            -DREQUIRE_CONSUMERS=ON
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_console_target_contract.cmake)
    set_tests_properties(test_break_console_target_contract PROPERTIES
        LABELS "headless;system;platform_contract")

    if(WIN32)
        # Includes platform_fs.c with FindNextFileA redirected to a fault fake.
        add_executable(test_platform_fs_win32_faults tests/test_platform_fs_win32_faults.c
            tools/pak_tree.c)
        target_include_directories(test_platform_fs_win32_faults PRIVATE ${TEST_INCLUDE_DIRS})
        add_test(NAME test_platform_fs_win32_faults COMMAND test_platform_fs_win32_faults)
        set_tests_properties(test_platform_fs_win32_faults PROPERTIES
            LABELS "headless;platform")
    endif()

    if(TARGET break_system)
        add_executable(test_break_xml tests/test_break_xml.c)
        target_include_directories(test_break_xml PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_xml PRIVATE break_system)
        add_test(NAME test_break_xml COMMAND test_break_xml)
        set_tests_properties(test_break_xml PROPERTIES LABELS "headless;system")

        function(break_system_add_test_plugin target_name)
            add_library(${target_name} SHARED tests/fixtures/break_system_test_plugin.c)
            target_include_directories(${target_name} PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/src
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures)
            target_compile_definitions(${target_name} PRIVATE ${ARGN})
        endfunction()
        break_system_add_test_plugin(break_system_test_plugin_a
            BREAK_TEST_PLUGIN_NAME="system-test-a"
            BREAK_TEST_PLUGIN_BUILD_ID="system-test-a"
            BREAK_TEST_PLUGIN_EVENT=11)
        break_system_add_test_plugin(break_system_test_plugin_b
            BREAK_TEST_PLUGIN_NAME="system-test-b"
            BREAK_TEST_PLUGIN_BUILD_ID="system-test-b"
            BREAK_TEST_PLUGIN_EVENT=22)
        break_system_add_test_plugin(break_system_test_plugin_bad_abi
            BREAK_TEST_PLUGIN_NAME="system-test-bad-abi"
            BREAK_TEST_PLUGIN_BUILD_ID="system-test-bad-abi"
            BREAK_TEST_PLUGIN_EVENT=33
            BREAK_TEST_PLUGIN_ABI=99u)
        break_system_add_test_plugin(break_system_test_plugin_register_fail
            BREAK_TEST_PLUGIN_NAME="system-test-register-fail"
            BREAK_TEST_PLUGIN_BUILD_ID="system-test-register-fail"
            BREAK_TEST_PLUGIN_EVENT=44
            BREAK_TEST_REGISTER_RESULT=0)
        break_system_add_test_plugin(break_system_test_plugin_no_entry
            BREAK_TEST_NO_ENTRY=1)
        break_system_add_test_plugin(break_system_test_plugin_attacker
            BREAK_TEST_PLUGIN_NAME="system-test-a"
            BREAK_TEST_PLUGIN_BUILD_ID="system-test-a"
            BREAK_TEST_PLUGIN_EVENT=99
            BREAK_TEST_CONSTRUCTOR_MARK_PATH="${CMAKE_CURRENT_BINARY_DIR}/break-system-attacker-constructor.marker")

        add_executable(test_break_plugin tests/test_break_plugin.c
            src/system/break_plugin.c src/platform/platform_dynamic.c)
        target_include_directories(test_break_plugin PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_plugin PRIVATE
            BREAK_SYSTEM_TESTING=1
            BREAK_TEST_PLUGIN_A_PATH="$<TARGET_FILE:break_system_test_plugin_a>"
            BREAK_TEST_PLUGIN_B_PATH="$<TARGET_FILE:break_system_test_plugin_b>"
            BREAK_TEST_PLUGIN_BAD_ABI_PATH="$<TARGET_FILE:break_system_test_plugin_bad_abi>"
            BREAK_TEST_PLUGIN_REGISTER_FAIL_PATH="$<TARGET_FILE:break_system_test_plugin_register_fail>"
            BREAK_TEST_PLUGIN_NO_ENTRY_PATH="$<TARGET_FILE:break_system_test_plugin_no_entry>"
            BREAK_TEST_PLUGIN_ATTACKER_PATH="$<TARGET_FILE:break_system_test_plugin_attacker>"
            BREAK_TEST_ATTACKER_MARK_PATH="${CMAKE_CURRENT_BINARY_DIR}/break-system-attacker-constructor.marker")
        add_dependencies(test_break_plugin
            break_system_test_plugin_a break_system_test_plugin_b
            break_system_test_plugin_bad_abi break_system_test_plugin_register_fail
            break_system_test_plugin_no_entry break_system_test_plugin_attacker)
        target_link_libraries(test_break_plugin PRIVATE break_crypto ${CMAKE_DL_LIBS})
        if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "windows")
            add_test(NAME test_break_plugin COMMAND test_break_plugin)
            set_tests_properties(test_break_plugin PROPERTIES LABELS "headless;system")
        endif()

        add_executable(test_break_plugin_unsupported tests/test_break_plugin.c
            src/system/break_plugin.c src/platform/platform_dynamic.c)
        target_include_directories(test_break_plugin_unsupported PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_plugin_unsupported PRIVATE
            BREAK_SYSTEM_TESTING=1 BREAK_SYSTEM_TEST_UNSUPPORTED=1
            BREAK_TEST_PLUGIN_A_PATH="$<TARGET_FILE:break_system_test_plugin_a>"
            BREAK_TEST_PLUGIN_B_PATH="$<TARGET_FILE:break_system_test_plugin_b>"
            BREAK_TEST_PLUGIN_BAD_ABI_PATH="$<TARGET_FILE:break_system_test_plugin_bad_abi>"
            BREAK_TEST_PLUGIN_REGISTER_FAIL_PATH="$<TARGET_FILE:break_system_test_plugin_register_fail>"
            BREAK_TEST_PLUGIN_NO_ENTRY_PATH="$<TARGET_FILE:break_system_test_plugin_no_entry>"
            BREAK_TEST_PLUGIN_ATTACKER_PATH="$<TARGET_FILE:break_system_test_plugin_attacker>"
            BREAK_TEST_ATTACKER_MARK_PATH="${CMAKE_CURRENT_BINARY_DIR}/break-system-attacker-constructor.marker")
        add_dependencies(test_break_plugin_unsupported
            break_system_test_plugin_a break_system_test_plugin_b
            break_system_test_plugin_bad_abi break_system_test_plugin_register_fail
            break_system_test_plugin_no_entry break_system_test_plugin_attacker)
        target_link_libraries(test_break_plugin_unsupported PRIVATE break_crypto ${CMAKE_DL_LIBS})
        add_test(NAME test_break_plugin_unsupported COMMAND test_break_plugin_unsupported)
        set_tests_properties(test_break_plugin_unsupported PROPERTIES LABELS "headless;system")

        # Editor plugin host end-to-end: real fixture plugins register
        # commands through BreakEditorPluginApi (editor_plugin_host.h).
        add_library(test_editor_fixture_plugin SHARED tests/fixtures/editor_test_plugin.c)
        target_include_directories(test_editor_fixture_plugin PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        add_library(test_editor_fixture_plugin_fail SHARED tests/fixtures/editor_test_plugin.c)
        target_include_directories(test_editor_fixture_plugin_fail PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_compile_definitions(test_editor_fixture_plugin_fail PRIVATE
            EDITOR_TEST_PLUGIN_NAME="editor-test-plugin-fail"
            EDITOR_TEST_PLUGIN_BUILD_ID="editor-test-plugin-fail"
            EDITOR_TEST_REGISTER_RESULT=0)
        add_executable(test_editor_plugin_load tests/test_editor_plugin_load.c
            src/editor/editor_plugin_loader.c)
        target_include_directories(test_editor_plugin_load PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_editor_plugin_load PRIVATE
            EDITOR_TEST_PLUGIN_PATH="$<TARGET_FILE:test_editor_fixture_plugin>"
            EDITOR_TEST_PLUGIN_FAIL_PATH="$<TARGET_FILE:test_editor_fixture_plugin_fail>")
        add_dependencies(test_editor_plugin_load
            test_editor_fixture_plugin test_editor_fixture_plugin_fail)
        target_link_libraries(test_editor_plugin_load PRIVATE break_editor_test break_system)
        if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "windows")
            add_test(NAME test_editor_plugin_load COMMAND test_editor_plugin_load)
            set_tests_properties(test_editor_plugin_load PROPERTIES LABELS "headless;editor;system")
        endif()

        add_test(NAME test_break_system_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_LIST_FILE}
                -DXML_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/system/break_xml.c
                -DDYNAMIC_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/platform_dynamic.c
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_system_target_contract.cmake)
        set_tests_properties(test_break_system_target_contract PROPERTIES
            LABELS "headless;system")
    endif()

    # Stage 5 Phase A Task 2: break_crypto known-answer/misuse tests link the
    # formal library; the contract ctest pins the target shape, the
    # engine/engine_demo/dxx_break/editor no-link rule, the nm export gate
    # (exactly 8 public symbols), and a minimal archive-only link test.
    # Link-check library for the crypto/update contract scripts. macOS has no
    # libcrypto on the default search path; Windows has no -lcrypto at all.
    # Resolved here (not inside a generator expression: MSVC's
    # OPENSSL_CRYPTO_LIBRARY is an optimized;...;debug;... list whose
    # semicolons would split the genex).
    # The contract scripts link a bare compiler invocation against the tree's
    # archives; with cl.exe that defaults to the static CRT, which cannot
    # resolve the dynamic-CRT imports the archives carry.
    set(BREAK_CONTRACT_CRT_FLAGS "")
    if(MSVC)
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            set(BREAK_CONTRACT_CRT_FLAGS "/MDd")
        else()
            set(BREAK_CONTRACT_CRT_FLAGS "/MD")
        endif()
    elseif(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang")
        # A bare clang driver picks its default linker by build: LLVM 20 on the
        # GitHub runner uses MSVC link.exe, which cannot resolve the __imp_
        # CRT imports the tree's archives carry (LNK1120). The tree's own
        # targets link with lld-link; do the same here.
        set(BREAK_CONTRACT_CRT_FLAGS "-fuse-ld=lld-link")
    endif()
    set(BREAK_CONTRACT_LIBCRYPTO "")
    if(APPLE)
        set(BREAK_CONTRACT_LIBCRYPTO "${OPENSSL_CRYPTO_LIBRARY}")
    elseif(WIN32)
        set(BREAK_CONTRACT_LIBCRYPTO "$<TARGET_LINKER_FILE:OpenSSL::Crypto>")
    endif()
    if(BREAK_ENABLE_CRYPTO)
        add_executable(test_break_crypto tests/test_break_crypto.c)
        target_include_directories(test_break_crypto PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_crypto PRIVATE break_crypto)
        add_test(NAME test_break_crypto COMMAND test_break_crypto)

        # The contract script compiles a tiny checker against the production
        # archive with the system compiler; sanitizer trees must propagate
        # their instrumentation flags or the archive's sanitizer runtime
        # references would not resolve.
        set(BREAK_CRYPTO_CONTRACT_SAN "")
        string(APPEND BREAK_CRYPTO_CONTRACT_SAN " ${BREAK_CONTRACT_CRT_FLAGS}")
        if(ENGINE_USE_ASAN OR CMAKE_C_FLAGS MATCHES "fsanitize=address")
            string(APPEND BREAK_CRYPTO_CONTRACT_SAN " -fsanitize=address")
            if(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
                # Match the tree's dynamic-CRT flags or the static ASan runtime
                # collides with the archive's msvcrt (duplicate malloc/free).
                string(APPEND BREAK_CRYPTO_CONTRACT_SAN " -D_DLL -D_MT -Xclang --dependent-lib=msvcrt")
            endif()
        endif()
        if(ENGINE_USE_UBSAN)
            string(APPEND BREAK_CRYPTO_CONTRACT_SAN " -fsanitize=undefined")
        endif()
        if(ENGINE_USE_TSAN)
            string(APPEND BREAK_CRYPTO_CONTRACT_SAN " -fsanitize=thread")
        endif()
        add_test(NAME test_break_crypto_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DCRYPTO_CONTRACT_ARCHIVE=$<TARGET_FILE:break_crypto>
                -DCRYPTO_CONTRACT_CC=${CMAKE_C_COMPILER}
                -DCRYPTO_CONTRACT_NM=${CMAKE_NM}
                "-DCRYPTO_CONTRACT_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DCRYPTO_CONTRACT_INCLUDE=${CMAKE_CURRENT_SOURCE_DIR}/src
                -DCRYPTO_CONTRACT_WORK=${CMAKE_CURRENT_BINARY_DIR}/crypto_contract_tmp
                -DCRYPTO_CONTRACT_SAN=${BREAK_CRYPTO_CONTRACT_SAN}
                -DCRYPTO_CONTRACT_LIBCRYPTO=${BREAK_CONTRACT_LIBCRYPTO}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_crypto_target_contract.cmake)
        set_tests_properties(test_break_crypto_target_contract PROPERTIES
            LABELS "headless;crypto;platform_contract")

        # Stage 5 Phase A Task 4: break_update tests link the formal library
        # (PUBLIC break_crypto chain); platform_fs.c compiles inline (the
        # test_platform_fs_write precedent — engine keeps sole production
        # ownership of that TU, exactly one definition per binary). The
        # contract ctest pins the target shape, the no-link rule, the nm
        # export gate (exactly 30 public symbols: 15 manifest/store + 13
        # client since Phase B Task 3, + 2 rollout since 2026-10-30), and a
        # minimal archive link test.
        add_executable(test_break_update tests/test_break_update.c src/platform/platform_fs.c)
        target_include_directories(test_break_update PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_update PRIVATE break_update m)
        add_test(NAME test_break_update COMMAND test_break_update)

        # Stage 5 Phase B: update client tests (same inline-platform_fs.c
        # precedent — engine keeps sole production ownership of that TU;
        # links the formal break_update library). Task 1: state machine +
        # A/B slots; Task 2: fake-fetch download/resume suite; Task 3:
        # signed-fixture stage/activate/unstage pipeline suite.
        add_executable(test_break_update_client tests/test_break_update_client.c src/platform/platform_fs.c)
        target_include_directories(test_break_update_client PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_update_client PRIVATE break_update m)
        add_test(NAME test_break_update_client COMMAND test_break_update_client)

        # Sanitizer trees propagate their flags to the contract's
        # system-compiler link test (the crypto contract precedent).
        set(BREAK_UPDATE_CONTRACT_SAN "")
        string(APPEND BREAK_UPDATE_CONTRACT_SAN " ${BREAK_CONTRACT_CRT_FLAGS}")
        if(ENGINE_USE_ASAN OR CMAKE_C_FLAGS MATCHES "fsanitize=address")
            string(APPEND BREAK_UPDATE_CONTRACT_SAN " -fsanitize=address")
            if(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
                # Match the tree's dynamic-CRT flags or the static ASan runtime
                # collides with the archive's msvcrt (duplicate malloc/free).
                string(APPEND BREAK_UPDATE_CONTRACT_SAN " -D_DLL -D_MT -Xclang --dependent-lib=msvcrt")
            endif()
        endif()
        if(ENGINE_USE_UBSAN)
            string(APPEND BREAK_UPDATE_CONTRACT_SAN " -fsanitize=undefined")
        endif()
        if(ENGINE_USE_TSAN)
            string(APPEND BREAK_UPDATE_CONTRACT_SAN " -fsanitize=thread")
        endif()
        add_test(NAME test_break_update_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DUPDATE_CONTRACT_ARCHIVE=$<TARGET_FILE:break_update>
                -DUPDATE_CONTRACT_CRYPTO_ARCHIVE=$<TARGET_FILE:break_crypto>
                -DUPDATE_CONTRACT_CC=${CMAKE_C_COMPILER}
                -DUPDATE_CONTRACT_NM=${CMAKE_NM}
                "-DUPDATE_CONTRACT_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DUPDATE_CONTRACT_INCLUDE=${CMAKE_CURRENT_SOURCE_DIR}/src
                -DUPDATE_CONTRACT_WORK=${CMAKE_CURRENT_BINARY_DIR}/update_contract_tmp
                -DUPDATE_CONTRACT_SAN=${BREAK_UPDATE_CONTRACT_SAN}
                -DUPDATE_CONTRACT_LIBCRYPTO=${BREAK_CONTRACT_LIBCRYPTO}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_update_target_contract.cmake)
        set_tests_properties(test_break_update_target_contract PROPERTIES
            LABELS "headless;update;platform_contract")
    endif()

    # Stage 5 Phase C Tasks 1-3: break_crash record/spool tests link the formal
    # library; platform_fs.c compiles inline (the test_break_update
    # precedent — engine keeps sole production ownership of that TU), and
    # break_version.c compiles inline with the same BREAK_BUILD_ID (the
    # test_break_version precedent) for the Task 2 build-id capture. The
    # contract ctest pins the option gate, the target shape + zero-dep rule,
    # the engine/engine_demo/dxx_break/editor no-link rule, the nm export
    # gate (exactly 39 public symbols), and a minimal archive link test.
    if(BREAK_ENABLE_CRASH)
        add_executable(test_break_crash tests/test_break_crash.c src/platform/platform_fs.c src/core/break_version.c)
        target_include_directories(test_break_crash PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_crash PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        target_link_libraries(test_break_crash PRIVATE break_crash m)
        add_test(NAME test_break_crash COMMAND test_break_crash)
        set_tests_properties(test_break_crash PROPERTIES LABELS "headless;crash")

        if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
            add_executable(test_break_crash_qnx_sim tests/test_break_crash_qnx_sim.c src/crash/break_crash.c src/platform/platform_fs.c src/core/break_version.c)
            target_include_directories(test_break_crash_qnx_sim PRIVATE ${TEST_INCLUDE_DIRS})
            target_compile_definitions(test_break_crash_qnx_sim PRIVATE BREAK_CRASH_QNX_SIM=1 BREAK_BUILD_ID="${BREAK_BUILD_ID}")
            target_link_options(test_break_crash_qnx_sim PRIVATE "-Wl,--wrap=sigaction" "-Wl,--wrap=sigprocmask" "-Wl,--wrap=pthread_self")
            target_link_libraries(test_break_crash_qnx_sim PRIVATE m)
            add_test(NAME test_break_crash_qnx_sim COMMAND test_break_crash_qnx_sim)
            set_tests_properties(test_break_crash_qnx_sim PROPERTIES LABELS "headless;crash;host_sim")
        endif()

        # Sanitizer trees propagate their flags to the contract's
        # system-compiler link test (the crypto/update contract precedent).
        set(BREAK_CRASH_CONTRACT_SAN "")
        string(APPEND BREAK_CRASH_CONTRACT_SAN " ${BREAK_CONTRACT_CRT_FLAGS}")
        if(ENGINE_USE_ASAN OR CMAKE_C_FLAGS MATCHES "fsanitize=address")
            string(APPEND BREAK_CRASH_CONTRACT_SAN " -fsanitize=address")
            if(WIN32 AND CMAKE_C_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
                # Match the tree's dynamic-CRT flags or the static ASan runtime
                # collides with the archive's msvcrt (duplicate malloc/free).
                string(APPEND BREAK_CRASH_CONTRACT_SAN " -D_DLL -D_MT -Xclang --dependent-lib=msvcrt")
            endif()
        endif()
        if(ENGINE_USE_UBSAN)
            string(APPEND BREAK_CRASH_CONTRACT_SAN " -fsanitize=undefined")
        endif()
        if(ENGINE_USE_TSAN)
            string(APPEND BREAK_CRASH_CONTRACT_SAN " -fsanitize=thread")
        endif()
        add_test(NAME test_break_crash_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DCRASH_CONTRACT_ARCHIVE=$<TARGET_FILE:break_crash>
                -DCRASH_CONTRACT_CC=${CMAKE_C_COMPILER}
                -DCRASH_CONTRACT_NM=${CMAKE_NM}
                "-DCRASH_CONTRACT_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DCRASH_CONTRACT_INCLUDE=${CMAKE_CURRENT_SOURCE_DIR}/src
                -DCRASH_CONTRACT_WORK=${CMAKE_CURRENT_BINARY_DIR}/crash_contract_tmp
                -DCRASH_CONTRACT_SAN=${BREAK_CRASH_CONTRACT_SAN}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_crash_target_contract.cmake)
        set_tests_properties(test_break_crash_target_contract PROPERTIES
            LABELS "headless;crash;platform_contract")
    endif()

    if(TARGET core_app_diagnostics)
        add_executable(test_core_app_diagnostics tests/test_core_app_diagnostics.c
            src/platform/platform_fs.c src/core/break_version.c)
        target_include_directories(test_core_app_diagnostics PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_core_app_diagnostics PRIVATE
            BREAK_BUILD_ID="${BREAK_BUILD_ID}"
            CORE_APP_CRASH_RECORD_PATH="$<TARGET_FILE:core_app_crash_record>")
        target_link_libraries(test_core_app_diagnostics PRIVATE core_app_diagnostics m)
        add_test(NAME test_core_app_diagnostics COMMAND test_core_app_diagnostics)
        set_tests_properties(test_core_app_diagnostics PROPERTIES
            LABELS "headless;core_app;crash" TIMEOUT 180)

        add_executable(core_app_crash_record tests/core_app_crash_record.c
            src/platform/platform_fs.c src/core/break_version.c)
        target_include_directories(core_app_crash_record PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(core_app_crash_record PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        target_link_libraries(core_app_crash_record PRIVATE break_crash m)
        add_dependencies(test_core_app_diagnostics core_app_crash_record)
        add_dependencies(core_app_crash_record core_app)

        add_test(NAME test_core_app_crash_context
            COMMAND ${CMAKE_COMMAND}
                -DCORE_APP=$<TARGET_FILE:core_app>
                -DCRASH_RECORD=$<TARGET_FILE:core_app_crash_record>
                -DASSET_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/core_app_crash_context
                -DFAULT_LIBRARY=${_core_app_lifecycle_fault_library}
                -DFAULT_SUPPORTED=${_core_app_lifecycle_fault_supported}
                -DSANITIZER_PRELOAD=${_core_app_crash_sanitizer_preload}
                -DSANITIZER_ASAN=${ENGINE_USE_ASAN}
                -DSANITIZER_TSAN=${ENGINE_USE_TSAN}
                -DSANITIZER_UBSAN=${ENGINE_USE_UBSAN}
                -DCROSSCOMPILING=${CMAKE_CROSSCOMPILING}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_crash_context.cmake)
        set_tests_properties(test_core_app_crash_context PROPERTIES
            LABELS "headless;core_app;crash;lifecycle"
            SKIP_RETURN_CODE 77
            SKIP_REGULAR_EXPRESSION "UNVERIFIED: core_app crash-context full-process case skipped:"
            TIMEOUT 120)
    endif()

    # test_pbr_math: CPU reference Cook-Torrance PBR (header-only, R579)
    add_executable(test_pbr_math tests/test_pbr_math.c)
    target_include_directories(test_pbr_math PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_pbr_math PRIVATE m)
    add_test(NAME test_pbr_math COMMAND test_pbr_math)

    # test_pool: fixed-size block allocator
    add_executable(test_pool tests/test_pool.c src/core/pool.c src/core/log.c)
    target_include_directories(test_pool PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_pool PRIVATE m)
    add_test(NAME test_pool COMMAND test_pool)

    # test_mipmap_stream: streaming residency/eviction over async loader + VFS
    add_executable(test_mipmap_stream tests/test_mipmap_stream.c
        src/asset/mipmap_stream.c src/asset/async_loader.c src/asset/decode_pipeline.c src/asset/vfs.c src/core/crc32.c
        src/platform/time.c src/core/log.c external/stb_image_impl.c)
    target_include_directories(test_mipmap_stream PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_mipmap_stream PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_mipmap_stream PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_mipmap_stream PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_mipmap_stream PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_mipmap_stream PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_mipmap_stream PRIVATE kernel32)
    endif()
    add_test(NAME test_mipmap_stream COMMAND test_mipmap_stream)

    # test_audio: 3D distance attenuation model and playback recovery (inline
    # audio.c; opens the default output only when the host has one)
    add_executable(test_audio tests/test_audio.c src/audio/audio_extended.c src/audio/audio_dsp.c
        src/audio/audio_hrtf.c)
    target_include_directories(test_audio PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio PRIVATE m Threads::Threads)
    target_compile_definitions(test_audio PRIVATE AUDIO_REFERENCE_TEST_HOOK=reference_test_hook)
    target_compile_definitions(test_audio PRIVATE
        AUDIO_SWITCH_START_TEST_HOOK=switch_start_test_hook)
    add_test(NAME test_audio COMMAND test_audio)
    # default_playback_reopen_keeps_rendering opens and reopens the real
    # default output, which races inside libpulse like the core_app device
    # tests.
    if(ENGINE_USE_TSAN AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_property(TEST test_audio APPEND PROPERTY ENVIRONMENT
            "TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tests/core_app_audio_device_tsan.supp")
    endif()

    add_executable(test_audio_extended tests/test_audio_extended.c
        src/audio/audio_dsp.c src/audio/audio_hrtf.c)
    target_include_directories(test_audio_extended PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_extended PRIVATE m)
    target_compile_definitions(test_audio_extended PRIVATE
        AUDIO_SPATIAL_TEST_HOOK=test_spatial_interleave
        AUDIO_VOICE_READ_TEST_HOOK=test_voice_read_interleave
        AUDIO_SPATIAL_PUBLISH_TEST_HOOK=test_listener_start_interleave)
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_audio_extended PRIVATE _POSIX_C_SOURCE=199309L)
    endif()
    add_test(NAME test_audio_extended COMMAND test_audio_extended)

    add_executable(test_audio_dsp tests/test_audio_dsp.c src/audio/audio_dsp.c)
    target_include_directories(test_audio_dsp PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_dsp PRIVATE m)
    add_test(NAME test_audio_dsp COMMAND test_audio_dsp)

    add_executable(test_audio_hrtf tests/test_audio_hrtf.c src/audio/audio_hrtf.c)
    target_include_directories(test_audio_hrtf PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_hrtf PRIVATE m)
    add_test(NAME test_audio_hrtf COMMAND test_audio_hrtf)

    # Editor audio preview output: the PCM stream sink and the preview on the
    # FAKE backend (the editor document comes from break_editor_test).
    add_executable(test_editor_audio_sink tests/test_editor_audio_sink.c
        apps/editor/editor_audio_sink.c apps/editor/editor_audio_preview.c
        src/audio/audio.c src/audio/audio_extended.c src/audio/audio_dsp.c src/audio/audio_hrtf.c)
    target_include_directories(test_editor_audio_sink PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor)
    target_link_libraries(test_editor_audio_sink PRIVATE break_editor_test Threads::Threads m
        ${CMAKE_DL_LIBS})
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_editor_audio_sink PRIVATE _POSIX_C_SOURCE=200112L)
    endif()
    add_test(NAME test_editor_audio_sink COMMAND test_editor_audio_sink)
    set_tests_properties(test_editor_audio_sink PROPERTIES LABELS "headless;editor;audio"
        TIMEOUT 30)

    # test_audio_capture: the input ring, miniaudio's null capture device in
    # real time, and a producer thread against the reader.
    add_executable(test_audio_capture tests/test_audio_capture.c src/audio/audio_capture.c
        src/audio/audio.c src/audio/audio_extended.c src/audio/audio_dsp.c src/audio/audio_hrtf.c)
    target_include_directories(test_audio_capture PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_capture PRIVATE Threads::Threads m ${CMAKE_DL_LIBS})
    if(ENGINE_PLATFORM STREQUAL "linux" OR ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_audio_capture PRIVATE _POSIX_C_SOURCE=200112L)
    endif()
    add_test(NAME test_audio_capture COMMAND test_audio_capture)
    set_tests_properties(test_audio_capture PROPERTIES TIMEOUT 30)

    add_executable(test_audio_agc tests/test_audio_agc.c src/audio/audio_agc.c)
    target_include_directories(test_audio_agc PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_agc PRIVATE m)
    add_test(NAME test_audio_agc COMMAND test_audio_agc)

    add_executable(test_audio_noise_gate tests/test_audio_noise_gate.c src/audio/audio_noise_gate.c)
    target_include_directories(test_audio_noise_gate PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_noise_gate PRIVATE m)
    add_test(NAME test_audio_noise_gate COMMAND test_audio_noise_gate)

    add_executable(test_audio_echo_canceller tests/test_audio_echo_canceller.c
        src/audio/audio_echo_canceller.c)
    target_include_directories(test_audio_echo_canceller PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_echo_canceller PRIVATE m)
    add_test(NAME test_audio_echo_canceller COMMAND test_audio_echo_canceller)

    add_executable(test_audio_delay_estimator tests/test_audio_delay_estimator.c
        src/audio/audio_delay_estimator.c src/audio/audio_echo_canceller.c)
    target_include_directories(test_audio_delay_estimator PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_delay_estimator PRIVATE m)
    add_test(NAME test_audio_delay_estimator COMMAND test_audio_delay_estimator)

    add_executable(test_audio_fft tests/test_audio_fft.c src/audio/audio_fft.c)
    target_include_directories(test_audio_fft PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_fft PRIVATE m)
    add_test(NAME test_audio_fft COMMAND test_audio_fft)

    add_executable(test_audio_noise_suppressor tests/test_audio_noise_suppressor.c
        src/audio/audio_noise_suppressor.c src/audio/audio_fft.c)
    target_include_directories(test_audio_noise_suppressor PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_noise_suppressor PRIVATE m)
    add_test(NAME test_audio_noise_suppressor COMMAND test_audio_noise_suppressor)

    add_executable(test_audio_residual_echo_suppressor tests/test_audio_residual_echo_suppressor.c
        src/audio/audio_residual_echo_suppressor.c src/audio/audio_echo_canceller.c)
    target_include_directories(test_audio_residual_echo_suppressor PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_residual_echo_suppressor PRIVATE m)
    add_test(NAME test_audio_residual_echo_suppressor COMMAND test_audio_residual_echo_suppressor)

    add_executable(test_audio_delay_tracker tests/test_audio_delay_tracker.c
        src/audio/audio_delay_tracker.c src/audio/audio_delay_estimator.c
        src/audio/audio_gcc_phat.c src/audio/audio_fft.c)
    target_include_directories(test_audio_delay_tracker PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_delay_tracker PRIVATE m)
    add_test(NAME test_audio_delay_tracker COMMAND test_audio_delay_tracker)

    add_executable(test_audio_gcc_phat tests/test_audio_gcc_phat.c
        src/audio/audio_gcc_phat.c src/audio/audio_fft.c)
    target_include_directories(test_audio_gcc_phat PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_gcc_phat PRIVATE m)
    add_test(NAME test_audio_gcc_phat COMMAND test_audio_gcc_phat)

    add_executable(test_audio_drift_estimator tests/test_audio_drift_estimator.c
        src/audio/audio_drift_estimator.c)
    target_include_directories(test_audio_drift_estimator PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_drift_estimator PRIVATE m)
    add_test(NAME test_audio_drift_estimator COMMAND test_audio_drift_estimator)

    add_executable(test_audio_drift_resampler tests/test_audio_drift_resampler.c
        src/audio/audio_drift_resampler.c src/audio/audio_drift_estimator.c)
    target_include_directories(test_audio_drift_resampler PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_drift_resampler PRIVATE m)
    add_test(NAME test_audio_drift_resampler COMMAND test_audio_drift_resampler)

    add_executable(test_audio_drift_compensator tests/test_audio_drift_compensator.c
        src/audio/audio_drift_compensator.c src/audio/audio_drift_resampler.c
        src/audio/audio_drift_estimator.c src/audio/audio_delay_estimator.c
        src/audio/audio_echo_canceller.c)
    target_include_directories(test_audio_drift_compensator PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_drift_compensator PRIVATE m)
    add_test(NAME test_audio_drift_compensator COMMAND test_audio_drift_compensator)

    add_executable(test_audio_edit tests/test_audio_edit.c src/audio/audio_edit.c)
    target_include_directories(test_audio_edit PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_edit PRIVATE m)
    add_test(NAME test_audio_edit COMMAND test_audio_edit)

    add_executable(test_audio_voice_processor tests/test_audio_voice_processor.c
        src/audio/audio_voice_processor.c src/audio/audio_residual_echo_suppressor.c
        src/audio/audio_echo_canceller.c src/audio/audio_noise_suppressor.c
        src/audio/audio_fft.c src/audio/audio_noise_gate.c src/audio/audio_agc.c)
    target_include_directories(test_audio_voice_processor PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_voice_processor PRIVATE m)
    add_test(NAME test_audio_voice_processor COMMAND test_audio_voice_processor)

    add_executable(test_audio_voice_aligner tests/test_audio_voice_aligner.c
        src/audio/audio_voice_aligner.c src/audio/audio_delay_tracker.c
        src/audio/audio_delay_estimator.c src/audio/audio_gcc_phat.c src/audio/audio_fft.c)
    target_include_directories(test_audio_voice_aligner PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_audio_voice_aligner PRIVATE m)
    target_compile_definitions(test_audio_voice_aligner PRIVATE
        AUDIO_VOICE_ALIGNER_DELAY_HOOK=aligner_test_delay_hook)
    add_test(NAME test_audio_voice_aligner COMMAND test_audio_voice_aligner)

    add_executable(test_audio_wav tests/test_audio_wav.c src/audio/audio_wav.c)
    target_include_directories(test_audio_wav PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_audio_wav COMMAND test_audio_wav)
    add_executable(fuzz_audio_wav EXCLUDE_FROM_ALL tests/fuzz_audio_wav.c src/audio/audio_wav.c)
    target_include_directories(fuzz_audio_wav PRIVATE ${TEST_INCLUDE_DIRS})

    add_test(NAME test_audio_realtime_contract
        COMMAND ${CMAKE_COMMAND}
            -DAUDIO_EXTENDED=${CMAKE_CURRENT_SOURCE_DIR}/src/audio/audio_extended.c
            -DAUDIO_DSP=${CMAKE_CURRENT_SOURCE_DIR}/src/audio/audio_dsp.c
            -DAUDIO_LEGACY=${CMAKE_CURRENT_SOURCE_DIR}/src/audio/audio.c
            -DAUDIO_HRTF=${CMAKE_CURRENT_SOURCE_DIR}/src/audio/audio_hrtf.c
            -DAUDIO_CAPTURE=${CMAKE_CURRENT_SOURCE_DIR}/src/audio/audio_capture.c
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_audio_realtime_contract.cmake)
    set_tests_properties(test_audio test_audio_extended test_audio_dsp test_audio_hrtf
        test_audio_capture test_audio_agc test_audio_noise_gate
        test_audio_echo_canceller test_audio_delay_estimator test_audio_fft
        test_audio_noise_suppressor test_audio_residual_echo_suppressor
        test_audio_delay_tracker test_audio_gcc_phat test_audio_drift_estimator
        test_audio_drift_resampler test_audio_drift_compensator test_audio_edit
        test_audio_voice_processor
        test_audio_voice_aligner test_audio_wav test_audio_realtime_contract
        PROPERTIES LABELS "headless;audio")

    # test_vulkan: full backend integration + golden-image regression (VK + GL).
    # Runs from the source dir so it can find shaders/ and committed golden images.
    # Only registered where it exercises the compiled backend: on metal/d3d12
    # builds it would request the OpenGL backend, which those backends reject
    # by design, and the guaranteed failure would turn the graphics-label rc
    # into an UNAVAILABLE evidence receipt. Those backends have their own
    # graphics contracts (test_rhi_metal_*, test_d3d12_*).
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "vulkan" OR
       ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "opengl")
        add_test(NAME test_vulkan COMMAND test_vulkan
                 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
         set_tests_properties(test_vulkan PROPERTIES TIMEOUT 180 LABELS graphics
                              ENVIRONMENT "BREAK_VK_VALIDATION=1")
    endif()

    # rhi_swapchain_bench: swapchain frame benchmark producing a benchmark
    # receipt JSON (docs/rhi_benchmark_receipt_schema.md). SKIP_RETURN_CODE 77
    # marks runners without a display/GPU as skipped instead of failed.
    add_executable(rhi_swapchain_bench tools/rhi_swapchain_bench.c)
    target_include_directories(rhi_swapchain_bench PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(rhi_swapchain_bench PRIVATE engine m)
    engine_link_rhi_backend(rhi_swapchain_bench)
    # D3D12 lane: the backend macro is PRIVATE to engine_rhi_d3d12, so the
    # bench tool needs its own copy to pick the d3d12 create branch.
    if(ENGINE_RHI_BACKEND_EFFECTIVE STREQUAL "d3d12")
        target_compile_definitions(rhi_swapchain_bench PRIVATE ENGINE_RHI_BACKEND_D3D12=1)
    endif()
    add_test(NAME rhi_swapchain_bench
        COMMAND rhi_swapchain_bench ${CMAKE_CURRENT_BINARY_DIR}/rhi_receipt_local.json)
    set_tests_properties(rhi_swapchain_bench PROPERTIES
        LABELS "graphics;benchmark" SKIP_RETURN_CODE 77 TIMEOUT 120)

    # Runtime fallback on a real window: vulkan default, forced opengl
    # fallback, and the BREAK_RHI_BACKEND=opengl override, each rendering and
    # reading back through the backend the chain picked.
    if(ENGINE_RHI_MULTI_BACKEND_ACTIVE)
        add_executable(test_rhi_runtime_fallback tests/test_rhi_runtime_fallback.c)
        target_include_directories(test_rhi_runtime_fallback PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_rhi_runtime_fallback PRIVATE engine m)
        engine_link_rhi_backend(test_rhi_runtime_fallback)
        add_test(NAME test_rhi_runtime_fallback_default
            COMMAND test_rhi_runtime_fallback vulkan default)
        add_test(NAME test_rhi_runtime_fallback_forced
            COMMAND test_rhi_runtime_fallback opengl forced)
        add_test(NAME test_rhi_runtime_fallback_env_opengl
            COMMAND test_rhi_runtime_fallback opengl env)
        set_tests_properties(test_rhi_runtime_fallback_forced PROPERTIES
            ENVIRONMENT "BREAK_RHI_FAIL_VULKAN=1")
        set_tests_properties(test_rhi_runtime_fallback_env_opengl PROPERTIES
            ENVIRONMENT "BREAK_RHI_BACKEND=opengl")
        set_tests_properties(test_rhi_runtime_fallback_default
            test_rhi_runtime_fallback_forced test_rhi_runtime_fallback_env_opengl
            PROPERTIES LABELS "graphics;platform_runtime" SKIP_RETURN_CODE 77
            TIMEOUT 60 RUN_SERIAL TRUE)
    endif()

    # test_physics: needs physics.c + bvh.c + math.c + log.c
    add_executable(test_physics tests/test_physics.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics PRIVATE m)
    add_test(NAME test_physics COMMAND test_physics)

    add_executable(test_physics_replay tests/test_physics_replay.c src/physics/physics_replay.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_replay PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_replay PRIVATE m)
    add_test(NAME test_physics_replay COMMAND test_physics_replay)
    set_tests_properties(test_physics_replay PROPERTIES LABELS "headless;physics")

    add_executable(test_physics_replay_context tests/test_physics_replay_context.c
        src/physics/physics_replay_context.c src/physics/physics.c
        src/physics/bvh.c src/physics/character.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_replay_context PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_replay_context PRIVATE m)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_definitions(test_physics_replay_context PRIVATE REPLAY_CONTEXT_WRAP_ALLOC=1)
        target_link_options(test_physics_replay_context PRIVATE
            -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc)
    endif()
    add_test(NAME test_physics_replay_context COMMAND test_physics_replay_context)
    set_tests_properties(test_physics_replay_context PROPERTIES LABELS "headless;physics")

    add_executable(test_core_app_character_prediction
        tests/test_core_app_character_prediction.c
        apps/core_app/core_app_character_prediction.c
        src/physics/character.c src/physics/physics_replay_context.c
        src/physics/physics.c src/physics/bvh.c src/kernel/break_kernel_move.c
        src/network/break_prediction.c src/math/math.c src/core/log.c)
    target_include_directories(test_core_app_character_prediction PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(test_core_app_character_prediction PRIVATE m)
    add_test(NAME test_core_app_character_prediction COMMAND test_core_app_character_prediction)
    set_tests_properties(test_core_app_character_prediction PROPERTIES
        LABELS "headless;core_app;physics;prediction")

    add_executable(test_core_app_prediction_context
        tests/test_core_app_prediction_context.c
        src/physics/physics_replay_context.c src/physics/physics.c
        src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_core_app_prediction_context PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(test_core_app_prediction_context PRIVATE core_app_prediction_context m)
    add_test(NAME test_core_app_prediction_context COMMAND test_core_app_prediction_context)
    set_tests_properties(test_core_app_prediction_context PROPERTIES
        LABELS "headless;core_app;network;prediction")
    add_executable(test_physics_parallel tests/test_physics_parallel.c src/physics/physics_task.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/task/task.c src/platform/platform_cpu.c src/core/log.c)
    target_include_directories(test_physics_parallel PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_physics_parallel PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_physics_parallel PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_physics_parallel PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_physics_parallel PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_physics_parallel PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_physics_parallel PRIVATE kernel32)
    else()
        target_link_libraries(test_physics_parallel PRIVATE m)
    endif()
    add_test(NAME test_physics_parallel COMMAND test_physics_parallel)
    set_tests_properties(test_physics_parallel PROPERTIES LABELS "headless;physics")
    add_test(NAME test_physics_determinism_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_physics_determinism_contract.cmake)
    set_tests_properties(test_physics_determinism_contract PROPERTIES
        LABELS "headless;physics;platform_contract")
    add_test(NAME test_main_physics_dispatch_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main_physics_dispatch_contract.cmake)
    set_tests_properties(test_main_physics_dispatch_contract PROPERTIES
        LABELS "headless;physics;platform_contract")

    add_executable(test_physics_sync tests/test_physics_sync.c src/physics/physics_sync.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_sync PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_sync PRIVATE m)
    add_test(NAME test_physics_sync COMMAND test_physics_sync)
    set_tests_properties(test_physics_sync PROPERTIES LABELS "headless;physics")

    add_executable(test_physics_hinge tests/test_physics_hinge.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_hinge PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_hinge PRIVATE m)
    add_test(NAME test_physics_hinge COMMAND test_physics_hinge)
    set_tests_properties(test_physics_hinge PROPERTIES LABELS "headless;physics")

    add_executable(test_physics_cone_twist tests/test_physics_cone_twist.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_cone_twist PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_cone_twist PRIVATE m)
    add_test(NAME test_physics_cone_twist COMMAND test_physics_cone_twist)
    set_tests_properties(test_physics_cone_twist PROPERTIES LABELS "headless;physics")

    add_executable(test_physics_identity tests/test_physics_identity.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_physics_identity PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_physics_identity PRIVATE m)
    add_test(NAME test_physics_identity COMMAND test_physics_identity)
    set_tests_properties(test_physics_identity PROPERTIES LABELS "headless;physics")

    add_executable(test_ragdoll tests/test_ragdoll.c
        src/physics/ragdoll.c src/physics/physics.c src/physics/bvh.c
        src/animation/animation.c src/animation/skeleton.c src/math/math.c src/core/log.c)
    target_include_directories(test_ragdoll PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_ragdoll PRIVATE PHYSICS_TEST_HOOKS=1)
    target_link_libraries(test_ragdoll PRIVATE m)
    add_test(NAME test_ragdoll COMMAND test_ragdoll)
    set_tests_properties(test_ragdoll PROPERTIES LABELS "headless;physics")

    add_executable(test_vehicle tests/test_vehicle.c
        src/physics/vehicle.c src/physics/character.c src/physics/physics.c src/physics/bvh.c
        src/math/math.c src/core/log.c)
    target_include_directories(test_vehicle PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_vehicle PRIVATE m)
    add_test(NAME test_vehicle COMMAND test_vehicle)
    set_tests_properties(test_vehicle PROPERTIES LABELS "headless;physics")

    # test_script: standalone script engine plus shared mtime PAL.
    add_executable(test_script tests/test_script.c src/script/script.c src/core/log.c
        src/core/string.c src/platform/platform_fs.c)
    target_include_directories(test_script PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_script PRIVATE m)
    add_test(NAME test_script COMMAND test_script)

    # test_script_lua: real Lua 5.4 + ECS/physics bindings
    add_executable(test_script_lua tests/test_script_lua.c
        src/script/script_lua.c src/ecs/ecs.c src/physics/physics.c
        src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_script_lua PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_script_lua PRIVATE lua m)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_script_lua PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_script_lua PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_script_lua PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    add_test(NAME test_script_lua COMMAND test_script_lua)

    # test_character: needs character.c + physics.c + bvh.c + math.c + log.c
    add_executable(test_character tests/test_character.c
        src/physics/character.c src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    target_include_directories(test_character PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_character PRIVATE m)
    add_test(NAME test_character COMMAND test_character)

    # test_animation: needs animation.c + skeleton.c + log.c + math.c
    add_executable(test_animation tests/test_animation.c
        src/animation/animation.c src/animation/skeleton.c src/math/math.c src/core/log.c)
    target_include_directories(test_animation PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_animation PRIVATE ANIMATION_TESTING=1)
    target_link_libraries(test_animation PRIVATE m)
    add_test(NAME test_animation COMMAND test_animation)

    add_executable(test_font_layout tests/test_font_layout.c src/ui/font_layout.c)
    target_include_directories(test_font_layout PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_font_layout COMMAND test_font_layout)
    set_tests_properties(test_font_layout PROPERTIES LABELS "headless;ui")

    add_executable(test_font_desc_xml tests/test_font_desc_xml.c src/ui/font_desc_xml.c
        src/ui/font_layout.c src/system/break_xml.c)
    target_include_directories(test_font_desc_xml PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_font_desc_xml COMMAND test_font_desc_xml)
    set_tests_properties(test_font_desc_xml PROPERTIES LABELS "headless;ui")

    add_executable(test_font_draw tests/test_font_draw.c src/ui/font_draw.c src/ui/font_layout.c)
    target_include_directories(test_font_draw PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_font_draw PRIVATE m)
    add_test(NAME test_font_draw COMMAND test_font_draw)
    set_tests_properties(test_font_draw PROPERTIES LABELS "headless;ui")

    add_executable(test_font_cache tests/test_font_cache.c src/ui/font_cache.c src/ui/font_draw.c
        src/ui/font_layout.c)
    target_include_directories(test_font_cache PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_font_cache PRIVATE m)
    add_test(NAME test_font_cache COMMAND test_font_cache)
    set_tests_properties(test_font_cache PROPERTIES LABELS "headless;ui")

    add_executable(test_font_cache_myui tests/test_font_cache_myui.c src/ui/font_cache_myui.c
        src/ui/font_cache.c src/ui/font_draw.c src/ui/font_layout.c)
    target_include_directories(test_font_cache_myui PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_font_cache_myui PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_font_cache_myui COMMAND test_font_cache_myui)
    set_tests_properties(test_font_cache_myui PROPERTIES LABELS "headless;ui")

    add_executable(test_font_raster tests/test_font_raster.c src/ui/font_raster.c
        src/ui/font_cache_myui.c src/ui/font_cache.c src/ui/font_draw.c src/ui/font_layout.c)
    target_include_directories(test_font_raster PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(test_font_raster PRIVATE myui_core m Threads::Threads)
    add_test(NAME test_font_raster COMMAND test_font_raster)
    set_tests_properties(test_font_raster PROPERTIES LABELS "headless;ui")

    add_executable(test_movie_spline tests/test_movie_spline.c src/movie/movie_spline.c)
    target_include_directories(test_movie_spline PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_spline PRIVATE m)
    add_test(NAME test_movie_spline COMMAND test_movie_spline)
    set_tests_properties(test_movie_spline PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_track tests/test_movie_track.c src/movie/movie_track.c)
    target_include_directories(test_movie_track PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_track PRIVATE m)
    add_test(NAME test_movie_track COMMAND test_movie_track)
    set_tests_properties(test_movie_track PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_playback tests/test_movie_playback.c src/movie/movie_playback.c)
    target_include_directories(test_movie_playback PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_playback PRIVATE m)
    add_test(NAME test_movie_playback COMMAND test_movie_playback)
    set_tests_properties(test_movie_playback PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_entity_node tests/test_movie_entity_node.c
        src/movie/movie_entity_node.c src/movie/movie_spline.c src/movie/movie_track.c
        src/movie/movie_noise.c)
    target_include_directories(test_movie_entity_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_entity_node PRIVATE m)
    add_test(NAME test_movie_entity_node COMMAND test_movie_entity_node)
    set_tests_properties(test_movie_entity_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_sequence tests/test_movie_sequence.c src/movie/movie_sequence.c
        src/movie/movie_playback.c src/movie/movie_entity_node.c src/movie/movie_camera_node.c
        src/movie/movie_noise.c src/movie/movie_scene_node.c src/movie/movie_spline.c
        src/movie/movie_cvar_node.c src/movie/movie_event_node.c src/movie/movie_track.c
        src/movie/movie_script_var_node.c src/movie/movie_material_node.c)
    target_include_directories(test_movie_sequence PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_sequence PRIVATE m)
    add_test(NAME test_movie_sequence COMMAND test_movie_sequence)
    set_tests_properties(test_movie_sequence PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_angle_axis tests/test_movie_angle_axis.c
        src/movie/movie_spline.c)
    target_include_directories(test_movie_angle_axis PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_angle_axis PRIVATE m)
    add_test(NAME test_movie_angle_axis COMMAND test_movie_angle_axis)
    set_tests_properties(test_movie_angle_axis PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_scene_node tests/test_movie_scene_node.c
        src/movie/movie_scene_node.c src/movie/movie_spline.c src/movie/movie_track.c)
    target_include_directories(test_movie_scene_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_scene_node PRIVATE m)
    add_test(NAME test_movie_scene_node COMMAND test_movie_scene_node)
    set_tests_properties(test_movie_scene_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_camera_node tests/test_movie_camera_node.c
        src/movie/movie_camera_node.c src/movie/movie_noise.c src/movie/movie_scene_node.c
        src/movie/movie_entity_node.c
        src/movie/movie_spline.c src/movie/movie_track.c)
    target_include_directories(test_movie_camera_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_camera_node PRIVATE m)
    add_test(NAME test_movie_camera_node COMMAND test_movie_camera_node)
    set_tests_properties(test_movie_camera_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_event_node tests/test_movie_event_node.c src/movie/movie_sequence.c
        src/movie/movie_playback.c src/movie/movie_entity_node.c src/movie/movie_camera_node.c
        src/movie/movie_noise.c src/movie/movie_scene_node.c src/movie/movie_spline.c
        src/movie/movie_cvar_node.c src/movie/movie_event_node.c src/movie/movie_track.c
        src/movie/movie_script_var_node.c src/movie/movie_material_node.c)
    target_include_directories(test_movie_event_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_event_node PRIVATE m)
    add_test(NAME test_movie_event_node COMMAND test_movie_event_node)
    set_tests_properties(test_movie_event_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_script_var_node tests/test_movie_script_var_node.c
        src/movie/movie_script_var_node.c src/movie/movie_spline.c)
    target_include_directories(test_movie_script_var_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_script_var_node PRIVATE m)
    add_test(NAME test_movie_script_var_node COMMAND test_movie_script_var_node)
    set_tests_properties(test_movie_script_var_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_material_node tests/test_movie_material_node.c
        src/movie/movie_material_node.c src/movie/movie_spline.c)
    target_include_directories(test_movie_material_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_material_node PRIVATE m)
    add_test(NAME test_movie_material_node COMMAND test_movie_material_node)
    set_tests_properties(test_movie_material_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_cvar_node tests/test_movie_cvar_node.c
        src/movie/movie_cvar_node.c src/movie/movie_spline.c)
    target_include_directories(test_movie_cvar_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_cvar_node PRIVATE m)
    add_test(NAME test_movie_cvar_node COMMAND test_movie_cvar_node)
    set_tests_properties(test_movie_cvar_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_camera_flow_node tests/test_movie_camera_flow_node.c
        src/movie/movie_camera_flow_node.c src/movie/movie_camera_math.c)
    target_include_directories(test_movie_camera_flow_node PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_camera_flow_node PRIVATE m)
    add_test(NAME test_movie_camera_flow_node COMMAND test_movie_camera_flow_node)
    set_tests_properties(test_movie_camera_flow_node PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_camera_math tests/test_movie_camera_math.c
        src/movie/movie_camera_math.c)
    target_include_directories(test_movie_camera_math PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_camera_math PRIVATE m)
    add_test(NAME test_movie_camera_math COMMAND test_movie_camera_math)
    set_tests_properties(test_movie_camera_math PROPERTIES LABELS "headless;movie")

    add_executable(test_movie_view tests/test_movie_view.c src/movie/movie_view.c
        src/movie/movie_environment_shake.c src/movie/movie_view_shake_node.c
        src/movie/movie_noise.c)
    target_include_directories(test_movie_view PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_view PRIVATE m)
    add_test(NAME test_movie_view COMMAND test_movie_view)
    set_tests_properties(test_movie_view PROPERTIES LABELS "headless;movie")

    add_executable(test_core_app_movie tests/test_core_app_movie.c)
    target_include_directories(test_core_app_movie PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_core_app_movie PRIVATE core_app_movie m)
    add_test(NAME test_core_app_movie COMMAND test_core_app_movie)
    set_tests_properties(test_core_app_movie PROPERTIES LABELS "headless;core_app;movie")

    add_executable(test_movie_xml tests/test_movie_xml.c src/movie/movie_xml.c
        src/movie/movie_sequence.c src/movie/movie_playback.c src/movie/movie_entity_node.c
        src/movie/movie_camera_node.c src/movie/movie_noise.c src/movie/movie_scene_node.c
        src/movie/movie_cvar_node.c src/movie/movie_event_node.c src/movie/movie_spline.c
        src/movie/movie_track.c src/movie/movie_script_var_node.c src/movie/movie_material_node.c)
    target_include_directories(test_movie_xml PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_movie_xml PRIVATE break_system m)
    add_test(NAME test_movie_xml COMMAND test_movie_xml)
    set_tests_properties(test_movie_xml PROPERTIES LABELS "headless;movie")

    add_executable(test_anim_pose_authority tests/test_anim_pose_authority.c
        src/animation/animation.c src/math/math.c src/core/log.c)
    target_include_directories(test_anim_pose_authority PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_anim_pose_authority PRIVATE m)
    add_test(NAME test_anim_pose_authority COMMAND test_anim_pose_authority)
    set_tests_properties(test_anim_pose_authority PROPERTIES LABELS "headless;animation")

    add_executable(test_anim_morph tests/test_anim_morph.c src/animation/morph.c
        src/renderer/lod_skin.c src/renderer/lod_cache.c src/renderer/lod_gen.c
        src/math/math.c)
    target_include_directories(test_anim_morph PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_anim_morph PRIVATE meshopt_c m)
    add_test(NAME test_anim_morph COMMAND test_anim_morph)
    set_tests_properties(test_anim_morph PROPERTIES LABELS "headless;animation")

    add_executable(test_anim_facial tests/test_anim_facial.c
        src/animation/facial.c src/animation/morph.c)
    target_include_directories(test_anim_facial PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_anim_facial PRIVATE m)
    add_test(NAME test_anim_facial COMMAND test_anim_facial)
    set_tests_properties(test_anim_facial PROPERTIES LABELS "headless;animation")

    add_executable(test_anim_compression tests/test_anim_compression.c
        src/animation/anim_compression.c src/animation/skeleton.c src/math/math.c)
    target_include_directories(test_anim_compression PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_anim_compression PRIVATE m)
    add_test(NAME test_anim_compression COMMAND test_anim_compression)
    set_tests_properties(test_anim_compression PROPERTIES LABELS "headless;animation")

    add_executable(test_anim_locomotion tests/test_anim_locomotion.c
        src/animation/anim_locomotion.c src/animation/animation.c src/math/math.c src/core/log.c)
    target_include_directories(test_anim_locomotion PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_anim_locomotion PRIVATE m)
    add_test(NAME test_anim_locomotion COMMAND test_anim_locomotion)
    set_tests_properties(test_anim_locomotion PROPERTIES LABELS "headless;animation")

    add_executable(test_skeleton_socket tests/test_skeleton_socket.c
        src/animation/skeleton_socket.c)
    target_include_directories(test_skeleton_socket PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_skeleton_socket PRIVATE m)
    add_test(NAME test_skeleton_socket COMMAND test_skeleton_socket)
    set_tests_properties(test_skeleton_socket PROPERTIES LABELS "headless;animation")

    add_executable(test_anim_aim tests/test_anim_aim.c
        src/animation/animation.c src/math/math.c src/core/log.c)
    target_include_directories(test_anim_aim PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_anim_aim PRIVATE m)
    add_test(NAME test_anim_aim COMMAND test_anim_aim)
    set_tests_properties(test_anim_aim PROPERTIES LABELS "headless;animation")

    # test_scene_serial: needs scene_serial.c + ecs.c + log.c + math.c
    add_executable(test_scene_serial tests/test_scene_serial.c
        src/scene/scene_serial.c src/ecs/ecs.c src/math/math.c src/core/log.c)
    target_include_directories(test_scene_serial PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_scene_serial PRIVATE m)
    add_test(NAME test_scene_serial COMMAND test_scene_serial)

    # R393: companion scene_state.bin save/load (extracted from main.c).
    add_executable(test_scene_state tests/test_scene_state.c
        src/scene/scene_state.c src/physics/physics.c src/physics/bvh.c
        src/math/math.c src/core/log.c)
    target_include_directories(test_scene_state PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_scene_state PRIVATE m)
    add_test(NAME test_scene_state COMMAND test_scene_state)

    # R393: hotreload shader read_file bounds (RHI stubs in test).
    add_executable(test_hotreload tests/test_hotreload.c
        src/asset/hotreload.c src/core/shader_io.c src/platform/filewatch.c
        src/platform/filewatch_backend.c src/core/log.c
        external/stb_image_impl.c)
    target_include_directories(test_hotreload PRIVATE ${TEST_INCLUDE_DIRS})
    # R433: filewatch.c compiles the Win32 backend only under
    # ENGINE_PLATFORM_WINDOWS; without it the #else pulls in <sys/inotify.h>.
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_hotreload PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_hotreload PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_hotreload PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_hotreload PRIVATE kernel32)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_hotreload PRIVATE ENGINE_PLATFORM_MACOS=1)
        # filewatch.c FSEvents backend needs CoreServices/CoreFoundation.
        set_source_files_properties(src/platform/filewatch.c PROPERTIES
            COMPILE_OPTIONS "-Wno-error;-Wno-pedantic")
        target_link_libraries(test_hotreload PRIVATE
            "-framework CoreServices" "-framework CoreFoundation")
    endif()
    target_link_libraries(test_hotreload PRIVATE m)
    add_test(NAME test_hotreload COMMAND test_hotreload)

    add_executable(test_shader_io tests/test_shader_io.c src/core/shader_io.c src/core/log.c)
    target_include_directories(test_shader_io PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_shader_io PRIVATE m)
    add_test(NAME test_shader_io COMMAND test_shader_io)
    set_tests_properties(test_shader_io PROPERTIES
        LABELS "headless;platform_contract")

    add_executable(test_render_features tests/test_render_features.c
        src/renderer/render_features.c)
    target_include_directories(test_render_features PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_render_features PRIVATE m)
    add_test(NAME test_render_features COMMAND test_render_features)
    set_tests_properties(test_render_features PROPERTIES
        LABELS "headless;platform_contract")

    if(WIN32)
        add_executable(test_sl_dlss tests/test_sl_dlss.c src/renderer/sl_dlss.c)
        target_include_directories(test_sl_dlss PRIVATE ${TEST_INCLUDE_DIRS})
        add_test(NAME test_sl_dlss COMMAND test_sl_dlss)
    endif()

    add_executable(test_rt_trace tests/test_rt_trace.c src/renderer/rt_trace.c
        ${RHI_CORE_SOURCES} src/core/log.c)
    target_include_directories(test_rt_trace PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_rt_trace PRIVATE ENGINE_RHI_TEST=1)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_rt_trace PRIVATE ENGINE_PLATFORM_LINUX=1)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_rt_trace PRIVATE ENGINE_PLATFORM_QNX=1)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_rt_trace PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    elseif(ENGINE_PLATFORM STREQUAL "macos")
        target_compile_definitions(test_rt_trace PRIVATE ENGINE_PLATFORM_MACOS=1)
    endif()
    target_link_libraries(test_rt_trace PRIVATE engine_rhi_headless m)
    add_test(NAME test_rt_trace COMMAND test_rt_trace)
    set_tests_properties(test_rt_trace PROPERTIES
        LABELS "headless;platform_contract")

    # R387: mutation fuzzer for the BSCN/JSON loaders. Not registered as a test
    # (it is long-running and randomized); build it and run by hand under
    # ASan/UBSan, e.g. `./fuzz_scene_serial 25000 <seed>`.
    add_executable(fuzz_scene_serial EXCLUDE_FROM_ALL tests/fuzz_scene_serial.c
        src/scene/scene_serial.c src/ecs/ecs.c src/math/math.c src/core/log.c)
    target_include_directories(fuzz_scene_serial PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_scene_serial PRIVATE m)

    # test_vfs: needs vfs.c + log.c
    add_executable(test_vfs tests/test_vfs.c src/asset/vfs.c src/core/crc32.c src/core/log.c)
    target_include_directories(test_vfs PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_vfs PRIVATE m)
    add_test(NAME test_vfs COMMAND test_vfs)

    add_executable(test_vfs_access_list tests/test_vfs_access_list.c src/asset/vfs.c
        src/asset/vfs_access_list.c
        src/core/crc32.c src/core/log.c src/platform/platform_fs.c)
    target_include_directories(test_vfs_access_list PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_vfs_access_list PRIVATE m Threads::Threads)
    add_test(NAME test_vfs_access_list COMMAND test_vfs_access_list)
    set_tests_properties(test_vfs_access_list PROPERTIES LABELS "headless;asset")

    # R390: glTF loader input validation. Every attribute loop runs before the
    # first rhi_buffer_create, so the malformed-model cases reproduce headlessly
    # with the test's link-only RHI stubs.
    add_executable(test_asset_gltf tests/test_asset_gltf.c
        src/asset/asset.c src/asset/vfs.c src/core/crc32.c src/animation/skeleton.c
        src/core/log.c src/math/math.c
        # R615: asset_scene_restore composes scene_serial.c's manifest
        # rebuild, which needs the ECS world for its loaders.
        src/scene/scene_serial.c src/ecs/ecs.c)
    target_include_directories(test_asset_gltf PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_asset_gltf PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    target_link_libraries(test_asset_gltf PRIVATE stb_image m)
    add_test(NAME test_asset_gltf COMMAND test_asset_gltf)

    # R391: mutation fuzzer for the glTF loader. Same usage as the other fuzz_*
    # targets: EXCLUDE_FROM_ALL, run by hand under ASan/UBSan. Takes an optional
    # GLB seed path (default engine/assets/test.glb, relative to the repo root).
    add_executable(fuzz_asset_gltf EXCLUDE_FROM_ALL tests/fuzz_asset_gltf.c
        src/asset/asset.c src/asset/vfs.c src/core/crc32.c src/animation/skeleton.c
        src/core/log.c src/math/math.c
        # R623: asset.c's R615 restore path references scene_serial.c's
        # manifest rebuild, which needs the ECS world (test_asset_gltf's
        # link line already carries both).
        src/scene/scene_serial.c src/ecs/ecs.c)
    target_include_directories(fuzz_asset_gltf PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_asset_gltf PRIVATE m)

    # R392: mutation fuzzer for decode_pipeline (stbi + mip chain). Same usage
    # as the other fuzz_* targets: EXCLUDE_FROM_ALL, run by hand under ASan/UBSan.
    add_executable(fuzz_decode_image EXCLUDE_FROM_ALL tests/fuzz_decode_image.c
        src/asset/decode_pipeline.c src/core/log.c external/stb_image_impl.c)
    target_include_directories(fuzz_decode_image PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(fuzz_decode_image PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(fuzz_decode_image PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(fuzz_decode_image PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(fuzz_decode_image PRIVATE m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(fuzz_decode_image PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(fuzz_decode_image PRIVATE kernel32)
    endif()

    # R388: mutation fuzzer for the PAK mount path. Same usage as
    # fuzz_scene_serial: build explicitly and run by hand under ASan/UBSan.
    add_executable(fuzz_vfs_pak EXCLUDE_FROM_ALL tests/fuzz_vfs_pak.c
        src/asset/vfs.c src/core/crc32.c src/core/log.c)
    target_include_directories(fuzz_vfs_pak PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_vfs_pak PRIVATE m)

    # Compose + MVI: length-prefixed tree and intent fuzzers. EXCLUDE_FROM_ALL
    # like the other fuzz_* targets; the fuzz lane builds them explicitly.
    add_executable(fuzz_mycompose_tree EXCLUDE_FROM_ALL tests/fuzz_mycompose_tree.c)
    target_include_directories(fuzz_mycompose_tree PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(fuzz_mycompose_tree PRIVATE mycompose m)

    add_executable(fuzz_mycompose_intent EXCLUDE_FROM_ALL tests/fuzz_mycompose_intent.c)
    target_include_directories(fuzz_mycompose_intent PRIVATE ${TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/src/myui)
    target_link_libraries(fuzz_mycompose_intent PRIVATE mycompose m Threads::Threads)

    add_executable(test_core_app_checkpoint_mutator
        tests/test_core_app_checkpoint_mutator.c tests/fuzz_core_app_checkpoint_mutator.c)
    target_include_directories(test_core_app_checkpoint_mutator PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_core_app_checkpoint_mutator COMMAND test_core_app_checkpoint_mutator)
    set_tests_properties(test_core_app_checkpoint_mutator PROPERTIES
        LABELS "headless;fuzz" TIMEOUT 60)

    # Core app integration fuzzers: the checkpoint manifest reader, the
    # scenario text parser and the snapshot wire decoder/admission path. EXCLUDE_FROM_ALL like the other fuzz_* targets;
    # the fuzz lane builds them explicitly.
    add_executable(fuzz_core_app_checkpoint EXCLUDE_FROM_ALL
        tests/fuzz_core_app_checkpoint.c tests/fuzz_core_app_checkpoint_mutator.c)
    target_include_directories(fuzz_core_app_checkpoint PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_core_app_checkpoint PRIVATE core_app_runtime m)

    add_executable(fuzz_core_app_scenario EXCLUDE_FROM_ALL
        tests/fuzz_core_app_scenario.c)
    target_include_directories(fuzz_core_app_scenario PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_core_app_scenario PRIVATE core_app_runtime m)

    add_executable(fuzz_core_app_network EXCLUDE_FROM_ALL
        tests/fuzz_core_app_network.c)
    target_include_directories(fuzz_core_app_network PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_core_app_network PRIVATE core_app_network m)

    add_executable(fuzz_core_app_identity_shared EXCLUDE_FROM_ALL
        tests/fuzz_core_app_identity_shared.c apps/core_app/core_app_identity_shared.c
        src/platform/keyring_lock.c src/platform/platform_fs.c)
    set_property(TARGET fuzz_core_app_identity_shared PROPERTY C_STANDARD 11)
    target_include_directories(fuzz_core_app_identity_shared PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(fuzz_core_app_identity_shared PRIVATE
        CORE_APP_IDENTITY_SHARED_TESTING=1)

    add_executable(fuzz_world_delta_wire EXCLUDE_FROM_ALL
        tests/fuzz_world_delta_wire.c)
    target_include_directories(fuzz_world_delta_wire PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_world_delta_wire PRIVATE break_ecs_replication m)

    # Mutation fuzzer for break_runtime_metrics_decode, the strict BRKM1 parser
    # a remote collector runs on untrusted text. Accepted documents must
    # re-encode to exactly their own bytes.
    add_executable(fuzz_runtime_metrics_decode EXCLUDE_FROM_ALL
        tests/fuzz_runtime_metrics_decode.c)
    target_include_directories(fuzz_runtime_metrics_decode PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_runtime_metrics_decode PRIVATE runtime_core)

    # Mutation fuzzer for break_runtime_metrics_retry_load, which parses a retry
    # backlog image read back from disk. Rejected inputs must leave the queue
    # untouched; accepted ones must save back to the same bytes.
    add_executable(fuzz_runtime_metrics_retry_load EXCLUDE_FROM_ALL
        tests/fuzz_runtime_metrics_retry_load.c)
    target_include_directories(fuzz_runtime_metrics_retry_load PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_runtime_metrics_retry_load PRIVATE runtime_core)

    # Mutation fuzzer for break_runtime_metrics_decompress, the untrusted
    # compressed-document decoder. Rejected streams must report no output;
    # accepted ones must match their header length and round-trip.
    add_executable(fuzz_runtime_metrics_decompress EXCLUDE_FROM_ALL
        tests/fuzz_runtime_metrics_decompress.c)
    target_include_directories(fuzz_runtime_metrics_decompress PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_runtime_metrics_decompress PRIVATE runtime_core)

    # Mutation fuzzer for the break_prediction wire decoders (client input
    # batches and server snapshots, both untrusted on receipt).
    add_executable(fuzz_prediction_wire EXCLUDE_FROM_ALL tests/fuzz_prediction_wire.c
        src/network/break_prediction.c src/network/break_prediction_wire.c)
    target_include_directories(fuzz_prediction_wire PRIVATE ${TEST_INCLUDE_DIRS})

    add_executable(fuzz_break_combat_wire EXCLUDE_FROM_ALL tests/fuzz_break_combat_wire.c)
    target_include_directories(fuzz_break_combat_wire PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_break_combat_wire PRIVATE break_combat)

    add_executable(fuzz_projectile_replica EXCLUDE_FROM_ALL tests/fuzz_projectile_replica.c)
    target_include_directories(fuzz_projectile_replica PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_projectile_replica PRIVATE break_projectile_replica)

    add_executable(fuzz_physics_replay_context EXCLUDE_FROM_ALL
        tests/fuzz_physics_replay_context.c
        src/physics/physics_replay_context.c src/physics/physics.c
        src/physics/bvh.c src/math/math.c src/core/log.c)
    set_property(TARGET fuzz_physics_replay_context PROPERTY C_STANDARD 11)
    target_include_directories(fuzz_physics_replay_context PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(fuzz_physics_replay_context PRIVATE m)

    add_executable(fuzz_core_app_character_prediction EXCLUDE_FROM_ALL
        tests/fuzz_core_app_character_prediction.c
        src/physics/character.c src/physics/physics_replay_context.c
        src/physics/physics.c src/physics/bvh.c src/math/math.c src/core/log.c)
    set_property(TARGET fuzz_core_app_character_prediction PROPERTY C_STANDARD 11)
    target_include_directories(fuzz_core_app_character_prediction PRIVATE
        ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app)
    target_link_libraries(fuzz_core_app_character_prediction PRIVATE
        core_app_character_prediction m)

    if(BREAK_ENABLE_SNOWFLAKE AND BREAK_ENABLE_CRYPTO)
        add_executable(fuzz_break_identity_directory_wire EXCLUDE_FROM_ALL
            tests/fuzz_break_identity_directory_wire.c)
        target_include_directories(fuzz_break_identity_directory_wire PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_link_libraries(fuzz_break_identity_directory_wire PRIVATE break_net)
        add_executable(fuzz_break_identity_directory_cache EXCLUDE_FROM_ALL
            tests/fuzz_break_identity_directory_cache.c)
        set_property(TARGET fuzz_break_identity_directory_cache PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_break_identity_directory_cache PRIVATE
            ${TEST_INCLUDE_DIRS})
        target_link_libraries(fuzz_break_identity_directory_cache PRIVATE break_net)
    endif()

    # Mutation fuzzer for break_crash_symbols_open, the untrusted ELF/Mach-O
    # (thin or universal) symbol-file parser the server-side crash symbol store
    # runs on files it is handed. Seeds from a real binary and checks open and
    # lookups never read/write out of bounds on hostile bytes.
    if(TARGET break_crash_symbolize)
        add_executable(fuzz_crash_symbols EXCLUDE_FROM_ALL tests/fuzz_crash_symbols.c
            src/platform/platform_fs.c src/core/break_version.c)
        set_property(TARGET fuzz_crash_symbols PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_crash_symbols PRIVATE ${TEST_INCLUDE_DIRS})
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(fuzz_crash_symbols PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(fuzz_crash_symbols PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        endif()
        target_link_libraries(fuzz_crash_symbols PRIVATE break_crash_symbolize)
    endif()

    # Mutation fuzzer for break_crash_record_parse, the two-pass parser the
    # crash collector runs on untrusted "break-crash-v1" record text. It fills
    # fixed-size buffers in pass 2 trusting pass 1's bounds, so this guards
    # against a pass1/pass2 disagreement and against a non-canonical accept.
    if(TARGET break_crash)
        add_executable(fuzz_crash_record EXCLUDE_FROM_ALL tests/fuzz_crash_record.c
            src/platform/platform_fs.c src/core/break_version.c)
        set_property(TARGET fuzz_crash_record PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_crash_record PRIVATE ${TEST_INCLUDE_DIRS})
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(fuzz_crash_record PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(fuzz_crash_record PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        endif()
        target_link_libraries(fuzz_crash_record PRIVATE break_crash)
    endif()

    # Mutation fuzzer for break_update_manifest_parse, the parser the update
    # client runs on the untrusted canonical manifest text before any signature
    # check. No serializer exists to round-trip against, so it asserts the parse
    # is memory-safe and that every accessor of an accepted manifest stays in
    # bounds. platform_fs.c satisfies the content store's atomic-writer symbols
    # in the same library.
    if(TARGET break_update)
        add_executable(fuzz_update_manifest EXCLUDE_FROM_ALL tests/fuzz_update_manifest.c
            src/platform/platform_fs.c)
        set_property(TARGET fuzz_update_manifest PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_update_manifest PRIVATE ${TEST_INCLUDE_DIRS})
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(fuzz_update_manifest PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(fuzz_update_manifest PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        endif()
        target_link_libraries(fuzz_update_manifest PRIVATE break_update)
    endif()

    # Mutation fuzzer for break_xml_parse, which reads untrusted resource
    # text; it checks memory safety, rejected-parse atomicity and
    # serialize/parse round trips.
    if(TARGET break_system)
        add_executable(fuzz_break_xml EXCLUDE_FROM_ALL tests/fuzz_break_xml.c)
        set_property(TARGET fuzz_break_xml PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_break_xml PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(fuzz_break_xml PRIVATE break_system)
    endif()

    # Mutation fuzzer for break_http's static response-head parser
    # (parse_head), which reads untrusted server bytes on every update,
    # crash-upload and metrics response. It includes break_http.c directly to
    # reach the static function, so it links OpenSSL itself rather than the
    # break_http library (which would duplicate every symbol).
    if(TARGET break_http)
        add_executable(fuzz_http_head EXCLUDE_FROM_ALL tests/fuzz_http_head.c)
        set_property(TARGET fuzz_http_head PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_http_head PRIVATE ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/src)
        target_link_libraries(fuzz_http_head PRIVATE OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
        if(WIN32)
            target_link_libraries(fuzz_http_head PRIVATE ws2_32)
        endif()
    endif()

    # Mutation fuzzer for break_crash_cluster_parse, the parser for the
    # persisted "break-crash-stats v1" statistics file. It fills fixed-size
    # buffers then demands the input be exactly canonical; the fuzzer builds its
    # seed through the real cluster API and holds parse to that round-trip.
    if(TARGET break_crash_cluster)
        add_executable(fuzz_crash_cluster EXCLUDE_FROM_ALL tests/fuzz_crash_cluster.c
            src/platform/platform_fs.c src/core/break_version.c)
        set_property(TARGET fuzz_crash_cluster PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_crash_cluster PRIVATE ${TEST_INCLUDE_DIRS})
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(fuzz_crash_cluster PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(fuzz_crash_cluster PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        endif()
        target_link_libraries(fuzz_crash_cluster PRIVATE break_crash_cluster)
    endif()

    # Mutation fuzzer for the editor remote session wire path (ids 4..21):
    # mutated envelopes -> the real break_net codec -> the real session
    # manager -> the real editor_remote.c handlers on a live headless shell
    # and document, no sockets. Needs the remote host, so it exists only with
    # Snowflake. Same source/link set as test_editor_shell (the shell TUs are
    # compiled inline; exactly one definition per binary).
    if(BREAK_ENABLE_SNOWFLAKE)
        add_executable(fuzz_editor_remote EXCLUDE_FROM_ALL tests/fuzz_editor_remote.c
            apps/editor/editor_panels.c apps/editor/editor_viewport3d.c apps/editor/editor_shader_source.c apps/editor/editor_shader_reload.c apps/editor/editor_image_preview.c apps/editor/editor_scene_textures.c apps/editor/editor_theme.c apps/editor/editor_settings.c
            apps/editor/editor_panel_assets.c apps/editor/editor_panel_lua.c apps/editor/editor_panel_console.c
            apps/editor/editor_fonts.c
            apps/editor/editor_panel_flow.c apps/editor/editor_panel_profiler.c apps/editor/editor_panel_audio.c apps/editor/editor_audio_preview.c
            apps/editor/editor_remote.c apps/editor/editor_panel_network.c
            apps/editor/editor_panel_render.c apps/editor/editor_hot_reload.c
            src/platform/platform_fs.c src/core/profiler.c src/platform/time.c src/platform/platform_memory.c
            src/asset/vfs.c src/platform/filewatch.c src/platform/filewatch_backend.c
            src/platform/platform_fs.c src/core/profiler.c src/platform/time.c
            src/asset/vfs.c src/core/crc32.c src/platform/filewatch.c src/platform/filewatch_backend.c
            src/myui/myr/my_vgcanvas_break_rhi.c src/core/shader_io.c
            src/myui/mypal/dummy/my_pal_dummy.c tests/rhi_stubs.c)
        set_property(TARGET fuzz_editor_remote PROPERTY C_STANDARD 11)
        target_include_directories(fuzz_editor_remote PRIVATE
            ${TEST_INCLUDE_DIRS}
            ${CMAKE_CURRENT_SOURCE_DIR}/apps/editor)
        target_compile_definitions(fuzz_editor_remote PRIVATE
            BREAK_EDITOR_SHELL_TESTING=1)
        if(ENGINE_PLATFORM STREQUAL "linux")
            target_compile_definitions(fuzz_editor_remote PRIVATE
                ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
            target_link_libraries(fuzz_editor_remote PRIVATE pthread)
        elseif(ENGINE_PLATFORM STREQUAL "windows")
            target_compile_definitions(fuzz_editor_remote PRIVATE ENGINE_PLATFORM_WINDOWS=1)
            target_link_libraries(fuzz_editor_remote PRIVATE kernel32)
        endif()
        target_link_libraries(fuzz_editor_remote PRIVATE break_net
            runtime_core_test break_editor_test myui_core break_console m)
    endif()

    if(ENGINE_BUILD_FUZZ_SMOKE)
        # Explicit fuzz lane only: these targets are EXCLUDE_FROM_ALL and are
        # built before CTest runs them, so ordinary CTest has no Not Run tests.
        add_test(NAME fuzz_scene_serial_smoke
            COMMAND ${CMAKE_COMMAND}
            "-DFUZZER=$<TARGET_FILE:fuzz_scene_serial>"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/fuzz_scene_serial_tmp"
            "-DARGS=500;7"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_fuzz_tmp_smoke.cmake")
        add_test(NAME fuzz_net_packet_smoke   COMMAND fuzz_net_packet 2000 11)
        add_test(NAME fuzz_decode_image_smoke COMMAND fuzz_decode_image 2000 13)
        add_test(NAME fuzz_vfs_pak_smoke
            COMMAND ${CMAKE_COMMAND}
            "-DFUZZER=$<TARGET_FILE:fuzz_vfs_pak>"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/fuzz_vfs_pak_tmp"
            "-DARGS=2000;17"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_fuzz_tmp_smoke.cmake")
        add_test(NAME fuzz_asset_gltf_smoke
            COMMAND ${CMAKE_COMMAND}
            "-DFUZZER=$<TARGET_FILE:fuzz_asset_gltf>"
            "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/fuzz_asset_gltf_tmp"
            "-DARGS=800;23;${CMAKE_SOURCE_DIR}/assets/test.glb"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/run_fuzz_tmp_smoke.cmake")
        add_test(NAME fuzz_mycompose_tree_smoke COMMAND fuzz_mycompose_tree 2000 19)
        add_test(NAME fuzz_mycompose_intent_smoke COMMAND fuzz_mycompose_intent 2000 29)
        add_test(NAME fuzz_core_app_checkpoint_smoke COMMAND fuzz_core_app_checkpoint 200 31)
        add_test(NAME fuzz_core_app_scenario_smoke COMMAND fuzz_core_app_scenario 500 37)
        add_test(NAME fuzz_core_app_network_smoke COMMAND fuzz_core_app_network 2000 41)
        add_test(NAME fuzz_core_app_identity_shared_smoke
                 COMMAND fuzz_core_app_identity_shared 2000 97)
        set_tests_properties(fuzz_core_app_identity_shared_smoke PROPERTIES LABELS "fuzz")
        add_test(NAME fuzz_world_delta_wire_smoke COMMAND fuzz_world_delta_wire 2000 47)
        add_test(NAME fuzz_runtime_metrics_decode_smoke COMMAND fuzz_runtime_metrics_decode 2000 53)
        add_test(NAME fuzz_runtime_metrics_retry_load_smoke
                 COMMAND fuzz_runtime_metrics_retry_load 2000 79)
        set_tests_properties(fuzz_runtime_metrics_retry_load_smoke PROPERTIES LABELS "fuzz")
        add_test(NAME fuzz_runtime_metrics_decompress_smoke
                 COMMAND fuzz_runtime_metrics_decompress 2000 83)
        set_tests_properties(fuzz_runtime_metrics_decompress_smoke PROPERTIES LABELS "fuzz")
        add_test(NAME fuzz_prediction_wire_smoke COMMAND fuzz_prediction_wire 2000 89)
        set_tests_properties(fuzz_prediction_wire_smoke PROPERTIES LABELS "fuzz")
        add_test(NAME fuzz_break_combat_wire_smoke
                 COMMAND fuzz_break_combat_wire --seed 97 --iterations 2000)
        set_tests_properties(fuzz_break_combat_wire_smoke PROPERTIES LABELS "fuzz;network;combat")
        add_test(NAME fuzz_projectile_replica_smoke
                 COMMAND fuzz_projectile_replica --seed 97 --iterations 2000)
        set_tests_properties(fuzz_projectile_replica_smoke PROPERTIES
            LABELS "fuzz;network;combat")
        add_test(NAME fuzz_physics_replay_context_smoke
                 COMMAND fuzz_physics_replay_context --seed 97 --iterations 2000)
        set_tests_properties(fuzz_physics_replay_context_smoke PROPERTIES LABELS "fuzz;physics")
        add_test(NAME fuzz_core_app_character_prediction_smoke
                 COMMAND fuzz_core_app_character_prediction --seed 97 --iterations 2000)
        set_tests_properties(fuzz_core_app_character_prediction_smoke PROPERTIES
            LABELS "fuzz;core_app;prediction")
        if(TARGET fuzz_break_identity_directory_wire)
            add_test(NAME fuzz_break_identity_directory_wire_smoke
                COMMAND fuzz_break_identity_directory_wire --seed 97 --iterations 2000)
            set_tests_properties(fuzz_break_identity_directory_wire_smoke PROPERTIES
                LABELS "fuzz")
            add_test(NAME fuzz_break_identity_directory_cache_smoke
                COMMAND fuzz_break_identity_directory_cache --seed 97 --iterations 2000)
            set_tests_properties(fuzz_break_identity_directory_cache_smoke PROPERTIES
                LABELS "fuzz;network;snowflake;identity_directory")
        endif()
        add_test(NAME fuzz_break_online_voice_smoke COMMAND fuzz_break_online_voice 2000 43)
        if(TARGET fuzz_crash_symbols)
            add_test(NAME fuzz_crash_symbols_smoke COMMAND fuzz_crash_symbols 2000 59)
            set_tests_properties(fuzz_crash_symbols_smoke PROPERTIES LABELS "fuzz")
        endif()
        if(TARGET fuzz_crash_record)
            add_test(NAME fuzz_crash_record_smoke COMMAND fuzz_crash_record 2000 61)
            set_tests_properties(fuzz_crash_record_smoke PROPERTIES LABELS "fuzz")
        endif()
        if(TARGET fuzz_crash_cluster)
            add_test(NAME fuzz_crash_cluster_smoke COMMAND fuzz_crash_cluster 2000 67)
            set_tests_properties(fuzz_crash_cluster_smoke PROPERTIES LABELS "fuzz")
        endif()
        if(TARGET fuzz_break_xml)
            add_test(NAME fuzz_break_xml_smoke COMMAND fuzz_break_xml 4000 79)
            set_tests_properties(fuzz_break_xml_smoke PROPERTIES LABELS "fuzz;system")
        endif()
        if(TARGET fuzz_update_manifest)
            add_test(NAME fuzz_update_manifest_smoke COMMAND fuzz_update_manifest 2000 71)
            set_tests_properties(fuzz_update_manifest_smoke PROPERTIES LABELS "fuzz")
        endif()
        if(TARGET fuzz_http_head)
            add_test(NAME fuzz_http_head_smoke COMMAND fuzz_http_head 2000 73)
            set_tests_properties(fuzz_http_head_smoke PROPERTIES LABELS "fuzz")
        endif()
        # Checked-in wire samples, one per file; the name prefix is the expected
        # decode outcome. Regenerate with `fuzz_core_app_network --emit-corpus <dir>`.
        file(GLOB CORE_APP_NETWORK_CORPUS CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_corpus/*.bin")
        list(SORT CORE_APP_NETWORK_CORPUS)
        add_test(NAME fuzz_core_app_network_corpus
                 COMMAND fuzz_core_app_network --replay ${CORE_APP_NETWORK_CORPUS})
        set_tests_properties(fuzz_core_app_network_corpus PROPERTIES LABELS "fuzz")
        # Scenario text samples; `accept-`/`reject-` prefix is the expected parse result.
        # Regenerate with `fuzz_core_app_scenario --emit-corpus <dir>`.
        file(GLOB CORE_APP_SCENARIO_CORPUS CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_scenario_corpus/*.scenario")
        list(SORT CORE_APP_SCENARIO_CORPUS)
        add_test(NAME fuzz_core_app_scenario_corpus
                 COMMAND fuzz_core_app_scenario --replay ${CORE_APP_SCENARIO_CORPUS})
        set_tests_properties(fuzz_core_app_scenario_corpus PROPERTIES LABELS "fuzz")
        # Checkpoint manifest samples; the `ok-`/`nofind-`/`invalid-`/`overload-` prefix
        # is the expected probe and find result. Regenerate with
        # `fuzz_core_app_checkpoint --emit-corpus <dir>`.
        file(GLOB CORE_APP_CHECKPOINT_CORPUS CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_checkpoint_corpus/*.core")
        list(SORT CORE_APP_CHECKPOINT_CORPUS)
        add_test(NAME fuzz_core_app_checkpoint_corpus
                 COMMAND fuzz_core_app_checkpoint --replay ${CORE_APP_CHECKPOINT_CORPUS})
        set_tests_properties(fuzz_core_app_checkpoint_corpus PROPERTIES LABELS "fuzz")
        add_test(NAME fuzz_core_app_checkpoint_structured
                 COMMAND ${CMAKE_COMMAND}
                     -DCHECKPOINT_FUZZER=$<TARGET_FILE:fuzz_core_app_checkpoint>
                     -DCHECKPOINT_ITERATIONS=4000
                     -DCHECKPOINT_SEED=41
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/run_core_app_checkpoint_structured.cmake)
        set_tests_properties(fuzz_core_app_checkpoint_structured PROPERTIES
            LABELS "fuzz" TIMEOUT 60)
        add_test(NAME fuzz_core_app_checkpoint_cli
            COMMAND ${CMAKE_COMMAND}
                -DCHECKPOINT_FUZZER=$<TARGET_FILE:fuzz_core_app_checkpoint>
                -DCHECKPOINT_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_checkpoint_cli
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_checkpoint_cli.cmake)
        set_tests_properties(fuzz_core_app_checkpoint_cli PROPERTIES LABELS "fuzz" TIMEOUT 60)
        add_test(NAME fuzz_core_app_checkpoint_structured_wrapper_selftest
            COMMAND ${CMAKE_COMMAND}
                -DCHECKPOINT_WRAPPER=${CMAKE_CURRENT_SOURCE_DIR}/tests/run_core_app_checkpoint_structured.cmake
                -DCHECKPOINT_FUZZER=$<TARGET_FILE:fuzz_core_app_checkpoint>
                -DCHECKPOINT_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_checkpoint_structured_wrapper_selftest
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_checkpoint_structured_wrapper.cmake)
        set_tests_properties(fuzz_core_app_checkpoint_structured_wrapper_selftest PROPERTIES
            LABELS "fuzz" TIMEOUT 60)
        set_tests_properties(fuzz_scene_serial_smoke fuzz_net_packet_smoke
            fuzz_decode_image_smoke fuzz_vfs_pak_smoke fuzz_asset_gltf_smoke
            fuzz_mycompose_tree_smoke fuzz_mycompose_intent_smoke
            fuzz_core_app_checkpoint_smoke fuzz_core_app_scenario_smoke
            fuzz_core_app_network_smoke fuzz_world_delta_wire_smoke
            fuzz_runtime_metrics_decode_smoke
            fuzz_break_online_voice_smoke
            PROPERTIES LABELS "fuzz")
        if(ENGINE_BUILD_LIBFUZZER)
            if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang" OR MSVC)
                message(FATAL_ERROR "ENGINE_BUILD_LIBFUZZER requires Clang (got ${CMAKE_C_COMPILER_ID})")
            endif()
            # Same checks as fuzz_core_app_network, driven by libFuzzer's
            # coverage feedback. New inputs go to a build-tree directory; the
            # checked-in corpus is only read, as the seed set.
            # The module under test is compiled into the target (not linked from
            # its archive) so it carries the coverage instrumentation too.
            add_executable(libfuzz_core_app_network EXCLUDE_FROM_ALL
                tests/fuzz_core_app_network.c apps/core_app/core_app_network.c)
            target_compile_definitions(libfuzz_core_app_network PRIVATE CORE_APP_LIBFUZZER=1)
            target_compile_options(libfuzz_core_app_network PRIVATE
                -fsanitize=fuzzer -Wno-unused-function)
            target_link_options(libfuzz_core_app_network PRIVATE -fsanitize=fuzzer)
            target_include_directories(libfuzz_core_app_network PRIVATE ${TEST_INCLUDE_DIRS})
            target_link_libraries(libfuzz_core_app_network PRIVATE m)
            set(_libfuzz_network_dir ${CMAKE_CURRENT_BINARY_DIR}/libfuzz_core_app_network_corpus)
            file(MAKE_DIRECTORY ${_libfuzz_network_dir})
            add_test(NAME libfuzz_core_app_network_run
                COMMAND libfuzz_core_app_network -runs=200000 -seed=1 -max_len=2048
                    ${_libfuzz_network_dir}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_corpus)
            set_tests_properties(libfuzz_core_app_network_run PROPERTIES
                LABELS "fuzz;libfuzzer" TIMEOUT 300)

            add_executable(libfuzz_world_delta_wire EXCLUDE_FROM_ALL
                tests/fuzz_world_delta_wire.c src/ecs/ecs.c src/ecs/replication_schema.c
                src/ecs/world_snapshot.c src/ecs/world_delta.c src/ecs/world_delta_wire.c
                src/ecs/net_entity_map.c src/core/log.c)
            target_compile_definitions(libfuzz_world_delta_wire PRIVATE
                WORLD_DELTA_WIRE_LIBFUZZER=1)
            target_compile_options(libfuzz_world_delta_wire PRIVATE
                -fsanitize=fuzzer -Wno-unused-function)
            target_link_options(libfuzz_world_delta_wire PRIVATE -fsanitize=fuzzer)
            target_include_directories(libfuzz_world_delta_wire PRIVATE ${TEST_INCLUDE_DIRS})
            target_link_libraries(libfuzz_world_delta_wire PRIVATE m)
            set(_libfuzz_world_delta_wire_dir
                ${CMAKE_CURRENT_BINARY_DIR}/libfuzz_world_delta_wire_corpus)
            file(MAKE_DIRECTORY ${_libfuzz_world_delta_wire_dir})
            add_test(NAME libfuzz_world_delta_wire_run
                COMMAND libfuzz_world_delta_wire -runs=200000 -seed=1 -max_len=4096
                    ${_libfuzz_world_delta_wire_dir})
            set_tests_properties(libfuzz_world_delta_wire_run PROPERTIES
                LABELS "fuzz;libfuzzer" TIMEOUT 300)

            # Scenario parser: same accept/reject checks as fuzz_core_app_scenario.
            # max_len is above CORE_APP_SCENARIO_MAX_BYTES so the size cap is reached.
            add_executable(libfuzz_core_app_scenario EXCLUDE_FROM_ALL
                tests/fuzz_core_app_scenario.c apps/core_app/scenario.c)
            target_compile_definitions(libfuzz_core_app_scenario PRIVATE CORE_APP_LIBFUZZER=1)
            target_compile_options(libfuzz_core_app_scenario PRIVATE
                -fsanitize=fuzzer -Wno-unused-function -Wno-unused-variable
                -Wno-unused-const-variable)
            target_link_options(libfuzz_core_app_scenario PRIVATE -fsanitize=fuzzer)
            target_include_directories(libfuzz_core_app_scenario PRIVATE ${TEST_INCLUDE_DIRS})
            target_link_libraries(libfuzz_core_app_scenario PRIVATE m)
            set(_libfuzz_scenario_dir ${CMAKE_CURRENT_BINARY_DIR}/libfuzz_core_app_scenario_corpus)
            file(MAKE_DIRECTORY ${_libfuzz_scenario_dir})
            add_test(NAME libfuzz_core_app_scenario_run
                COMMAND libfuzz_core_app_scenario -runs=200000 -seed=1 -max_len=70000
                    ${_libfuzz_scenario_dir}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_scenario_corpus)
            set_tests_properties(libfuzz_core_app_scenario_run PROPERTIES
                LABELS "fuzz;libfuzzer" TIMEOUT 300)
            add_executable(libfuzz_core_app_checkpoint EXCLUDE_FROM_ALL
                tests/fuzz_core_app_checkpoint.c tests/fuzz_core_app_checkpoint_mutator.c
                apps/core_app/core_app_checkpoint.c
                src/platform/platform_fs.c src/core/log.c)
            target_compile_definitions(libfuzz_core_app_checkpoint PRIVATE CORE_APP_LIBFUZZER=1)
            target_compile_options(libfuzz_core_app_checkpoint PRIVATE
                -fsanitize=fuzzer -Wno-unused-function -Wno-unused-variable
                -Wno-unused-const-variable)
            target_link_options(libfuzz_core_app_checkpoint PRIVATE -fsanitize=fuzzer)
            target_include_directories(libfuzz_core_app_checkpoint PRIVATE ${TEST_INCLUDE_DIRS})
            target_link_libraries(libfuzz_core_app_checkpoint PRIVATE m)
            set(_libfuzz_checkpoint_dir ${CMAKE_CURRENT_BINARY_DIR}/libfuzz_core_app_checkpoint_corpus)
            file(MAKE_DIRECTORY ${_libfuzz_checkpoint_dir})
            add_test(NAME libfuzz_core_app_checkpoint_run
                COMMAND libfuzz_core_app_checkpoint -runs=50000 -seed=1 -max_len=2048
                    ${_libfuzz_checkpoint_dir}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_checkpoint_corpus)
            set_tests_properties(libfuzz_core_app_checkpoint_run PROPERTIES
                LABELS "fuzz;libfuzzer" TIMEOUT 300
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
            if(WIN32)
                # compiler-rt's Windows libFuzzer archive uses the static release CRT.
                set_property(TARGET libfuzz_core_app_network libfuzz_world_delta_wire
                    libfuzz_core_app_scenario libfuzz_core_app_checkpoint
                    PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
            endif()
        endif()
        if(BREAK_ENABLE_SNOWFLAKE)
            add_test(NAME fuzz_editor_remote_smoke COMMAND fuzz_editor_remote 600 29)
            set_tests_properties(fuzz_editor_remote_smoke PROPERTIES LABELS "fuzz")
        endif()
    endif()

    # test_camera_frustum: needs camera.c + cull.c + frustum_cull.c + math.c
    add_executable(test_camera_frustum tests/test_camera_frustum.c
        src/renderer/camera.c src/renderer/cull.c src/renderer/frustum_cull.c src/math/math.c)
    target_include_directories(test_camera_frustum PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_camera_frustum PRIVATE m)
    add_test(NAME test_camera_frustum COMMAND test_camera_frustum)

    # test_cmd_buffer: needs cmd_buffer.c + log.c + RHI stubs (recording only, no submit)
    add_executable(test_cmd_buffer tests/test_cmd_buffer.c
        src/renderer/cmd_buffer.c src/core/log.c tests/rhi_stubs.c)
    target_include_directories(test_cmd_buffer PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_cmd_buffer PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_cmd_buffer PRIVATE kernel32)
    endif()
    target_link_libraries(test_cmd_buffer PRIVATE m)
    add_test(NAME test_cmd_buffer COMMAND test_cmd_buffer)

    # test_profiler: needs profiler.c + time.c
    add_executable(test_profiler tests/test_profiler.c
        src/core/profiler.c src/platform/time.c)
    target_include_directories(test_profiler PRIVATE ${TEST_INCLUDE_DIRS})
    # R433: was unconditional ENGINE_PLATFORM_LINUX/_POSIX_C_SOURCE — broke
    # Windows/macOS builds; mirror the per-platform pattern used by test_task.
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_profiler PRIVATE ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
    elseif(ENGINE_PLATFORM STREQUAL "qnx")
        target_compile_definitions(test_profiler PRIVATE ENGINE_PLATFORM_QNX=1 _POSIX_C_SOURCE=199309L)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_profiler PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    target_link_libraries(test_profiler PRIVATE m)
    add_test(NAME test_profiler COMMAND test_profiler)

    add_executable(test_clock_offset tests/test_clock_offset.c src/core/clock_offset.c)
    target_include_directories(test_clock_offset PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_clock_offset COMMAND test_clock_offset)
    set_tests_properties(test_clock_offset PROPERTIES LABELS "headless")

    add_executable(test_frame_timer tests/test_frame_timer.c src/core/frame_timer.c)
    target_include_directories(test_frame_timer PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_frame_timer PRIVATE m)
    add_test(NAME test_frame_timer COMMAND test_frame_timer)
    set_tests_properties(test_frame_timer PROPERTIES LABELS "headless;core")
    add_executable(test_crc32 tests/test_crc32.c src/core/crc32.c)
    target_include_directories(test_crc32 PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_crc32 COMMAND test_crc32)
    set_tests_properties(test_crc32 PROPERTIES LABELS "headless")
    add_executable(test_authority_merge tests/test_authority_merge.c)
    target_include_directories(test_authority_merge PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_authority_merge PRIVATE break_ecs_replication)
    add_test(NAME test_authority_merge COMMAND test_authority_merge)
    set_tests_properties(test_authority_merge PROPERTIES
        TIMEOUT 30 LABELS "headless;ecs;replication")

    add_executable(test_input_bindings tests/test_input_bindings.c src/input/input_bindings.c)
    target_include_directories(test_input_bindings PRIVATE ${TEST_INCLUDE_DIRS})
    # break_kernel checks that every file the parser accepts also binds.
    target_link_libraries(test_input_bindings PRIVATE break_kernel)
    if(ENGINE_PLATFORM STREQUAL "linux")
        target_compile_definitions(test_input_bindings PRIVATE
            ENGINE_PLATFORM_LINUX=1 _POSIX_C_SOURCE=199309L)
        target_link_libraries(test_input_bindings PRIVATE pthread m)
    elseif(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_input_bindings PRIVATE ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_input_bindings PRIVATE kernel32)
    endif()
    add_test(NAME test_input_bindings COMMAND test_input_bindings)
    set_tests_properties(test_input_bindings PROPERTIES LABELS "headless;input")

    add_executable(test_localization tests/test_localization.c src/core/localization.c)
    target_include_directories(test_localization PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_localization PRIVATE
        BREAK_TEST_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    add_test(NAME test_localization COMMAND test_localization)
    set_tests_properties(test_localization PROPERTIES LABELS "headless;core")

    add_executable(test_trace_core_app tests/test_trace_core_app.c src/core/trace_core_app.c)
    target_include_directories(test_trace_core_app PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_trace_core_app COMMAND test_trace_core_app)
    set_tests_properties(test_trace_core_app PROPERTIES LABELS "headless")

    add_executable(test_trace_merge tests/test_trace_merge.c src/core/trace_merge.c
        src/core/trace_core_app.c)
    target_include_directories(test_trace_merge PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_trace_merge COMMAND test_trace_merge)
    set_tests_properties(test_trace_merge PROPERTIES LABELS "headless")

    add_test(NAME test_trace_merge_tool
        COMMAND ${CMAKE_COMMAND}
            -DTRACE_MERGE=$<TARGET_FILE:trace_merge>
            "-DTRACE_MERGE_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/trace-merge-tool
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_trace_merge_tool.cmake)
    set_tests_properties(test_trace_merge_tool PROPERTIES LABELS "headless")

    # test_lighting: needs lighting.c + math.c + log.c + RHI stubs
    add_executable(test_lighting tests/test_lighting.c
        src/renderer/lighting.c src/core/shader_io.c src/math/math.c src/core/log.c tests/rhi_stubs.c)
    target_include_directories(test_lighting PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_lighting PRIVATE m)
    add_test(NAME test_lighting COMMAND test_lighting)

    # R647: point-shadow cube face VPs against the cube addressing rule.
    add_executable(test_point_shadow_faces tests/test_point_shadow_faces.c
        src/renderer/point_shadow.c src/core/shader_io.c src/math/math.c src/core/log.c tests/rhi_stubs.c)
    target_include_directories(test_point_shadow_faces PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_point_shadow_faces PRIVATE m)
    add_test(NAME test_point_shadow_faces COMMAND test_point_shadow_faces)

    # test_occlusion_visibility: needs occlusion_cull.c + log.c + RHI stubs
    add_executable(test_occlusion_visibility tests/test_occlusion_visibility.c
        src/renderer/occlusion_cull.c src/core/shader_io.c src/core/log.c tests/rhi_stubs.c)
    target_include_directories(test_occlusion_visibility PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_occlusion_visibility PRIVATE m)
    add_test(NAME test_occlusion_visibility COMMAND test_occlusion_visibility)

    # R434: test_ibl — logic-level IBL bake-chain tests; ibl.c only, the fake
    # backend (RHI stubs + log capture) lives inside the test file itself.
    add_executable(test_ibl tests/test_ibl.c src/renderer/ibl.c)
    target_include_directories(test_ibl PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_ibl PRIVATE m)
    add_test(NAME test_ibl COMMAND test_ibl)

    # Per-object motion history contract: dense slot lookup, first-frame
    # invalidation, and generation-safe ID reuse.
    add_executable(test_motion_history tests/test_motion_history.c
        src/renderer/motion_history.c src/math/math.c)
    target_include_directories(test_motion_history PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_motion_history PRIVATE m)
    add_test(NAME test_motion_history COMMAND test_motion_history)

    # Hardware spec level detection and quality preset table: pure CPU,
    # compiles only spec_preset.c (RHIDeviceType comes from the rhi.h header).
    add_executable(test_spec_preset tests/test_spec_preset.c src/renderer/spec_preset.c)
    target_include_directories(test_spec_preset PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_spec_preset PRIVATE m)
    add_test(NAME test_spec_preset COMMAND test_spec_preset)
    set_tests_properties(test_spec_preset PROPERTIES LABELS "headless;renderer")

    # CPU thread count + system memory probes shared by task.c and the spec preset.
    add_executable(test_platform_cpu tests/test_platform_cpu.c src/platform/platform_cpu.c)
    target_include_directories(test_platform_cpu PRIVATE ${TEST_INCLUDE_DIRS})
    if(ENGINE_PLATFORM STREQUAL "windows")
        target_compile_definitions(test_platform_cpu PRIVATE ENGINE_PLATFORM_WINDOWS=1)
    endif()
    target_link_libraries(test_platform_cpu PRIVATE m)
    add_test(NAME test_platform_cpu COMMAND test_platform_cpu)
    set_tests_properties(test_platform_cpu PROPERTIES LABELS "headless;platform")

    add_test(NAME test_main_spec_preset_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main_spec_preset_contract.cmake)
    set_tests_properties(test_main_spec_preset_contract PROPERTIES
        LABELS "headless;renderer;platform_contract")
    add_test(NAME test_main_localization_contract
        COMMAND ${CMAKE_COMMAND}
            -DENGINE_SOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_main_localization_contract.cmake)
    set_tests_properties(test_main_localization_contract PROPERTIES
        LABELS "headless;renderer;platform_contract")

    # test_terrain: CPU-side terrain height sampling/modify/erode
    add_executable(test_terrain tests/test_terrain.c
        src/renderer/terrain.c src/core/shader_io.c src/math/math.c src/core/log.c tests/rhi_stubs.c)
    target_include_directories(test_terrain PRIVATE ${TEST_INCLUDE_DIRS})
    # R433: was unconditionally ENGINE_VULKAN=1 regardless of the configured
    # backend; the test is CPU-side (RHI stubs), so follow the option instead.
    if(ENGINE_VULKAN)
        target_compile_definitions(test_terrain PRIVATE ENGINE_VULKAN=1)
    endif()
    target_link_libraries(test_terrain PRIVATE m)
    add_test(NAME test_terrain COMMAND test_terrain)

    # test_indirect_draw: R482 grouped-upload validation (prefix sum > max_draws
    # must be rejected) — CPU-side; RHI buffer uploads are no-op stubs.
    add_executable(test_indirect_draw tests/test_indirect_draw.c
        src/renderer/indirect_draw.c src/core/shader_io.c src/core/log.c tests/rhi_stubs.c)
    target_include_directories(test_indirect_draw PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_indirect_draw PRIVATE m)
    add_test(NAME test_indirect_draw COMMAND test_indirect_draw)

    # test_particles: CPU-side fallback command construction for the GPU particle path
    add_executable(test_particles tests/test_particles.c)
    target_include_directories(test_particles PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_particles COMMAND test_particles)

    # test_input: input state machine & tracking
    add_executable(test_input tests/test_input.c
        src/platform/input.c)
    target_include_directories(test_input PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_input PRIVATE m)
    add_test(NAME test_input COMMAND test_input)

    add_executable(test_input_extended tests/test_input_extended.c
        src/platform/input_extended.c)
    target_include_directories(test_input_extended PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_input_extended PRIVATE m Threads::Threads)
    add_test(NAME test_input_extended COMMAND test_input_extended)
    set_tests_properties(test_input_extended PROPERTIES LABELS "headless;platform_contract")

    if(ENGINE_PLATFORM STREQUAL "linux")
        add_executable(test_input_extended_single_cpu tests/test_input_extended.c
            src/platform/input_extended.c)
        target_include_directories(test_input_extended_single_cpu PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_input_extended_single_cpu PRIVATE
            INPUT_EXTENDED_TEST_SINGLE_CPU=1 _GNU_SOURCE)
        target_link_libraries(test_input_extended_single_cpu PRIVATE m Threads::Threads)
        add_test(NAME test_input_extended_single_cpu COMMAND test_input_extended_single_cpu)
        set_tests_properties(test_input_extended_single_cpu PROPERTIES
            LABELS "headless;platform_contract" RUN_SERIAL TRUE)
    endif()

    if(ENGINE_PLATFORM STREQUAL "linux")
        add_executable(test_pad_linux_feedback tests/test_pad_linux_feedback.c
            src/platform/input_extended.c src/core/log.c)
        target_include_directories(test_pad_linux_feedback PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_pad_linux_feedback PRIVATE ENGINE_PLATFORM_LINUX=1)
        target_link_libraries(test_pad_linux_feedback PRIVATE m)
        add_test(NAME test_pad_linux_feedback COMMAND test_pad_linux_feedback)
        set_tests_properties(test_pad_linux_feedback PROPERTIES LABELS "headless;platform_contract")
    endif()

    if(ENGINE_PLATFORM STREQUAL "windows")
        add_executable(test_pad_win_feedback tests/test_pad_win_feedback.c
            src/platform/input_extended.c src/platform/time.c src/core/log.c)
        target_include_directories(test_pad_win_feedback PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_pad_win_feedback PRIVATE
            ENGINE_PLATFORM_WINDOWS=1)
        target_link_libraries(test_pad_win_feedback PRIVATE kernel32)
        add_test(NAME test_pad_win_feedback COMMAND test_pad_win_feedback)
        set_tests_properties(test_pad_win_feedback PROPERTIES LABELS "headless;platform_contract")
    else()
        add_executable(test_pad_win_feedback_portable tests/test_pad_win_feedback.c
            src/platform/input_extended.c src/core/log.c)
        target_include_directories(test_pad_win_feedback_portable PRIVATE
            ${TEST_INCLUDE_DIRS} ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_windows)
        target_compile_definitions(test_pad_win_feedback_portable PRIVATE
            ENGINE_PLATFORM_WINDOWS=1 PAD_WIN_PORTABLE_TEST=1)
        target_link_libraries(test_pad_win_feedback_portable PRIVATE m)
        add_test(NAME test_pad_win_feedback_portable COMMAND test_pad_win_feedback_portable)
        set_tests_properties(test_pad_win_feedback_portable PROPERTIES LABELS "headless;platform_contract")
    endif()

    add_executable(test_win32_touch tests/test_win32_touch.c
        src/platform/win32_touch.c src/platform/input_extended.c)
    target_include_directories(test_win32_touch PRIVATE ${TEST_INCLUDE_DIRS})
    if(NOT ENGINE_PLATFORM STREQUAL "windows")
        target_include_directories(test_win32_touch PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_windows)
    endif()
    target_link_libraries(test_win32_touch PRIVATE m)
    add_test(NAME test_win32_touch COMMAND test_win32_touch)
    set_tests_properties(test_win32_touch PROPERTIES LABELS "headless;platform_contract")

    if(ENGINE_PLATFORM STREQUAL "linux")
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(INPUT_TOUCH_WAYLAND QUIET wayland-client)
        endif()
        if(INPUT_TOUCH_WAYLAND_FOUND)
            add_executable(test_wayland_touch tests/test_wayland_touch.c
                src/platform/wayland_touch.c src/platform/input_extended.c)
            target_include_directories(test_wayland_touch PRIVATE
                ${TEST_INCLUDE_DIRS} ${INPUT_TOUCH_WAYLAND_INCLUDE_DIRS})
            target_link_libraries(test_wayland_touch PRIVATE m ${INPUT_TOUCH_WAYLAND_LIBRARIES})
            add_test(NAME test_wayland_touch COMMAND test_wayland_touch)
            set_tests_properties(test_wayland_touch PROPERTIES LABELS "headless;platform_contract")
        endif()
    endif()

    # test_break_replay_window: application-message anti-replay window
    # (pure C; library code lives with break_net but has no dependency).
    add_executable(test_break_replay_window tests/test_break_replay_window.c
        src/network/break_replay_window.c)
    target_include_directories(test_break_replay_window PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_break_replay_window COMMAND test_break_replay_window)
    set_tests_properties(test_break_replay_window PROPERTIES LABELS "headless;network")

    # test_break_msg_rate: per-connection message/byte token buckets.
    if(TARGET break_crash_symbolize)
        add_executable(test_break_crash_symbolize tests/test_break_crash_symbolize.c
            src/platform/platform_fs.c src/core/break_version.c)
        target_include_directories(test_break_crash_symbolize PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_crash_symbolize PRIVATE BREAK_TEST_CC="${CMAKE_C_COMPILER}"
            BREAK_TEST_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src" BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        target_link_libraries(test_break_crash_symbolize PRIVATE break_crash_symbolize)
        add_test(NAME test_break_crash_symbolize COMMAND test_break_crash_symbolize)
        set_tests_properties(test_break_crash_symbolize PROPERTIES LABELS "headless;security;crash" TIMEOUT 180)
    endif()

    if(TARGET break_crash_cluster)
        add_executable(test_break_crash_cluster tests/test_break_crash_cluster.c src/platform/platform_fs.c
            src/core/break_version.c)
        target_include_directories(test_break_crash_cluster PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_crash_cluster PRIVATE break_crash_cluster)
        add_test(NAME test_break_crash_cluster COMMAND test_break_crash_cluster)
        set_tests_properties(test_break_crash_cluster PROPERTIES LABELS "headless;security;crash" TIMEOUT 120)
    endif()

    if(BREAK_ENABLE_CRYPTO AND TARGET break_http)
        # The scripted test server uses POSIX sockets and signals; on Windows
        # break_http is covered by test_runtime_metrics_push_http and
        # fuzz_http_head (docs/design/runtime_metrics.md section 36).
        if(NOT WIN32)
            add_executable(test_break_http tests/test_break_http.c)
            target_include_directories(test_break_http PRIVATE ${TEST_INCLUDE_DIRS})
            target_compile_definitions(test_break_http PRIVATE
                BREAK_TEST_SSL_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl")
            target_link_libraries(test_break_http PRIVATE break_http pthread)
            add_test(NAME test_break_http COMMAND test_break_http)
            set_tests_properties(test_break_http PROPERTIES LABELS "headless;security;update" TIMEOUT 120)
        endif()
        add_test(NAME test_break_http_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DNM=${CMAKE_NM}
                -DHTTP_ARCHIVE=$<TARGET_FILE:break_http>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_http_target_contract.cmake)
        set_tests_properties(test_break_http_target_contract PROPERTIES
            LABELS "headless;security;platform_contract")
    endif()

    # break_net_quic (docs/design/quic_transport.md): real UDP loopback
    # evidence, C API and C++20 wrapper in lockstep (dual-language policy).
    if(TARGET break_net_quic)
        add_executable(test_break_net_quic tests/test_break_net_quic.c
            tests/test_quic_udp_proxy.c)
        set_property(TARGET test_break_net_quic PROPERTY C_STANDARD 11)
        target_include_directories(test_break_net_quic PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_net_quic PRIVATE
            BREAK_NET_QUIC_TESTING=1
            BREAK_TEST_SSL_FIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl)
        target_link_libraries(test_break_net_quic PRIVATE break_net_quic break_online)
        add_test(NAME test_break_net_quic COMMAND test_break_net_quic)
        set_tests_properties(test_break_net_quic PROPERTIES
            LABELS "headless;network;snowflake;quic" TIMEOUT 120)

        # Independently schedulable weak-net scenarios. The aggregate test
        # above stays unchanged for local full-suite compatibility.
        set(_break_quic_weak_cases
            voice_conference_weak_network
            voice_conference_seeded_weak_network
            voice_conference_seeded_uplink_loss
            voice_conference_seeded_downlink_loss)
        foreach(case IN LISTS _break_quic_weak_cases)
            add_test(NAME test_break_net_quic_${case}
                COMMAND test_break_net_quic --only ${case})
            set_tests_properties(test_break_net_quic_${case} PROPERTIES
                LABELS "headless;network;snowflake;quic;weak_network" TIMEOUT 120)
        endforeach()
        unset(_break_quic_weak_cases)

        add_executable(test_break_net_quic_cpp20 tests/test_break_net_quic_cpp20.cpp)
        set_property(TARGET test_break_net_quic_cpp20 PROPERTY CXX_STANDARD 20)
        set_property(TARGET test_break_net_quic_cpp20 PROPERTY CXX_STANDARD_REQUIRED ON)
        target_include_directories(test_break_net_quic_cpp20 PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_net_quic_cpp20 PRIVATE
            BREAK_TEST_SSL_FIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl)
        target_link_libraries(test_break_net_quic_cpp20 PRIVATE break_net_quic)
        add_test(NAME test_break_net_quic_cpp20 COMMAND test_break_net_quic_cpp20)
        set_tests_properties(test_break_net_quic_cpp20 PROPERTIES
            LABELS "headless;network;snowflake;quic" TIMEOUT 120)
    endif()

    if(BREAK_ENABLE_CRYPTO AND TARGET break_http AND TARGET break_update AND TARGET break_manifest_tool
       AND TARGET break_manifest_verify AND NOT WIN32)
        # The reference server and the e2e client are test/dev tools: they are
        # never linked into engine, engine_demo, dxx_break or editor.
        add_executable(break_update_server tools/break_update_server.c)
        target_link_libraries(break_update_server PRIVATE OpenSSL::SSL OpenSSL::Crypto)
        add_executable(break_update_e2e tests/break_update_e2e.c src/platform/platform_fs.c)
        target_include_directories(break_update_e2e PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(break_update_e2e PRIVATE break_http break_update)
        add_test(NAME test_break_update_e2e
            COMMAND ${CMAKE_COMMAND}
                -DTOOL=$<TARGET_FILE:break_manifest_tool>
                -DVERIFY=$<TARGET_FILE:break_manifest_verify>
                -DSERVER=$<TARGET_FILE:break_update_server>
                -DCLIENT=$<TARGET_FILE:break_update_e2e>
                "-DTARGET_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DCERT=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl/break_test_cert.pem
                -DKEY=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl/break_test_key.pem
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/break-update-e2e
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_update_e2e.cmake)
        set_tests_properties(test_break_update_e2e PROPERTIES LABELS "headless;security;update" TIMEOUT 180)
    endif()

    if(TARGET break_crash_upload_http AND NOT WIN32)
        add_executable(test_break_crash_upload_http tests/test_break_crash_upload_http.c
            src/platform/platform_fs.c src/core/break_version.c)
        target_include_directories(test_break_crash_upload_http PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(test_break_crash_upload_http PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        target_link_libraries(test_break_crash_upload_http PRIVATE break_crash_upload_http pthread)
        add_test(NAME test_break_crash_upload_http COMMAND test_break_crash_upload_http)
        set_tests_properties(test_break_crash_upload_http PROPERTIES LABELS "headless;security;crash" TIMEOUT 120)
    endif()

    if(TARGET runtime_metrics_push_http)
        add_executable(test_runtime_metrics_push_http tests/test_runtime_metrics_push_http.c)
        target_include_directories(test_runtime_metrics_push_http PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_runtime_metrics_push_http PRIVATE runtime_metrics_push_http
            Threads::Threads)
        add_test(NAME test_runtime_metrics_push_http COMMAND test_runtime_metrics_push_http)
        set_tests_properties(test_runtime_metrics_push_http PROPERTIES
            LABELS "headless;runtime_core;security" TIMEOUT 120)
    endif()

    if(TARGET break_crash_cluster AND TARGET break_crash_upload_http AND TARGET break_crash_symbolize)
        add_test(NAME test_break_crash_server_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DNM=${CMAKE_NM}
                -DCRASH_ARCHIVE=$<TARGET_FILE:break_crash>
                -DUPLOAD_ARCHIVE=$<TARGET_FILE:break_crash_upload_http>
                -DCLUSTER_ARCHIVE=$<TARGET_FILE:break_crash_cluster>
                -DSYMBOLIZE_ARCHIVE=$<TARGET_FILE:break_crash_symbolize>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_crash_server_target_contract.cmake)
        set_tests_properties(test_break_crash_server_target_contract PROPERTIES
            LABELS "headless;security;platform_contract")
    endif()

    if(TARGET break_crash_cluster AND TARGET break_crash_upload_http AND TARGET break_http)
        # Reference collector, report tool and the e2e client: dev/test tools,
        # never linked into engine, engine_demo, dxx_break or editor.
        add_executable(break_crash_server tools/break_crash_server.c
            src/platform/platform_fs.c src/core/break_version.c)
        target_compile_definitions(break_crash_server PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        target_link_libraries(break_crash_server PRIVATE break_crash_cluster OpenSSL::SSL OpenSSL::Crypto)
        add_executable(break_crash_report tools/break_crash_report.c
            src/platform/platform_fs.c src/core/break_version.c)
        target_compile_definitions(break_crash_report PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        target_link_libraries(break_crash_report PRIVATE break_crash_cluster)
        add_executable(break_crash_e2e tests/break_crash_e2e.c src/platform/platform_fs.c
            src/core/break_version.c)
        target_include_directories(break_crash_e2e PRIVATE ${TEST_INCLUDE_DIRS})
        target_compile_definitions(break_crash_e2e PRIVATE BREAK_BUILD_ID="${BREAK_BUILD_ID}")
        # the faulting child needs frame pointers and no PIE so the walker and nm agree
        target_compile_options(break_crash_e2e PRIVATE -fno-omit-frame-pointer -O0)
        target_link_libraries(break_crash_e2e PRIVATE break_crash_upload_http)
        add_test(NAME test_break_crash_e2e
            COMMAND ${CMAKE_COMMAND}
                -DSERVER=$<TARGET_FILE:break_crash_server>
                -DREPORT=$<TARGET_FILE:break_crash_report>
                -DCLIENT=$<TARGET_FILE:break_crash_e2e>
                "-DTARGET_RUNNER=${CMAKE_CROSSCOMPILING_EMULATOR}"
                -DCERT=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl/break_test_cert.pem
                -DKEY=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/ssl/break_test_key.pem
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/break-crash-e2e
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_crash_e2e.cmake)
        set_tests_properties(test_break_crash_e2e PROPERTIES LABELS "headless;security;crash" TIMEOUT 180)
    endif()

    if(BREAK_ENABLE_CRYPTO AND TARGET break_integrity)
        add_executable(test_break_integrity tests/test_break_integrity.c)
        target_include_directories(test_break_integrity PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_integrity PRIVATE break_integrity)
        add_test(NAME test_break_integrity COMMAND test_break_integrity)
        set_tests_properties(test_break_integrity PROPERTIES LABELS "headless;security")
    endif()

    add_executable(test_break_authority tests/test_break_authority.c)
    target_include_directories(test_break_authority PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_authority PRIVATE break_authority)
    add_test(NAME test_break_authority COMMAND test_break_authority)
    set_tests_properties(test_break_authority PROPERTIES LABELS "headless;security")

    if(BREAK_ENABLE_CRYPTO AND TARGET break_integrity)
        add_test(NAME test_break_authority_target_contract
            COMMAND ${CMAKE_COMMAND}
                -DENGINE_CMAKE=${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt
                -DNM=${CMAKE_NM}
                -DAUTH_ARCHIVE=$<TARGET_FILE:break_authority>
                -DINTEG_ARCHIVE=$<TARGET_FILE:break_integrity>
                -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_break_authority_target_contract.cmake)
        set_tests_properties(test_break_authority_target_contract PROPERTIES
            LABELS "headless;security;platform_contract")
    endif()

    add_executable(test_break_msg_rate tests/test_break_msg_rate.c
        src/network/break_msg_rate.c)
    target_include_directories(test_break_msg_rate PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_break_msg_rate COMMAND test_break_msg_rate)
    set_tests_properties(test_break_msg_rate PROPERTIES LABELS "headless;network")

    add_executable(test_break_identity_rate tests/test_break_identity_rate.c
        src/network/break_identity_rate.c src/network/break_msg_rate.c)
    target_include_directories(test_break_identity_rate PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_break_identity_rate COMMAND test_break_identity_rate)
    set_tests_properties(test_break_identity_rate PROPERTIES LABELS "headless;network")

    add_executable(test_break_keyring tests/test_break_keyring.c
        src/network/break_keyring.c)
    target_include_directories(test_break_keyring PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_break_keyring COMMAND test_break_keyring)
    set_tests_properties(test_break_keyring PROPERTIES LABELS "headless;security")

    add_executable(test_keyring_lock tests/test_keyring_lock.c
        src/platform/keyring_lock.c)
    target_include_directories(test_keyring_lock PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_keyring_lock PRIVATE Threads::Threads)
    add_test(NAME test_keyring_lock COMMAND test_keyring_lock)
    set_tests_properties(test_keyring_lock PROPERTIES LABELS "headless;security;platform")
    add_test(NAME test_keyring_lock_windows_contract
        COMMAND ${CMAKE_COMMAND}
            -DLOCK_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/keyring_lock.c
            -DCORE_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/apps/core_app/core_app_net_transport.c
            -DKEYGEN_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tools/break_keygen.c
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_keyring_lock_windows.cmake)
    set_tests_properties(test_keyring_lock_windows_contract PROPERTIES
        LABELS "headless;security;platform_contract")

    if(BREAK_ENABLE_CRYPTO AND TARGET break_crypto)
        add_executable(test_break_enroll tests/test_break_enroll.c
            src/network/break_enroll.c src/network/break_keyring.c)
        target_include_directories(test_break_enroll PRIVATE ${TEST_INCLUDE_DIRS})
        target_link_libraries(test_break_enroll PRIVATE break_crypto)
        add_test(NAME test_break_enroll COMMAND test_break_enroll)
        set_tests_properties(test_break_enroll PROPERTIES LABELS "headless;security")
    endif()

    # test_break_prediction: client-side prediction with server reconciliation
    # (pure C, no transport; docs/design/client_prediction.md).
    add_executable(test_break_prediction tests/test_break_prediction.c
        src/network/break_prediction.c)
    target_include_directories(test_break_prediction PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_break_prediction COMMAND test_break_prediction)
    set_tests_properties(test_break_prediction PROPERTIES LABELS "headless;network")

    add_executable(test_break_prediction_wire tests/test_break_prediction_wire.c
        src/network/break_prediction.c src/network/break_prediction_wire.c)
    target_include_directories(test_break_prediction_wire PRIVATE ${TEST_INCLUDE_DIRS})
    add_test(NAME test_break_prediction_wire COMMAND test_break_prediction_wire)
    set_tests_properties(test_break_prediction_wire PROPERTIES LABELS "headless;network")

    # test_break_prediction_world: prediction bound to one entity component in
    # an ECS World, the server's authoritative step, and reconciliation from a
    # replicated mirror World fed by snapshot deltas
    # (docs/design/client_prediction.md section 9).
    add_executable(test_break_prediction_world tests/test_break_prediction_world.c
        src/network/break_prediction.c src/network/break_prediction_world.c)
    target_include_directories(test_break_prediction_world PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_break_prediction_world PRIVATE break_ecs_replication)
    add_test(NAME test_break_prediction_world COMMAND test_break_prediction_world)
    set_tests_properties(test_break_prediction_world PROPERTIES LABELS "headless;network;ecs")

    # test_break_lag_compensation: server-side rewind of entity boxes for hit
    # checks at the tick a client saw (docs/design/lag_compensation.md).
    add_executable(test_break_lag_compensation tests/test_break_lag_compensation.c
        src/network/break_lag_compensation.c)
    target_include_directories(test_break_lag_compensation PRIVATE ${TEST_INCLUDE_DIRS})
    if(UNIX)
        target_link_libraries(test_break_lag_compensation PRIVATE m)
    endif()
    add_test(NAME test_break_lag_compensation COMMAND test_break_lag_compensation)
    set_tests_properties(test_break_lag_compensation PROPERTIES LABELS "headless;network")

    # test_break_snapshot_interp: remote-entity snapshot interpolation
    # (docs/design/client_prediction.md section 6).
    add_executable(test_break_snapshot_interp tests/test_break_snapshot_interp.c
        src/network/break_snapshot_interp.c)
    target_include_directories(test_break_snapshot_interp PRIVATE ${TEST_INCLUDE_DIRS})
    if(UNIX)
        target_link_libraries(test_break_snapshot_interp PRIVATE m)
    endif()
    add_test(NAME test_break_snapshot_interp COMMAND test_break_snapshot_interp)
    set_tests_properties(test_break_snapshot_interp PROPERTIES LABELS "headless;network")

    # test_filewatch_backend: platform-agnostic backend selection policy.
    add_executable(test_filewatch_backend tests/test_filewatch_backend.c
        src/platform/filewatch_backend.c)
    target_include_directories(test_filewatch_backend PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_filewatch_backend PRIVATE m)
    add_test(NAME test_filewatch_backend COMMAND test_filewatch_backend)

    # R443: test_wayland — pure wl_output enumeration logic (wayland_output.h
    # is header-only and wayland-free), runs headless on any platform.
    add_executable(test_wayland tests/test_wayland.c)
    target_include_directories(test_wayland PRIVATE ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_wayland PRIVATE SIMULATE_WAYLAND=1)
    target_link_libraries(test_wayland PRIVATE m)
    add_test(NAME test_wayland COMMAND test_wayland)

    add_executable(test_monitor_selection tests/test_monitor_selection.c)
    target_include_directories(test_monitor_selection PRIVATE ${TEST_INCLUDE_DIRS})
    target_link_libraries(test_monitor_selection PRIVATE m)
    add_test(NAME test_monitor_selection COMMAND test_monitor_selection)

    # Plan B Task 2: logical-vs-drawable size semantics are locked into the
    # header-only platform_size.h helpers; the unit test runs headless and the
    # cmake contract test pins the remaining window backends to consume them.
    add_executable(test_platform_size_semantics
        tests/test_platform_size_semantics.c)
    target_include_directories(test_platform_size_semantics PRIVATE
        ${TEST_INCLUDE_DIRS})
    target_compile_definitions(test_platform_size_semantics PRIVATE SIMULATE_WAYLAND=1)
    target_link_libraries(test_platform_size_semantics PRIVATE m)
    add_test(NAME test_platform_size_semantics
        COMMAND test_platform_size_semantics)

    add_test(NAME test_platform_size_contract
        COMMAND ${CMAKE_COMMAND}
            -DSIZE_HEADER=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/platform_size.h
            -DWIN32_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_win32.c
            -DWAYLAND_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_wayland.c
            -DCOCOA_SOURCE=${CMAKE_CURRENT_SOURCE_DIR}/src/platform/window_cocoa.m
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_platform_size_contract.cmake)
    set_tests_properties(test_platform_size_contract PROPERTIES
        LABELS "platform_contract")
endif()

foreach(_core_app_required_target IN ITEMS core_app_input core_app_runtime core_app core_app_asset_bake)
    if(NOT TARGET ${_core_app_required_target})
        message(FATAL_ERROR "${_core_app_required_target} must be defined outside ENGINE_BUILD_TESTS")
    endif()
endforeach()
get_target_property(_core_app_input_sources core_app_input SOURCES)
set(_core_app_input_expected_sources
    "apps/core_app/scenario.c;apps/core_app/core_app_input.c;apps/core_app/core_app_actions.c")
if(NOT "${_core_app_input_sources}" STREQUAL "${_core_app_input_expected_sources}")
    message(FATAL_ERROR "core_app_input SOURCES changed: ${_core_app_input_sources}")
endif()
get_target_property(_core_app_runtime_sources core_app_runtime SOURCES)
set(_core_app_runtime_expected_sources
    "apps/core_app/core_app.c;apps/core_app/core_app_audio.c;apps/core_app/core_app_voice.c;apps/core_app/core_app_render.c;apps/core_app/core_app_checkpoint.c;apps/core_app/core_app_simulation.c")
if(NOT "${_core_app_runtime_sources}" STREQUAL "${_core_app_runtime_expected_sources}")
    message(FATAL_ERROR "core_app_runtime SOURCES changed: ${_core_app_runtime_sources}")
endif()
get_target_property(_core_app_runtime_links core_app_runtime LINK_LIBRARIES)
set(_core_app_runtime_expected
    "engine;break_kernel;core_app_input;break_ai;break_flow;break_lua;break_kernel_lua;runtime_core;break_console;core_app_movie")
if(NOT "${_core_app_runtime_links}" STREQUAL "${_core_app_runtime_expected}")
    message(FATAL_ERROR "core_app_runtime LINK_LIBRARIES changed: ${_core_app_runtime_links}")
endif()
get_target_property(_core_app_links core_app LINK_LIBRARIES)
list(FIND _core_app_links core_app_runtime _core_app_runtime_link_index)
if(_core_app_runtime_link_index LESS 0)
    message(FATAL_ERROR "core_app does not link core_app_runtime")
endif()
foreach(_core_app_legacy IN ITEMS engine engine_demo dxx_break)
    get_target_property(_core_app_legacy_links ${_core_app_legacy} LINK_LIBRARIES)
    foreach(_core_app_link IN LISTS _core_app_legacy_links)
        if("${_core_app_link}" MATCHES "break_kernel|break_flow|break_ai|break_lua|runtime_core|core_app")
            message(FATAL_ERROR "${_core_app_legacy} links a P12 integration library: ${_core_app_link}")
        endif()
    endforeach()
endforeach()
# System console: engine, engine_demo and dxx_break must not reach
# break_console through any chain of CMake targets (direct, PUBLIC or
# PRIVATE). Walks LINK_LIBRARIES and INTERFACE_LINK_LIBRARIES; names that are
# not targets (system libraries, flags) end the walk.
foreach(_console_root IN ITEMS engine engine_demo dxx_break)
    set(_console_pending ${_console_root})
    set(_console_seen "")
    while(_console_pending)
        list(POP_FRONT _console_pending _console_target)
        if(_console_target IN_LIST _console_seen)
            continue()
        endif()
        list(APPEND _console_seen ${_console_target})
        if(_console_target STREQUAL "break_console")
            message(FATAL_ERROR "${_console_root} links break_console transitively")
        endif()
        get_target_property(_console_alias ${_console_target} ALIASED_TARGET)
        if(_console_alias)
            list(APPEND _console_pending ${_console_alias})
            continue()
        endif()
        foreach(_console_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
            get_target_property(_console_links ${_console_target} ${_console_property})
            if(NOT _console_links)
                continue()
            endif()
            foreach(_console_link IN LISTS _console_links)
                string(REGEX REPLACE "^\\$<LINK_ONLY:([^>]+)>$" "\\1" _console_link "${_console_link}")
                if(TARGET "${_console_link}")
                    list(APPEND _console_pending "${_console_link}")
                endif()
            endforeach()
        endforeach()
    endwhile()
endforeach()
get_target_property(_core_app_network_definitions core_app COMPILE_DEFINITIONS)
if(CORE_APP_ENABLE_NETWORK)
    if(NOT "CORE_APP_ENABLE_NETWORK=1" IN_LIST _core_app_network_definitions)
        message(FATAL_ERROR "CORE_APP_ENABLE_NETWORK=ON is not propagated to core_app")
    endif()
else()
    if(NOT "CORE_APP_ENABLE_NETWORK=0" IN_LIST _core_app_network_definitions)
        message(FATAL_ERROR "CORE_APP_ENABLE_NETWORK=OFF is not propagated to core_app")
    endif()
endif()
