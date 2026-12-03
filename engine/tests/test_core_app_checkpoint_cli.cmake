if(NOT DEFINED CHECKPOINT_FUZZER OR NOT EXISTS "${CHECKPOINT_FUZZER}")
    message(FATAL_ERROR "CHECKPOINT_FUZZER must name an existing executable")
endif()
if(NOT DEFINED CHECKPOINT_WORK_DIR)
    message(FATAL_ERROR "CHECKPOINT_WORK_DIR is required")
endif()

file(REMOVE_RECURSE "${CHECKPOINT_WORK_DIR}")
file(MAKE_DIRECTORY "${CHECKPOINT_WORK_DIR}")

function(expect_clean)
    file(GLOB leftovers "${CHECKPOINT_WORK_DIR}/fuzz_core_app_ckpt_*")
    if(leftovers)
        message(FATAL_ERROR "checkpoint scratch directories remain: ${leftovers}")
    endif()
endfunction()

function(expect_reject)
    execute_process(COMMAND "${CHECKPOINT_FUZZER}" ${ARGV}
                    WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(result EQUAL 0)
        message(FATAL_ERROR "invalid arguments accepted: ${ARGV}")
    endif()
    if(NOT result EQUAL 2)
        message(FATAL_ERROR "invalid arguments did not exit 2: ${ARGV}: ${result}: ${err}")
    endif()
    expect_clean()
endfunction()

expect_reject("--structured")
expect_reject("--structured" "20")
expect_reject("--structured" "20" "41" "extra")
expect_reject("--structured" "0" "41")
expect_reject("--structured" "-1" "41")
expect_reject("--structured" "+1" "41")
expect_reject("--structured" " 1" "41")
expect_reject("--structured" "1x" "41")
expect_reject("--structured" "1000001" "41")
expect_reject("--structured" "999999999999999999999999" "41")
expect_reject("--structured" "10" "bad")
expect_reject("--structured" "10" "-1")
expect_reject("--structured" "10" "+1")
expect_reject("--structured" "10" " 1")
expect_reject("--structured" "10" "1x")
expect_reject("--structured" "10" "4294967295")
expect_reject("--structured" "10" "4294967296")
expect_reject("--structured" "10" "999999999999999999999999")
expect_reject("--structured" "10" "")
expect_reject("--unknown")

execute_process(COMMAND "${CHECKPOINT_FUZZER}" --structured 1 41
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE short_result OUTPUT_VARIABLE short_out ERROR_VARIABLE short_err)
if(NOT short_result EQUAL 1 OR NOT short_err MATCHES "structured needs ok, nofind, invalid and overload")
    message(FATAL_ERROR "valid short run did not reach the coverage gate: ${short_result}: ${short_out}${short_err}")
endif()
expect_clean()

execute_process(COMMAND "${CHECKPOINT_FUZZER}" --structured 1 4294967294
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE max_seed_result OUTPUT_VARIABLE max_seed_out ERROR_VARIABLE max_seed_err)
if(NOT max_seed_result EQUAL 1 OR NOT max_seed_err MATCHES "structured needs ok, nofind, invalid and overload")
    message(FATAL_ERROR "UINT_MAX-1 seed was not accepted by the parser: ${max_seed_result}: ${max_seed_out}${max_seed_err}")
endif()
expect_clean()

execute_process(COMMAND "${CHECKPOINT_FUZZER}" --structured 200 41
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE first_result OUTPUT_VARIABLE first ERROR_VARIABLE first_err)
expect_clean()
execute_process(COMMAND "${CHECKPOINT_FUZZER}" --structured 200 41
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE second_result OUTPUT_VARIABLE second ERROR_VARIABLE second_err)
expect_clean()
if(NOT first_result EQUAL 0 OR NOT second_result EQUAL 0 OR NOT first STREQUAL second)
    message(FATAL_ERROR "structured run is not successful and deterministic: ${first}${first_err}${second}${second_err}")
endif()
if(NOT first MATCHES "structured iterations=200 ok=[1-9][0-9]* nofind=[1-9][0-9]* invalid=[1-9][0-9]* overload=[1-9][0-9]* seed=41")
    message(FATAL_ERROR "structured output does not cover all four classes: ${first}")
endif()

execute_process(COMMAND "${CHECKPOINT_FUZZER}" 20 31
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE random_result OUTPUT_VARIABLE random_out ERROR_VARIABLE random_err)
if(NOT random_result EQUAL 0 OR NOT random_out MATCHES "iterations=20")
    message(FATAL_ERROR "ordinary random mode regressed: ${random_out}${random_err}")
endif()
expect_clean()

set(emitted_dir "${CHECKPOINT_WORK_DIR}/emitted-corpus")
file(MAKE_DIRECTORY "${emitted_dir}")
execute_process(COMMAND "${CHECKPOINT_FUZZER}" --emit-corpus "${emitted_dir}"
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE emit_result OUTPUT_VARIABLE emit_out ERROR_VARIABLE emit_err)
file(GLOB emitted_files "${emitted_dir}/*.core")
list(LENGTH emitted_files emitted_count)
if(NOT emit_result EQUAL 0 OR NOT emitted_count EQUAL 39)
    message(FATAL_ERROR "emit-corpus regressed: count=${emitted_count}: ${emit_out}${emit_err}")
endif()
execute_process(COMMAND "${CHECKPOINT_FUZZER}" --replay ${emitted_files}
                WORKING_DIRECTORY "${CHECKPOINT_WORK_DIR}"
                RESULT_VARIABLE replay_result OUTPUT_VARIABLE replay_out ERROR_VARIABLE replay_err)
if(NOT replay_result EQUAL 0 OR NOT replay_out MATCHES
   "replayed=39 ok=4 nofind=3 invalid=28 overload=4")
    message(FATAL_ERROR "replay of emitted corpus regressed: ${replay_out}${replay_err}")
endif()
expect_clean()

file(REMOVE_RECURSE "${CHECKPOINT_WORK_DIR}")
