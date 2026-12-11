foreach(var CORE_APP PORT_FILE CA_FILE TRACE_FILE)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
if(NOT DEFINED ENV{CORE_APP_TEST_PSK})
    message(FATAL_ERROR "CORE_APP_TEST_PSK is required")
endif()
if(NOT DEFINED EXPECTED_RC)
    set(EXPECTED_RC 0)
endif()

set(deadline 300)
set(port_poll_seconds 0.05)
if((DEFINED CLIENT_SCENARIO AND NOT "${CLIENT_SCENARIO}" STREQUAL "") OR
   (DEFINED CLIENT_BINDINGS AND NOT "${CLIENT_BINDINGS}" STREQUAL ""))
    set(deadline 15000)
    set(port_poll_seconds 0.001)
endif()
while(NOT EXISTS "${PORT_FILE}" AND deadline GREATER 0)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep "${port_poll_seconds}")
    math(EXPR deadline "${deadline}-1")
endwhile()
if(NOT EXISTS "${PORT_FILE}")
    message(FATAL_ERROR "server port timeout")
endif()
file(READ "${PORT_FILE}" port)
string(STRIP "${port}" port)
set(client_input_args)
if(DEFINED CLIENT_SCENARIO AND NOT "${CLIENT_SCENARIO}" STREQUAL "")
    list(APPEND client_input_args --scenario "${CLIENT_SCENARIO}")
endif()
if(DEFINED CLIENT_BINDINGS AND NOT "${CLIENT_BINDINGS}" STREQUAL "")
    list(APPEND client_input_args --input-bindings "${CLIENT_BINDINGS}")
endif()
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}"
        --network --connect "127.0.0.1:${port}"
        --world-replication --client-ca "${CA_FILE}" --psk-env CORE_APP_TEST_PSK
        --trace "${TRACE_FILE}" ${client_input_args}
    RESULT_VARIABLE client_rc OUTPUT_VARIABLE client_out ERROR_VARIABLE client_err
    TIMEOUT 60)
if(NOT client_rc EQUAL EXPECTED_RC)
    message(FATAL_ERROR
        "production remote core_app: rc=${client_rc} expected=${EXPECTED_RC}\n${client_out}\n${client_err}")
endif()
message(STATUS "production core_app remote exited with expected rc=${client_rc}")
