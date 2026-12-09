foreach(var CORE_APP REMOTE_CLIENT ASSET_DIR SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
if(NOT DEFINED OPENSSL_EXECUTABLE OR "${OPENSSL_EXECUTABLE}" STREQUAL "")
    find_program(REMOTE_OPENSSL NAMES openssl REQUIRED)
else()
    set(REMOTE_OPENSSL "${OPENSSL_EXECUTABLE}")
endif()
if(NOT MODE STREQUAL "auth")
    message(FATAL_ERROR "unknown MODE=${MODE}")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

execute_process(
    COMMAND "${REMOTE_CLIENT}" --self-test "${WORK_DIR}/self-test.report"
    RESULT_VARIABLE self_test_rc OUTPUT_VARIABLE self_test_out ERROR_VARIABLE self_test_err
    TIMEOUT 30)
if(NOT self_test_rc EQUAL 0)
    file(READ "${WORK_DIR}/self-test.report" self_test_report)
    message(FATAL_ERROR "remote self-test failed:\n${self_test_report}\n${self_test_err}")
endif()

execute_process(
    COMMAND "${REMOTE_OPENSSL}" req -x509 -newkey rsa:2048 -nodes -days 1
        -subj "/CN=BreakRemoteWrongCA"
        -keyout "${WORK_DIR}/wrong-ca.key" -out "${WORK_DIR}/wrong-ca.pem"
    RESULT_VARIABLE wrong_ca_rc OUTPUT_QUIET ERROR_VARIABLE wrong_ca_err TIMEOUT 30)
if(NOT wrong_ca_rc EQUAL 0)
    message(FATAL_ERROR "could not create the independent wrong CA using ${REMOTE_OPENSSL}: ${wrong_ca_rc}: ${wrong_ca_err}")
endif()

set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(bad_psk  "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff")

function(run_auth_case name ca_file server_psk client_psk expected_client_rc)
    set(ENV{CORE_APP_TEST_PSK} "${server_psk}")
    execute_process(
        COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
            --trace "${WORK_DIR}/${name}.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/${name}.port"
            --net-poll-ms 1
        COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${client_psk}"
            "${REMOTE_CLIENT}" "${WORK_DIR}/${name}.port" "${WORK_DIR}/${name}.report"
            auth --ca "${ca_file}"
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    set(report "")
    if(EXISTS "${WORK_DIR}/${name}.report")
        file(READ "${WORK_DIR}/${name}.report" report)
    endif()
    if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL expected_client_rc)
        message(FATAL_ERROR
            "${name}: server=${server_rc}, client=${client_rc}, expected=${expected_client_rc}\n"
            "${report}\n${err}")
    endif()
    if(expected_client_rc EQUAL 0)
        if(NOT report MATCHES "remote_auth result=0 welcomes=1 session=[1-9][0-9]* protocol_errors=0 applied_packets=0")
            message(FATAL_ERROR "${name}: successful authentication was not observed:\n${report}")
        endif()
    else()
        if(report MATCHES "remote_auth result=0 " OR
           NOT report MATCHES "welcomes=0" OR NOT report MATCHES "applied_packets=0")
            message(FATAL_ERROR "${name}: failed authentication changed remote state:\n${report}")
        endif()
    endif()
    if(EXISTS "${WORK_DIR}/${name}.port")
        message(FATAL_ERROR "${name}: server left its port file")
    endif()
endfunction()

run_auth_case(valid "${TLS_CERT}" "${good_psk}" "${good_psk}" 0)
run_auth_case(wrong_ca "${WORK_DIR}/wrong-ca.pem" "${good_psk}" "${good_psk}" 1)
run_auth_case(wrong_psk "${TLS_CERT}" "${good_psk}" "${bad_psk}" 1)
message(STATUS "core_app_remote self-test, TLS CA, AUTH-v2 and negative paths passed")
