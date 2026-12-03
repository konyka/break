if(NOT DEFINED CHECKPOINT_WRAPPER OR NOT EXISTS "${CHECKPOINT_WRAPPER}")
    message(FATAL_ERROR "CHECKPOINT_WRAPPER must name an existing CMake script")
endif()
if(NOT DEFINED CHECKPOINT_FUZZER OR NOT EXISTS "${CHECKPOINT_FUZZER}")
    message(FATAL_ERROR "CHECKPOINT_FUZZER must name an existing executable")
endif()
if(NOT DEFINED CHECKPOINT_WORK_DIR)
    message(FATAL_ERROR "CHECKPOINT_WORK_DIR is required")
endif()

file(REMOVE_RECURSE "${CHECKPOINT_WORK_DIR}")
file(MAKE_DIRECTORY "${CHECKPOINT_WORK_DIR}")
set(marker "CHECKPOINT_STRUCTURED_WRAPPER_OK iterations=4000 seed=41")

set(late_exit_double "${CHECKPOINT_WORK_DIR}/late-exit.cmake")
file(WRITE "${late_exit_double}" [=[
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo
    "fuzz_core_app_checkpoint: structured iterations=4000 ok=61 nofind=80 invalid=3394 overload=465 seed=41")
message(FATAL_ERROR "intentional late exit")
]=])
execute_process(COMMAND "${CMAKE_COMMAND}"
    -DCHECKPOINT_TEST_DOUBLE=${late_exit_double}
    -DCHECKPOINT_ITERATIONS=4000
    -DCHECKPOINT_SEED=41
    -P "${CHECKPOINT_WRAPPER}"
    RESULT_VARIABLE late_result OUTPUT_VARIABLE late_out ERROR_VARIABLE late_err)
set(late_combined "${late_out}${late_err}")
if(late_result EQUAL 0)
    message(FATAL_ERROR "late-exit double was accepted: ${late_combined}")
endif()
if(NOT late_combined MATCHES "exit code 1")
    message(FATAL_ERROR "late-exit rejection lacks the process exit code: ${late_combined}")
endif()
if(late_combined MATCHES "CHECKPOINT_STRUCTURED_WRAPPER_OK")
    message(FATAL_ERROR "late-exit rejection emitted the success marker: ${late_combined}")
endif()
message("wrapper selftest: late-exit rejected as expected:\n${late_combined}")

set(missing_category_double "${CHECKPOINT_WORK_DIR}/missing-category.cmake")
file(WRITE "${missing_category_double}" [=[
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo
    "fuzz_core_app_checkpoint: structured iterations=4000 ok=61 nofind=0 invalid=3394 overload=465 seed=41")
]=])
execute_process(COMMAND "${CMAKE_COMMAND}"
    -DCHECKPOINT_TEST_DOUBLE=${missing_category_double}
    -DCHECKPOINT_ITERATIONS=4000
    -DCHECKPOINT_SEED=41
    -P "${CHECKPOINT_WRAPPER}"
    RESULT_VARIABLE missing_result OUTPUT_VARIABLE missing_out ERROR_VARIABLE missing_err)
set(missing_combined "${missing_out}${missing_err}")
if(missing_result EQUAL 0)
    message(FATAL_ERROR "missing-category double was accepted: ${missing_combined}")
endif()
if(missing_combined MATCHES "CHECKPOINT_STRUCTURED_WRAPPER_OK")
    message(FATAL_ERROR "missing-category rejection emitted the success marker: ${missing_combined}")
endif()
message("wrapper selftest: missing-category rejected as expected:\n${missing_combined}")

execute_process(COMMAND "${CMAKE_COMMAND}"
    -DCHECKPOINT_FUZZER=${CHECKPOINT_FUZZER}
    -DCHECKPOINT_ITERATIONS=4000
    -DCHECKPOINT_SEED=41
    -P "${CHECKPOINT_WRAPPER}"
    RESULT_VARIABLE real_result OUTPUT_VARIABLE real_out ERROR_VARIABLE real_err)
set(real_combined "${real_out}${real_err}")
if(NOT real_result EQUAL 0)
    message(FATAL_ERROR "real 4000/41 structured run was rejected: ${real_combined}")
endif()
if(NOT real_combined MATCHES "${marker}")
    message(FATAL_ERROR "real 4000/41 structured run lacks the success marker: ${real_combined}")
endif()
message("wrapper selftest: real 4000/41 accepted:\n${real_combined}")

file(REMOVE_RECURSE "${CHECKPOINT_WORK_DIR}")
message("checkpoint structured wrapper selftest passed")
