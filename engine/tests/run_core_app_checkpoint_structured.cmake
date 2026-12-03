foreach(required CHECKPOINT_ITERATIONS CHECKPOINT_SEED)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

if(DEFINED CHECKPOINT_TEST_DOUBLE)
    if(DEFINED CHECKPOINT_FUZZER)
        message(FATAL_ERROR "CHECKPOINT_TEST_DOUBLE is selftest-only and excludes CHECKPOINT_FUZZER")
    endif()
    if(NOT EXISTS "${CHECKPOINT_TEST_DOUBLE}")
        message(FATAL_ERROR "CHECKPOINT_TEST_DOUBLE must name an existing CMake script")
    endif()
    set(command "${CMAKE_COMMAND}" -P "${CHECKPOINT_TEST_DOUBLE}")
else()
    if(NOT DEFINED CHECKPOINT_FUZZER OR NOT EXISTS "${CHECKPOINT_FUZZER}")
        message(FATAL_ERROR "CHECKPOINT_FUZZER must name an existing executable")
    endif()
    set(command "${CHECKPOINT_FUZZER}" --structured
        "${CHECKPOINT_ITERATIONS}" "${CHECKPOINT_SEED}")
endif()

execute_process(COMMAND ${command}
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT "${result}" STREQUAL "0")
    message(FATAL_ERROR
        "checkpoint structured process failed with exit code ${result}\nstdout:\n${out}\nstderr:\n${err}")
endif()
if(NOT "${err}" STREQUAL "")
    message(FATAL_ERROR "checkpoint structured process wrote stderr on success:\n${err}")
endif()

set(output_pattern
    "^fuzz_core_app_checkpoint: structured iterations=${CHECKPOINT_ITERATIONS} ok=([1-9][0-9]*) nofind=([1-9][0-9]*) invalid=([1-9][0-9]*) overload=([1-9][0-9]*) seed=${CHECKPOINT_SEED}\n$")
string(REGEX MATCH "${output_pattern}" matched "${out}")
if("${matched}" STREQUAL "" OR NOT "${matched}" STREQUAL "${out}")
    message(FATAL_ERROR
        "checkpoint structured output must be exactly one line with matching iterations/seed and non-zero ok/nofind/invalid/overload counts\nstdout:\n${out}")
endif()

math(EXPR total
    "${CMAKE_MATCH_1} + ${CMAKE_MATCH_2} + ${CMAKE_MATCH_3} + ${CMAKE_MATCH_4}")
if(NOT "${total}" STREQUAL "${CHECKPOINT_ITERATIONS}")
    message(FATAL_ERROR
        "checkpoint structured counts sum to ${total}, expected ${CHECKPOINT_ITERATIONS}\nstdout:\n${out}")
endif()

message("${out}CHECKPOINT_STRUCTURED_WRAPPER_OK iterations=${CHECKPOINT_ITERATIONS} seed=${CHECKPOINT_SEED}")
