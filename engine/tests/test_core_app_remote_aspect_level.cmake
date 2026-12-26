set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP ASSET_DIR WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(WRITE "${WORK_DIR}/fire.report" "ready\n")
set(ENV{CORE_APP_TEST_PSK}
    "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DASSET_DIR=${ASSET_DIR}
        -DSCENARIO=${REMOTE_TEST_SOURCE_DIR}/data/core_app_aspect_level.scenario
        -DTRACE_FILE=${WORK_DIR}/server.trace -DPORT_FILE=${WORK_DIR}/server.port
        -DTLS_CERT=${TLS_CERT} -DTLS_KEY=${TLS_KEY}
        -DFIRE_REPORT=${WORK_DIR}/fire.report
        -DPRODUCTION_READY=${WORK_DIR}/production.ready -DASPECT_IDENTITY=1
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_server_launch.cmake
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DSERVER_READY_FILE=${WORK_DIR}/production.ready -DCLIENT_ASPECT_IDENTITY=ON
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
    message(FATAL_ERROR "aspect level: missing pipeline results: ${results}\n${out}\n${err}")
endif()
list(GET results 0 server_rc)
list(GET results 1 client_rc)
set(trace "")
if(EXISTS "${WORK_DIR}/production.trace")
    file(READ "${WORK_DIR}/production.trace" trace)
endif()
set(server_trace "")
if(EXISTS "${WORK_DIR}/server.trace")
    file(READ "${WORK_DIR}/server.trace" server_trace)
endif()
if(NOT server_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "aspect level: server=${server_rc} client=${client_rc}\n${out}\n${err}\n${trace}")
endif()
if(EXISTS "${WORK_DIR}/server.port")
    message(FATAL_ERROR "aspect level: server left its port file")
endif()

set(aspect_rebaseline_marker
    "event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0")
string(FIND "${trace}" "${aspect_rebaseline_marker}" aspect_rebaseline_at)
if(aspect_rebaseline_at LESS 0)
    message(FATAL_ERROR "aspect level: missing Aspect rebaseline marker\n${trace}")
endif()
string(FIND "${trace}" "event=network_client_rebaseline accepted=2" rebaseline_at)
if(rebaseline_at LESS 0)
    message(FATAL_ERROR "aspect level: missing snapshot rebaseline marker\n${trace}")
endif()

string(SUBSTRING "${trace}" 0 ${aspect_rebaseline_at} before_rebaseline)
set(aspect_event_pattern
    "event=network_client_aspect target=4294967298 epoch=[1-9][0-9]* sequence=[1-9][0-9]* health=-?[0-9]+ flags=[0-9]+ valid=[01] converged=[01]\n")
string(REGEX MATCHALL "${aspect_event_pattern}" before_aspects "${before_rebaseline}")
list(LENGTH before_aspects before_aspect_count)
if(before_aspect_count LESS 1)
    message(FATAL_ERROR "aspect level: missing pre-rebaseline target projection\n${trace}")
endif()
list(GET before_aspects -1 previous_aspect)
string(REGEX REPLACE ".*epoch=([0-9]+).*" "\\1" previous_epoch "${previous_aspect}")

string(LENGTH "${aspect_rebaseline_marker}" aspect_rebaseline_marker_length)
math(EXPR tail_at "${aspect_rebaseline_at}+${aspect_rebaseline_marker_length}")
string(SUBSTRING "${trace}" ${tail_at} -1 tail)
string(REGEX MATCHALL "${aspect_event_pattern}" tail_aspects "${tail}")
list(LENGTH tail_aspects tail_aspect_count)
if(tail_aspect_count LESS 1)
    message(FATAL_ERROR "aspect level: missing post-rebaseline target projection\n${trace}")
endif()
list(GET tail_aspects -1 last_aspect)
if(NOT last_aspect MATCHES
   "^event=network_client_aspect target=4294967298 epoch=[1-9][0-9]* sequence=[1-9][0-9]* health=100 flags=0 valid=1 converged=[01]\n$")
    message(FATAL_ERROR "aspect level: incorrect final post-rebaseline projection\n${trace}")
endif()
string(REGEX REPLACE ".*epoch=([0-9]+).*" "\\1" final_epoch "${last_aspect}")
if(NOT final_epoch GREATER previous_epoch)
    message(FATAL_ERROR
        "aspect level: epoch ${final_epoch} did not advance from ${previous_epoch}\n${trace}")
endif()
if(tail MATCHES "event=network_client_combat kind=(damage|shot)")
    message(FATAL_ERROR "aspect level: rebaseline tail contains combat damage or shot\n${trace}")
endif()

string(REGEX MATCH "event=network_client_stats [^\n]*\n" stats "${trace}")
if("${stats}" STREQUAL "")
    message(FATAL_ERROR "aspect level: missing final stats\n${trace}")
endif()
if(NOT stats MATCHES "^event=network_client_stats session=1 level=2 " OR
   NOT stats MATCHES " rebased=1 " OR
   NOT stats MATCHES " combat_shots=0 combat_damage_events=0 " OR
   NOT stats MATCHES " aspect_health=100 aspect_flags=0 aspect_health_valid=1 ")
    message(FATAL_ERROR "aspect level: incorrect final stats\n${trace}")
endif()
string(FIND "${stats}" "aspect_source_identity=1 aspect_target_identity=2" identity_stats_at)
if(identity_stats_at LESS 0)
    message(FATAL_ERROR "aspect level: incorrect learned identities\n${trace}")
endif()
string(REGEX MATCH "aspect_applied_packets=([0-9]+)" applied_match "${stats}")
if("${applied_match}" STREQUAL "")
    message(FATAL_ERROR "aspect level: missing applied packet count\n${trace}")
endif()
set(applied_packets "${CMAKE_MATCH_1}")
string(REGEX MATCH "aspect_drained_packets=([0-9]+)" drained_match "${stats}")
if("${drained_match}" STREQUAL "")
    message(FATAL_ERROR "aspect level: missing drained packet count\n${trace}")
endif()
set(drained_packets "${CMAKE_MATCH_1}")
if(NOT applied_packets GREATER 0 OR NOT applied_packets EQUAL drained_packets)
    message(FATAL_ERROR
        "aspect level: applied=${applied_packets} drained=${drained_packets}\n${trace}")
endif()
string(REGEX MATCH "aspect_record_epoch=([0-9]+)" record_epoch_match "${stats}")
if("${record_epoch_match}" STREQUAL "")
    message(FATAL_ERROR "aspect level: missing record epoch\n${trace}")
endif()
set(record_epoch "${CMAKE_MATCH_1}")
if(NOT record_epoch GREATER previous_epoch)
    message(FATAL_ERROR
        "aspect level: record epoch ${record_epoch} did not advance from ${previous_epoch}\n${trace}")
endif()
string(REGEX MATCHALL "event=network_aspect_stats [^\n]*\n"
    server_aspect_stats "${server_trace}")
list(LENGTH server_aspect_stats server_aspect_stats_count)
if(server_aspect_stats_count LESS 1)
    message(FATAL_ERROR "aspect level: missing server Aspect stats")
endif()
list(GET server_aspect_stats -1 final_server_aspect_stats)
if(NOT final_server_aspect_stats MATCHES " level_baselines=1\n$")
    message(FATAL_ERROR
        "aspect level: missing final server level_baselines=1\n${final_server_aspect_stats}")
endif()
message(STATUS "core_app production Aspect level rebaseline checks passed")
