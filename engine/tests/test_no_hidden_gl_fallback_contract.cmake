if(NOT DEFINED SCANNER OR NOT DEFINED WHITELIST OR NOT DEFINED WORK)
    message(FATAL_ERROR "SCANNER, WHITELIST and WORK are required")
endif()
foreach(input IN ITEMS "${SCANNER}" "${WHITELIST}")
    if(NOT EXISTS "${input}" OR IS_DIRECTORY "${input}")
        message(FATAL_ERROR "scanner input must be a readable file: ${input}")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
set(fixture "${WORK}/engine-fixture")
file(MAKE_DIRECTORY "${fixture}/build-archive/src" "${fixture}/src")
file(WRITE "${fixture}/build-archive/src/rhi_gl.c" "rhi_gl opengl32 GLX\n")
file(WRITE "${fixture}/src/clean.c" "int clean_value;\n")

execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DENGINE_SOURCE_DIR=${fixture}"
    "-DWHITELIST=${WHITELIST}"
    -P "${SCANNER}" RESULT_VARIABLE clean_result
    OUTPUT_VARIABLE clean_out ERROR_VARIABLE clean_err)
set(clean_log "${clean_out}\n${clean_err}")
if(NOT clean_result EQUAL 0)
    message(FATAL_ERROR "build-archive fixture was not ignored by the real scanner:\n${clean_log}")
endif()
string(FIND "${clean_log}" "no hidden GL fallback" clean_marker)
if(clean_marker EQUAL -1)
    message(FATAL_ERROR "initial scanner run did not print its success marker:\n${clean_log}")
endif()
message(STATUS "GREEN confirmed: build-archive bad copy was ignored")

file(WRITE "${fixture}/src/actual.c" "rhi_gl\n")
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DENGINE_SOURCE_DIR=${fixture}"
    "-DWHITELIST=${WHITELIST}"
    -P "${SCANNER}" RESULT_VARIABLE actual_result
    OUTPUT_VARIABLE actual_out ERROR_VARIABLE actual_err)
set(actual_log "${actual_out}\n${actual_err}")
if(actual_result EQUAL 0)
    message(FATAL_ERROR "real src/actual.c GL fallback escaped the scanner")
endif()
string(FIND "${actual_log}" "hidden GL fallback outside whitelist" actual_diagnostic)
string(FIND "${actual_log}" "src/actual.c" actual_path)
if(actual_diagnostic EQUAL -1 OR actual_path EQUAL -1)
    message(FATAL_ERROR "src/actual.c failed for an unrelated reason or lacked its path:\n${actual_log}")
endif()
message(STATUS "RED confirmed: real src/actual.c violation was rejected with its path")

file(REMOVE "${fixture}/src/actual.c")
execute_process(COMMAND "${CMAKE_COMMAND}"
    "-DENGINE_SOURCE_DIR=${fixture}"
    "-DWHITELIST=${WHITELIST}"
    -P "${SCANNER}" RESULT_VARIABLE restored_result
    OUTPUT_VARIABLE restored_out ERROR_VARIABLE restored_err)
set(restored_log "${restored_out}\n${restored_err}")
if(NOT restored_result EQUAL 0)
    message(FATAL_ERROR "scanner did not recover after removing src/actual.c:\n${restored_log}")
endif()
string(FIND "${restored_log}" "no hidden GL fallback" restored_marker)
if(restored_marker EQUAL -1)
    message(FATAL_ERROR "restored scanner run did not print its success marker:\n${restored_log}")
endif()
message(STATUS "GREEN confirmed: removing src/actual.c restored a clean scan")
message(STATUS "no hidden GL fallback contract: PASS")
