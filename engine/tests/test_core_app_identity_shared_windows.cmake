# Source-level Win32 sidecar contract plus compile-only evidence, not Windows runtime.
if(NOT DEFINED SHARED_SOURCE OR NOT EXISTS "${SHARED_SOURCE}")
    message(FATAL_ERROR "SHARED_SOURCE is required and must name an existing source file")
endif()
file(READ "${SHARED_SOURCE}" shared_source)
string(FIND "${shared_source}" "static int shared_open_sidecar(" sidecar_begin)
string(FIND "${shared_source}" "static int shared_hex_value(" sidecar_end)
if(sidecar_begin LESS 0 OR sidecar_end LESS_EQUAL sidecar_begin)
    message(FATAL_ERROR "could not isolate shared_open_sidecar")
endif()
math(EXPR sidecar_length "${sidecar_end} - ${sidecar_begin}")
string(SUBSTRING "${shared_source}" ${sidecar_begin} ${sidecar_length} sidecar_body)
string(FIND "${sidecar_body}" "#if defined(_WIN32)" sidecar_win32_begin)
string(FIND "${sidecar_body}" "#else" sidecar_posix_else)
if(sidecar_win32_begin LESS 0 OR sidecar_posix_else LESS_EQUAL sidecar_win32_begin)
    message(FATAL_ERROR "could not isolate the Win32 branch of shared_open_sidecar")
endif()
math(EXPR sidecar_win32_length "${sidecar_posix_else} - ${sidecar_win32_begin}")
string(SUBSTRING "${sidecar_body}" ${sidecar_win32_begin} ${sidecar_win32_length}
    sidecar_win32_body)

set(errors "")
function(expect_sidecar description pattern)
    if(NOT "${sidecar_win32_body}" MATCHES "${pattern}")
        string(APPEND errors "shared_open_sidecar ${description}\n")
        set(errors "${errors}" PARENT_SCOPE)
    endif()
endfunction()
expect_sidecar("must convert bounded UTF-8 with strict invalid-character handling"
    "MultiByteToWideChar\\(CP_UTF8,[ \t\r\n]+MB_ERR_INVALID_CHARS,")
expect_sidecar("must open the reparse point itself with CreateFileW" "CreateFileW\\(")
expect_sidecar("must request read/write access"
    "GENERIC_READ[ \t\r\n]*\\|[ \t\r\n]*GENERIC_WRITE")
expect_sidecar("must use normal read/write sharing"
    "FILE_SHARE_READ[ \t\r\n]*\\|[ \t\r\n]*FILE_SHARE_WRITE")
expect_sidecar("must use OPEN_ALWAYS" "OPEN_ALWAYS")
expect_sidecar("must use FILE_FLAG_OPEN_REPARSE_POINT at open time"
    "FILE_ATTRIBUTE_NORMAL[ \t\r\n]*\\|[ \t\r\n]*FILE_FLAG_OPEN_REPARSE_POINT")
expect_sidecar("must require a disk file"
    "GetFileType\\(handle\\)[ \t\r\n]*!=[ \t\r\n]*FILE_TYPE_DISK")
expect_sidecar("must query attributes and tags from the opened handle"
    "GetFileInformationByHandleEx\\(handle,[ \t\r\n]+FileAttributeTagInfo,")
foreach(attribute DIRECTORY REPARSE_POINT DEVICE)
    expect_sidecar("must reject FILE_ATTRIBUTE_${attribute}" "FILE_ATTRIBUTE_${attribute}")
endforeach()
expect_sidecar("must transfer the validated HANDLE to a CRT fd" "_open_osfhandle\\(")
expect_sidecar("must close the HANDLE when validation or fd conversion fails" "CloseHandle\\(handle\\)")

if("${sidecar_win32_body}" MATCHES "(^|[^A-Za-z0-9_])_open[ \t\r\n]*\\(" OR
        "${sidecar_win32_body}" MATCHES "SHARED_OPEN[ \t\r\n]*\\(")
    string(APPEND errors "shared_open_sidecar must not use SHARED_OPEN/CRT _open\n")
endif()
if("${sidecar_win32_body}" MATCHES "_get_osfhandle[ \t\r\n]*\\(")
    string(APPEND errors "shared_open_sidecar must not validate a target obtained through CRT _open\n")
endif()
foreach(token CreateFileW GetFileType GetFileInformationByHandleEx _open_osfhandle)
    string(FIND "${sidecar_win32_body}" "${token}" "${token}_position")
