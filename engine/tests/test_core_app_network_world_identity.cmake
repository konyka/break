foreach(var CORE_APP NET_CLIENT ASSET_DIR SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
if(NOT DEFINED RELIABLE)
    set(RELIABLE 0)
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(ENV{CORE_APP_TEST_PSK}
    "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
file(WRITE "${WORK_DIR}/server.keyring"
    "# core_app world identity test keyring\n"
    "636f726561707031 $ENV{CORE_APP_TEST_PSK}\n"
    "6465766963653032 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\n")

set(identity_args --world-replication --world-identity --prediction
    --prediction-interest-radius 5)
if(RELIABLE)
    list(APPEND identity_args --world-reliable)
    set(client_mode world-reliable-identity)
else()
    set(client_mode world-identity)
endif()
set(poll_ms 16)
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --assets "${ASSET_DIR}"
        --fixed-step --scenario "${SCENARIO}" --trace "${WORK_DIR}/network.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --keyring-file "${WORK_DIR}/server.keyring" --port-file "${WORK_DIR}/server.port"
        --net-poll-ms ${poll_ms} ${identity_args}
    COMMAND "${NET_CLIENT}" "${WORK_DIR}/server.port" "${WORK_DIR}/client.report"
        ${client_mode} --trace "${WORK_DIR}/peer.trace"
    RESULTS_VARIABLE results
    OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})

set(report "")
if(EXISTS "${WORK_DIR}/client.report")
    file(READ "${WORK_DIR}/client.report" report)
endif()
list(GET results 0 server_rc)
list(GET results 1 client_rc)
if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "world identity loopback failed: server=${server_rc} client=${client_rc}\n${report}\n${err}")
endif()
if(EXISTS "${WORK_DIR}/server.port")
    message(FATAL_ERROR "the server left its port file after a clean exit")
endif()
foreach(expected IN ITEMS
        "hidden=1" "rebind=1" "wrong_hash=1" "recovered=1" "independent=1"
        "b_need_full=0" "client failures=0")
    if(NOT report MATCHES "${expected}")
        message(FATAL_ERROR "world identity assertion ${expected} is missing:\n${report}")
    endif()
endforeach()
if(RELIABLE)
    file(READ "${WORK_DIR}/network.trace" identity_trace)
    if(NOT identity_trace MATCHES "reliable_evictions=[1-9][0-9]*")
        message(FATAL_ERROR "reliable identity run produced no real reader eviction")
    endif()
endif()
message(STATUS "core_app BRWD/v2 production identity loopback passed (reliable=${RELIABLE})")
