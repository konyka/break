# Production core_app --prediction --level-users --world-client-view server
# and production core_app --connect --level-users --world-client-view client.
# The client's scenario moves the mouse, so its rotate_yaw and rotate_pitch
# integrate into a view yaw and pitch that it writes into its own prediction
# slot (components 19 and 20) and sends as a BRWD full. The server's
# authority merge takes those values (it granted the connection only its own
# slot) and publishes them in the authoritative World.
foreach(var CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO WORK_DIR TLS_CERT TLS_KEY EXPECTED_YAW EXPECTED_PITCH)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(ENV{CORE_APP_TEST_PSK} "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --prediction --level-users --world-client-view
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_LEVEL_USERS=1 -DCLIENT_WORLD_CLIENT_VIEW=1
        -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 server_rc)
list(GET results 1 client_rc)
set(server_trace "")
set(production_trace "")
if(EXISTS "${WORK_DIR}/server.trace")
    file(READ "${WORK_DIR}/server.trace" server_trace)
endif()
if(EXISTS "${WORK_DIR}/production.trace")
    file(READ "${WORK_DIR}/production.trace" production_trace)
endif()
if(NOT "${server_rc}" STREQUAL "0" OR NOT "${client_rc}" STREQUAL "0")
    message(FATAL_ERROR "client view: server=${server_rc} client=${client_rc}\n${out}\n${err}")
endif()
# The scenario moves the mouse 40 to the right once: the reference rotateyaw
# turns by -40 * 0.00333 * 45 = -5.994 radians, round(-5.994 / 2pi * 65536)
# = -62520 in 1/65536 turns, EXPECTED_YAW = 4294904776 as a u32. At frame 120
# it moves the mouse 2 up: the reference rotatepitch looks up by
# 2 * 0.00333 * 45 = 0.2997 radians, round(0.2997 / 2pi * 65536) = 3126 in
# component 20 (EXPECTED_PITCH).
string(REGEX MATCH "errors=0 [^\n]* view_sent=([1-9][0-9]*) view_yaw=([0-9]+) view_pitch=(-?[0-9]+)"
    client_view "${production_trace}")
if(client_view STREQUAL "")
    message(FATAL_ERROR "client view: the client sent no view\n${production_trace}")
endif()
set(view_sent "${CMAKE_MATCH_1}")
set(view_yaw "${CMAKE_MATCH_2}")
set(view_pitch "${CMAKE_MATCH_3}")
if(NOT view_yaw STREQUAL "${EXPECTED_YAW}")
    message(FATAL_ERROR "client view: yaw ${view_yaw}, want ${EXPECTED_YAW}")
endif()
if(NOT view_pitch STREQUAL "${EXPECTED_PITCH}")
    message(FATAL_ERROR "client view: pitch ${view_pitch}, want ${EXPECTED_PITCH}")
endif()
string(REGEX MATCH "event=network_client_view_stats merged=([1-9][0-9]*) rejected=0"
    server_view "${server_trace}")
if(server_view STREQUAL "")
    message(FATAL_ERROR "client view: the server merged no view\n${server_trace}")
endif()
set(merged "${CMAKE_MATCH_1}")
# The value must land in the client's own slot, the only one it may write.
# The production client is the only connection, so it holds slot 0.
string(REGEX MATCHALL "event=network_client_view slot=[0-9]+ yaw=[0-9]+ pitch=-?[0-9]+"
    landed "${server_trace}")
set(want "event=network_client_view slot=0 yaw=${EXPECTED_YAW} pitch=${EXPECTED_PITCH}")
if(NOT landed STREQUAL "${want}")
    message(FATAL_ERROR "client view: want only '${want}', got '${landed}'")
endif()
string(REGEX MATCHALL "event=network_authoritative_view slot=[0-9]+ session=[0-9]+ level=[0-9]+ yaw=[0-9]+ pitch=-?[0-9]+ direction=-?[0-9]+\\.[0-9]+,-?[0-9]+\\.[0-9]+,-?[0-9]+\\.[0-9]+"
    authoritative_views "${server_trace}")
if(authoritative_views STREQUAL "")
    message(FATAL_ERROR "client view: the server emitted no authoritative view\n${server_trace}")
endif()
list(GET authoritative_views -1 authoritative_view)
set(want_authoritative "event=network_authoritative_view slot=0 session=1 level=1 yaw=4294904776 pitch=3126 direction=0.272432,0.295235,0.915760")
if(NOT authoritative_view STREQUAL "${want_authoritative}")
    message(FATAL_ERROR "client view: want last '${want_authoritative}', got '${authoritative_view}'")
endif()
message(STATUS "production client view: sent=${view_sent} yaw=${view_yaw} pitch=${view_pitch} merged=${merged}")
