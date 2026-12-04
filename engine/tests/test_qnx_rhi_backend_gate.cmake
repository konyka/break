foreach(required_var ENGINE_SOURCE_DIR TEST_BINARY_DIR HOST_C_COMPILER HOST_CXX_COMPILER)
    if(NOT DEFINED ${required_var} OR "${${required_var}}" STREQUAL "")
        message(FATAL_ERROR "${required_var} is required")
    endif()
endforeach()
if(NOT DEFINED CMAKE_BIN)
    set(CMAKE_BIN "${CMAKE_COMMAND}")
endif()

# QNX RHI gate, executed for real: nested configures of the engine with
# CMAKE_SYSTEM_NAME=QNX and the host compiler. No QNX SDP is needed because
# the gate runs before anything is compiled; the Screen layer is "found" by
# pointing the cached ENGINE_QNX_SCREEN_* paths at the fake Screen SDK.
# Vulkan/shaderc discovery is not under test: cached paths short-circuit it
# (they only need to exist), so every host resolves the gate the same way.
file(REMOVE_RECURSE "${TEST_BINARY_DIR}")
file(MAKE_DIRECTORY "${TEST_BINARY_DIR}")
set(toolchain "${TEST_BINARY_DIR}/toolchain-qnx-host.cmake")
file(WRITE "${toolchain}"
    "set(CMAKE_SYSTEM_NAME QNX)\n"
    "set(CMAKE_SYSTEM_VERSION 1)\n"
    "set(CMAKE_C_COMPILER \"${HOST_C_COMPILER}\")\n"
    "set(CMAKE_CXX_COMPILER \"${HOST_CXX_COMPILER}\")\n")

set(common_args
    "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${toolchain}"
    -DENGINE_BUILD_TESTS=OFF -DMYUI_PAL=dummy
    "-DVulkan_LIBRARY=${ENGINE_SOURCE_DIR}/CMakeLists.txt"
    "-DVulkan_INCLUDE_DIR=${ENGINE_SOURCE_DIR}/external"
    "-DSHADERC_LIB=${ENGINE_SOURCE_DIR}/CMakeLists.txt"
    "-DSHADERC_INCLUDE_DIR=${ENGINE_SOURCE_DIR}/external")
if(DEFINED CMAKE_GENERATOR AND NOT "${CMAKE_GENERATOR}" STREQUAL "")
    list(APPEND common_args -G "${CMAKE_GENERATOR}")
endif()
if(DEFINED BREAK_ENABLE_CRYPTO AND NOT "${BREAK_ENABLE_CRYPTO}" STREQUAL "")
    list(APPEND common_args "-DBREAK_ENABLE_CRYPTO:BOOL=${BREAK_ENABLE_CRYPTO}")
endif()
set(screen_found_args
    "-DENGINE_QNX_SCREEN_INCLUDE_DIR=${ENGINE_SOURCE_DIR}/tests/fake_qnx_screen"
    "-DENGINE_QNX_SCREEN_LIBRARY=${ENGINE_SOURCE_DIR}/tests/fake_qnx_screen/screen/screen.h")
set(screen_missing_args
    "-DENGINE_QNX_SCREEN_INCLUDE_DIR=ENGINE_QNX_SCREEN_INCLUDE_DIR-NOTFOUND"
    "-DENGINE_QNX_SCREEN_LIBRARY=ENGINE_QNX_SCREEN_LIBRARY-NOTFOUND")

function(qnx_configure tag out_result out_effective out_text)
    set(binary_dir "${TEST_BINARY_DIR}/${tag}")
    file(REMOVE_RECURSE "${binary_dir}")
    execute_process(
        COMMAND "${CMAKE_BIN}" -S "${ENGINE_SOURCE_DIR}" -B "${binary_dir}"
            ${common_args} ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error_output)
    set(effective "")
    if(EXISTS "${binary_dir}/CMakeCache.txt")
        file(STRINGS "${binary_dir}/CMakeCache.txt" effective_line
            REGEX "^ENGINE_RHI_BACKEND_EFFECTIVE:INTERNAL=")
        string(REGEX REPLACE "^[^=]*=" "" effective "${effective_line}")
    endif()
    set(${out_result} "${result}" PARENT_SCOPE)
    set(${out_effective} "${effective}" PARENT_SCOPE)
    set(${out_text} "${output}${error_output}" PARENT_SCOPE)
endfunction()