endforeach()
if(CreateFileW_position LESS 0 OR GetFileType_position LESS 0 OR
        GetFileInformationByHandleEx_position LESS 0 OR _open_osfhandle_position LESS 0 OR
        NOT CreateFileW_position LESS GetFileType_position OR
        NOT GetFileType_position LESS GetFileInformationByHandleEx_position OR
        NOT GetFileInformationByHandleEx_position LESS _open_osfhandle_position)
    string(APPEND errors
        "shared_open_sidecar must open with no-follow, validate, then transfer the HANDLE\n")
endif()
string(REGEX MATCHALL "shared_open_sidecar[ \t\r\n]*\\(" sidecar_references "${shared_source}")
list(LENGTH sidecar_references sidecar_reference_count)
if(NOT sidecar_reference_count EQUAL 3)
    string(APPEND errors
        "create/refresh/resolve must retain one common sidecar helper with two call sites\n")
endif()
foreach(token "O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW" "SHARED_OPEN_MODE 0600"
        "fstat(fd, &status)" "S_ISREG(status.st_mode)")
    string(FIND "${shared_source}" "${token}" posix_position)
    if(posix_position LESS 0)
        string(APPEND errors "POSIX sidecar behavior changed; missing: ${token}\n")
    endif()
endforeach()
if(NOT errors STREQUAL "")
    message(FATAL_ERROR "Win32 shared identity sidecar source contract failed:\n${errors}")
endif()
message(STATUS "Win32 shared identity sidecar source contract passed")

if(DEFINED ZIG_EXECUTABLE AND NOT "${ZIG_EXECUTABLE}" STREQUAL "")
    foreach(var ENGINE_SOURCE_DIR WORK)
        if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
            message(FATAL_ERROR "${var} is required when ZIG_EXECUTABLE is provided")
        endif()
    endforeach()
    file(REMOVE_RECURSE "${WORK}")
    file(MAKE_DIRECTORY "${WORK}")
    execute_process(
        COMMAND "${ZIG_EXECUTABLE}" cc --target=x86_64-windows-gnu -std=c11
            -D_WIN32=1 -DCORE_APP_IDENTITY_SHARED_TESTING=1
            -Wall -Wextra -Wpedantic -Wconversion -Werror
            "-I${ENGINE_SOURCE_DIR}/src" "-I${ENGINE_SOURCE_DIR}/external"
            "-I${ENGINE_SOURCE_DIR}/apps/core_app"
            -c "${SHARED_SOURCE}" -o "${WORK}/core_app_identity_shared_windows.obj"
        RESULT_VARIABLE zig_result
        OUTPUT_VARIABLE zig_output
        ERROR_VARIABLE zig_error
        TIMEOUT 120)
    if(NOT zig_result EQUAL 0)
        message(FATAL_ERROR
            "Win32 shared identity sidecar Zig compile failed (${zig_result}):\n${zig_output}${zig_error}")
    endif()
    if(NOT EXISTS "${WORK}/core_app_identity_shared_windows.obj")
        message(FATAL_ERROR "Zig reported success without producing the Win32 object")
    endif()
    execute_process(
        COMMAND "${ZIG_EXECUTABLE}" cc --target=x86_64-windows-gnu -std=c11
            -D_WIN32=1 -DCORE_APP_IDENTITY_SHARED_TESTING=1
            -Wall -Wextra -Wpedantic -Wconversion -Werror
            "-I${ENGINE_SOURCE_DIR}/src" "-I${ENGINE_SOURCE_DIR}/external"
            "-I${ENGINE_SOURCE_DIR}/apps/core_app"
            -c "${ENGINE_SOURCE_DIR}/tests/test_core_app_identity_shared.c"
            -o "${WORK}/test_core_app_identity_shared_windows.obj"
        RESULT_VARIABLE zig_test_result
        OUTPUT_VARIABLE zig_test_output
        ERROR_VARIABLE zig_test_error
        TIMEOUT 120)
    if(NOT zig_test_result EQUAL 0)
        message(FATAL_ERROR
            "Win32 shared identity test Zig compile failed (${zig_test_result}):\n${zig_test_output}${zig_test_error}")
    endif()
    if(NOT EXISTS "${WORK}/test_core_app_identity_shared_windows.obj")
        message(FATAL_ERROR "Zig reported success without producing the Win32 test object")
    endif()
    message(STATUS
        "Win32 shared identity sources and test compiled with Zig; no Windows runtime was executed")
else()
    message(STATUS "Win32 shared identity sidecar Zig compile not configured; source contract only")
endif()
