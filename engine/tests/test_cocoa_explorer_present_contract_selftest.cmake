if(NOT DEFINED CONTRACT OR NOT DEFINED COCOA_EXPLORER_SOURCE)
    message(FATAL_ERROR "CONTRACT and COCOA_EXPLORER_SOURCE are required")
endif()
if(NOT EXISTS "${CONTRACT}" OR IS_DIRECTORY "${CONTRACT}")
    message(FATAL_ERROR "CONTRACT must be a readable file: ${CONTRACT}")
endif()
if(NOT EXISTS "${COCOA_EXPLORER_SOURCE}" OR IS_DIRECTORY "${COCOA_EXPLORER_SOURCE}")
    message(FATAL_ERROR "COCOA_EXPLORER_SOURCE must be a readable file: ${COCOA_EXPLORER_SOURCE}")
endif()

set(fixture "${CMAKE_CURRENT_BINARY_DIR}/cocoa-present-fixture")
file(REMOVE_RECURSE "${fixture}")
file(MAKE_DIRECTORY "${fixture}")
set(original_file "${fixture}/original.m")
set(legacy_file "${fixture}/legacy-flush.m")
set(no_double_buffer_file "${fixture}/no-double-buffer.m")
configure_file("${COCOA_EXPLORER_SOURCE}" "${original_file}" COPYONLY)
file(READ "${original_file}" source)

string(REPLACE "flushBuffer" "flush" legacy_source "${source}")
if(legacy_source STREQUAL source)
    message(FATAL_ERROR "legacy flush fixture mutation did not apply")
endif()
file(WRITE "${legacy_file}" "${legacy_source}")
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DCOCOA_EXPLORER_SOURCE=${legacy_file}"
    -P "${CONTRACT}" RESULT_VARIABLE legacy_result
    OUTPUT_VARIABLE legacy_out ERROR_VARIABLE legacy_err)
set(legacy_log "${legacy_out}\n${legacy_err}")
if(legacy_result EQUAL 0)
    message(FATAL_ERROR "legacy flush mutation escaped the contract")
endif()
string(FIND "${legacy_log}" "legacy NSOpenGLContext flush is not a present operation" legacy_diagnostic)
if(legacy_diagnostic EQUAL -1)
    message(FATAL_ERROR "legacy flush mutation failed for an unrelated reason:\n${legacy_log}")
endif()
message(STATUS "RED confirmed: legacy flush mutation rejected with its dedicated diagnostic")

string(REPLACE "NSOpenGLPFADoubleBuffer" "NSOpenGLPFAAccelerated" no_double_buffer_source "${source}")
if(no_double_buffer_source STREQUAL source)
    message(FATAL_ERROR "double-buffer fixture mutation did not apply")
endif()
file(WRITE "${no_double_buffer_file}" "${no_double_buffer_source}")
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DCOCOA_EXPLORER_SOURCE=${no_double_buffer_file}"
    -P "${CONTRACT}" RESULT_VARIABLE no_double_buffer_result
    OUTPUT_VARIABLE no_double_buffer_out ERROR_VARIABLE no_double_buffer_err)
set(no_double_buffer_log "${no_double_buffer_out}\n${no_double_buffer_err}")
if(no_double_buffer_result EQUAL 0)
    message(FATAL_ERROR "missing double-buffer mutation escaped the contract")
endif()
string(FIND "${no_double_buffer_log}"
    "missing Cocoa present contract token: NSOpenGLPFADoubleBuffer" no_double_buffer_diagnostic)
if(no_double_buffer_diagnostic EQUAL -1)
    message(FATAL_ERROR "missing double-buffer mutation failed for an unrelated reason:\n${no_double_buffer_log}")
endif()
message(STATUS "RED confirmed: missing double-buffer mutation rejected with its required-token diagnostic")

execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DCOCOA_EXPLORER_SOURCE=${original_file}"
    -P "${CONTRACT}" RESULT_VARIABLE original_result
    OUTPUT_VARIABLE original_out ERROR_VARIABLE original_err)
set(original_log "${original_out}\n${original_err}")
if(NOT original_result EQUAL 0)
    message(FATAL_ERROR "unmodified Cocoa Explorer source failed the contract:\n${original_log}")
endif()
string(FIND "${original_log}" "Cocoa Explorer present contract: PASS" original_marker)
if(original_marker EQUAL -1)
    message(FATAL_ERROR "unmodified Cocoa Explorer source did not print the success marker:\n${original_log}")
endif()
message(STATUS "GREEN confirmed: unmodified Cocoa Explorer source passed")
message(STATUS "Cocoa Explorer present contract selftest: PASS")