function(expect_headless tag)
    qnx_configure(${tag} result effective text ${ARGN})
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "qnx ${tag} must configure:\n${text}")
    endif()
    if(NOT effective STREQUAL "headless")
        message(FATAL_ERROR "qnx ${tag} must resolve to headless; got '${effective}'")
    endif()
endfunction()

function(expect_fatal tag pattern)
    qnx_configure(${tag} result effective text ${ARGN})
    if(result EQUAL 0)
        message(FATAL_ERROR "qnx ${tag} configured (effective='${effective}') but must fail closed")
    endif()
    if(NOT text MATCHES "${pattern}")
        message(FATAL_ERROR "qnx ${tag} failed for an unexpected reason:\n${text}")
    endif()
endfunction()

expect_headless(auto-no-screen ${screen_missing_args} -DENGINE_RHI_BACKEND=auto)
expect_headless(auto-screen ${screen_found_args} -DENGINE_RHI_BACKEND=auto)

qnx_configure(vulkan-screen result effective text
    ${screen_found_args} -DENGINE_RHI_BACKEND=vulkan)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "qnx explicit vulkan with the Screen layer must configure:\n${text}")
endif()
if(NOT effective STREQUAL "vulkan")
    message(FATAL_ERROR "qnx explicit vulkan with Screen must resolve to vulkan; got '${effective}'")
endif()
if(NOT text MATCHES "QNX Screen window layer: ")
    message(FATAL_ERROR "qnx explicit vulkan did not compile the Screen window layer:\n${text}")
endif()
file(STRINGS "${TEST_BINARY_DIR}/vulkan-screen/CMakeCache.txt" vk_cache
    REGEX "^ENGINE_VULKAN:BOOL=ON$")
if(NOT vk_cache)
    message(FATAL_ERROR "qnx explicit vulkan must set ENGINE_VULKAN=ON")
endif()

expect_fatal(vulkan-no-screen
    "ENGINE_RHI_BACKEND=vulkan on qnx requires the QNX Screen window layer"
    ${screen_missing_args} -DENGINE_RHI_BACKEND=vulkan)
expect_fatal(vulkan-screen-disabled
    "ENGINE_RHI_BACKEND=vulkan on qnx requires the QNX Screen window layer"
    ${screen_found_args} -DENGINE_QNX_SCREEN=OFF -DENGINE_RHI_BACKEND=vulkan)
expect_fatal(opengl-screen
    "ENGINE_RHI_BACKEND=opengl is UNAVAILABLE on qnx"
    ${screen_found_args} -DENGINE_RHI_BACKEND=opengl)
expect_fatal(d3d12-screen
    "ENGINE_RHI_BACKEND=d3d12 is UNAVAILABLE on qnx"
    ${screen_found_args} -DENGINE_RHI_BACKEND=d3d12)
expect_fatal(legacy-vulkan-option
    "ENGINE_VULKAN on qnx requires ENGINE_RHI_BACKEND=vulkan"
    ${screen_found_args} -DENGINE_RHI_BACKEND=auto -DENGINE_VULKAN=ON)

# Reconfiguring the explicit-vulkan tree back to auto must return to headless:
# the ENGINE_VULKAN=ON written by the vulkan backend is a build default, not a
# user choice, so it must not trip the legacy-option guard.
execute_process(
    COMMAND "${CMAKE_BIN}" -S "${ENGINE_SOURCE_DIR}" -B "${TEST_BINARY_DIR}/vulkan-screen"
        ${common_args} ${screen_found_args} -DENGINE_RHI_BACKEND=auto
    RESULT_VARIABLE reconfigure_result
    OUTPUT_VARIABLE reconfigure_output
    ERROR_VARIABLE reconfigure_error)
if(NOT reconfigure_result EQUAL 0)
    message(FATAL_ERROR
        "qnx vulkan -> auto reconfigure must succeed:\n${reconfigure_output}${reconfigure_error}")
endif()
file(STRINGS "${TEST_BINARY_DIR}/vulkan-screen/CMakeCache.txt" reconfigure_effective
    REGEX "^ENGINE_RHI_BACKEND_EFFECTIVE:INTERNAL=")
if(NOT reconfigure_effective STREQUAL "ENGINE_RHI_BACKEND_EFFECTIVE:INTERNAL=headless")
    message(FATAL_ERROR "qnx vulkan -> auto reconfigure must resolve to headless; got '${reconfigure_effective}'")
endif()
