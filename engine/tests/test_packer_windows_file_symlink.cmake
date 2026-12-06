if(NOT DEFINED PACKER OR NOT DEFINED VERIFY OR NOT DEFINED WORK)
    message(FATAL_ERROR "PACKER, VERIFY and WORK are required")
endif()
if(NOT WIN32)
    message(FATAL_ERROR "test_packer_windows_file_symlink requires native Windows")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/src")
file(WRITE "${WORK}/src/real.bin" "linked bytes")
file(CREATE_LINK "${WORK}/src/real.bin" "${WORK}/src/file_link"
     SYMBOLIC RESULT file_link_rc)
if(NOT file_link_rc STREQUAL "0")
    string(TOLOWER "${file_link_rc}" link_error)
    # CMake returns the localized system message, so the English text and the
    # error code are not reliable. Privilege names are never localized: a
    # token without SeCreateSymbolicLinkPrivilege (and no Developer Mode, or
    # the link above would have succeeded) cannot create the link.
    set(privilege_missing FALSE)
    execute_process(COMMAND "$ENV{SystemRoot}/System32/whoami.exe" /priv
                    RESULT_VARIABLE whoami_rc OUTPUT_VARIABLE whoami_out
                    ERROR_QUIET)
    if(whoami_rc EQUAL 0 AND NOT whoami_out MATCHES "SeCreateSymbolicLinkPrivilege")
        set(privilege_missing TRUE)
    endif()
    if(privilege_missing OR
       link_error MATCHES "a required privilege is not held" OR
       link_error MATCHES "privilege" OR
       link_error MATCHES "(^|[^0-9])1314([^0-9]|$)")
        set(skip_token "PACKER_WINDOWS_FILE_SYMLINK_PRIVILEGE_SKIP")
        file(REMOVE_RECURSE "${WORK}")
        message(STATUS "${skip_token}: ${file_link_rc}")
        if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.29)
            cmake_language(EXIT 77)
        endif()
        message(FATAL_ERROR "CMake < 3.29 cannot return 77; CTest must classify the privilege token above as SKIP")
    endif()
    message(FATAL_ERROR "Windows file symlink creation failed for a non-permission reason: ${file_link_rc}")
endif()

execute_process(COMMAND "${PACKER}" "${WORK}/out.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "packer rejected a native Windows file symlink (${rc}): ${out}${err}")
endif()
execute_process(COMMAND "${VERIFY}" "${WORK}/out.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "verify_pak rejected a native Windows file symlink (${rc}): ${out}${err}")
endif()
if(NOT out MATCHES "(^|\n)2 pak entries")
    message(FATAL_ERROR "Windows file symlink pak did not contain exactly two entries: ${out}${err}")
endif()
string(REGEX MATCHALL "OK: '[^']+' \\([0-9]+ bytes\\) matches" ok_lines "${out}")
list(LENGTH ok_lines ok_count)
if(NOT ok_count EQUAL 2)
    message(FATAL_ERROR "Windows file symlink verify set was not exactly two entries: ${out}${err}")
endif()
foreach(entry IN ITEMS real.bin file_link)
    string(FIND "${out}" "OK: '${entry}' (12 bytes) matches" entry_pos)
    if(entry_pos EQUAL -1)
        message(FATAL_ERROR "Windows file symlink verify did not report the 12-byte target for '${entry}': ${out}${err}")
    endif()
endforeach()

file(WRITE "${WORK}/src/real.bin" "linked BYTES")
execute_process(COMMAND "${VERIFY}" "${WORK}/out.pak" "${WORK}/src"
                RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(rc EQUAL 0)
    message(FATAL_ERROR "verify_pak accepted same-length changed symlink target content: ${out}${err}")
endif()
foreach(entry IN ITEMS real.bin file_link)
    if(NOT err MATCHES "FAIL: content mismatch for '${entry}'")
        message(FATAL_ERROR "verify_pak did not report changed target content for '${entry}': ${out}${err}")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
message(STATUS "Native Windows file symlink contract: PASS")
