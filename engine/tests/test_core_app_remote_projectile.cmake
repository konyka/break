set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP REMOTE_PEER WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/projectile.port"
            "${TLS_CERT}" "${TLS_KEY}" projectile
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/projectile.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-projectile.trace
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(trace "")
if(EXISTS "${WORK_DIR}/production-projectile.trace")
    file(READ "${WORK_DIR}/production-projectile.trace" trace)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "projectile: peer=${peer_rc} client=${client_rc}\n${out}\n${err}\n${trace}")
endif()
if(EXISTS "${WORK_DIR}/projectile.port")
    message(FATAL_ERROR "projectile: peer left its port file")
endif()
set(expected_events
    "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1"
    "event=network_client_projectile kind=retire event_id=2 projectile=1 level=1 active=0"
    "event=network_client_projectile_rebaseline level=2 active=0"
    "event=network_client_projectile kind=spawn event_id=3 projectile=1 level=2 active=1"
    "event=network_client_projectile kind=retire event_id=4 projectile=1 level=2 active=0")
set(previous_event -1)
foreach(expected_event IN LISTS expected_events)
    string(FIND "${trace}" "${expected_event}" event_at)
    if(event_at LESS 0 OR event_at LESS_EQUAL previous_event)
        message(FATAL_ERROR
            "projectile: missing or out-of-order event: ${expected_event}\n${trace}")
    endif()
    set(previous_event "${event_at}")
endforeach()
set(expected_stats_pattern
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1")
string(REGEX MATCH "${expected_stats_pattern}" matched_stats "${trace}")
if("${matched_stats}" STREQUAL "")
    message(FATAL_ERROR "projectile: incorrect final stats\n${trace}")
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/projectile_before_snapshot.port"
            "${TLS_CERT}" "${TLS_KEY}" projectile_before_snapshot
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/projectile_before_snapshot.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-projectile-before-snapshot.trace
            -DEXPECTED_RC=2
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE early_results OUTPUT_VARIABLE early_out ERROR_VARIABLE early_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET early_results 0 early_peer_rc)
list(GET early_results 1 early_client_rc)
set(early_trace "")
if(EXISTS "${WORK_DIR}/production-projectile-before-snapshot.trace")
    file(READ "${WORK_DIR}/production-projectile-before-snapshot.trace" early_trace)
endif()
if(NOT early_peer_rc EQUAL 0 OR NOT early_client_rc EQUAL 0)
    message(FATAL_ERROR
        "projectile_before_snapshot: peer=${early_peer_rc} launcher=${early_client_rc}\n"
        "${early_out}\n${early_err}\n${early_trace}")
endif()
if(EXISTS "${WORK_DIR}/projectile_before_snapshot.port")
    message(FATAL_ERROR "projectile_before_snapshot: peer left its port file")
endif()
set(expected_early_stats
    "event=network_client_stats session=1 level=0 snapshot=0 tick=0 applied=0 rebased=0 acks=0 need_full=0 errors=1 entities=0 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0")
string(FIND "${early_trace}" "${expected_early_stats}" early_stats_at)
if(early_stats_at LESS 0)
    message(FATAL_ERROR
        "projectile_before_snapshot: BRPJ before CSNP was not rejected cleanly\n${early_trace}")
endif()
message(STATUS "production core_app projectile receive, rebaseline, and early rejection passed")
