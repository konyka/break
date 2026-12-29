# Production core_app --prediction --level-users --world-client-view server
# and production core_app --connect --level-users --world-client-view client.
# The client's scenario moves the mouse, so its rotate_yaw and rotate_pitch
# integrate into a view yaw and pitch that it writes into its own prediction
# slot (components 19 and 20) and sends as a BRWD full. The server's
# authority merge takes those values (it granted the connection only its own
# slot) and publishes them in the authoritative World.
foreach(var CORE_APP REMOTE_CLIENT ASSET_DIR SERVER_SCENARIO SCENARIO WORK_DIR TLS_CERT TLS_KEY EXPECTED_YAW EXPECTED_PITCH)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
execute_process(
    COMMAND "${REMOTE_CLIENT}" --client-view-self-test
    RESULT_VARIABLE self_test_rc OUTPUT_VARIABLE self_test_out ERROR_VARIABLE self_test_err)
if(NOT self_test_rc EQUAL 0)
    message(FATAL_ERROR "client view send-boundary self-test failed\n${self_test_out}${self_test_err}")
endif()
set(ENV{CORE_APP_TEST_PSK} "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
if(DUAL)
    foreach(var PYTHON SUPERVISOR)
        if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
            message(FATAL_ERROR "${var} is required for dual client view")
        endif()
    endforeach()
    set(EXPECTED_YAW_B 31260)
    set(EXPECTED_PITCH_B -1563)
    set(DIRECTION_A "0.272432,0.295235,0.915760")
    set(DIRECTION_B "0.142460,-0.149291,-0.978477")
    file(READ "${SERVER_SCENARIO}" dual_server_scenario)
    set(resident_server_scenario "${dual_server_scenario}")
    string(REPLACE "1500 quit\n" "" resident_server_scenario "${dual_server_scenario}")
    if("${resident_server_scenario}" STREQUAL "${dual_server_scenario}")
        message(FATAL_ERROR "dual client view: SERVER_SCENARIO has no exact '1500 quit\\n' line")
    endif()
    string(APPEND resident_server_scenario "1048576 quit\n")
    set(dual_server_scenario "${WORK_DIR}/server-resident.scenario")
    file(WRITE "${dual_server_scenario}" "${resident_server_scenario}")
    file(WRITE "${WORK_DIR}/client-a.scenario"
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
        "100 mouse-move 40 0\n120 mouse-move 0 -2\n300 quit\n")
    file(WRITE "${WORK_DIR}/client-b.scenario"
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
        "100 mouse-move -20 0\n120 mouse-move 0 1\n300 quit\n")
    execute_process(
        COMMAND "${PYTHON}" "${SUPERVISOR}"
            --pid-prefix "${WORK_DIR}/process"
            --timeout-ms 120000 --stop-file "${WORK_DIR}/server.stop" --
            "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${dual_server_scenario}"
            --trace "${WORK_DIR}/server.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
            --net-poll-ms 1 --world-replication --prediction --level-users --world-client-view
        COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
            -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
            -DCLIENT_SCENARIO=${WORK_DIR}/client-a.scenario
            -DCLIENT_LEVEL_USERS=1 -DCLIENT_WORLD_CLIENT_VIEW=1
            -DCLIENT_DONE_FILE=${WORK_DIR}/client-a.done
            -DPEER_DONE_FILE=${WORK_DIR}/client-b.done
            -DSTOP_FILE=${WORK_DIR}/server.stop
            -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
        COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
            -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production-b.trace
            -DCLIENT_SCENARIO=${WORK_DIR}/client-b.scenario
            -DCLIENT_LEVEL_USERS=1 -DCLIENT_WORLD_CLIENT_VIEW=1
            -DCLIENT_DONE_FILE=${WORK_DIR}/client-b.done
            -DPEER_DONE_FILE=${WORK_DIR}/client-a.done
            -DSTOP_FILE=${WORK_DIR}/server.stop
            -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
    unset(ENV{CORE_APP_TEST_PSK})
    list(LENGTH results result_count)
    if(NOT result_count EQUAL 3)
        message(FATAL_ERROR "dual client view: missing results: ${results}\n${out}\n${err}")
    endif()
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    list(GET results 2 client_b_rc)
    set(server_trace "")
    set(production_trace "")
    set(production_b_trace "")
    set(process_status "")
    foreach(pair server:server production:production production-b:production_b)
        string(REPLACE ":" ";" pair "${pair}")
        list(GET pair 0 file_stem)
        list(GET pair 1 variable)
        if(EXISTS "${WORK_DIR}/${file_stem}.trace")
            file(READ "${WORK_DIR}/${file_stem}.trace" ${variable}_trace)
        endif()
    endforeach()
    if(EXISTS "${WORK_DIR}/process.status")
        file(READ "${WORK_DIR}/process.status" process_status)
    endif()
    if(NOT "${server_rc}" STREQUAL "0" OR NOT "${client_rc}" STREQUAL "0" OR
       NOT "${client_b_rc}" STREQUAL "0")
        message(FATAL_ERROR "dual client view: server=${server_rc} a=${client_rc} b=${client_b_rc}\nstatus=${process_status}\n${out}\n${err}")
    endif()
    if(NOT process_status MATCHES "\"reason\": \"requested\"" OR
       NOT process_status MATCHES "\"reaped\": true")
        message(FATAL_ERROR "dual client view: server was not requested and reaped: '${process_status}'")
    endif()
    string(REGEX MATCH "event=network_client_stats [^\n]* applied=([1-9][0-9]*)[^\n]*errors=0 [^\n]* view_sent=([1-9][0-9]*) view_yaw=${EXPECTED_YAW} view_pitch=${EXPECTED_PITCH}"
        client_a "${production_trace}")
    set(client_a_applied "${CMAKE_MATCH_1}")
    set(client_a_sent "${CMAKE_MATCH_2}")
    string(REGEX MATCH "event=network_client_stats [^\n]* applied=([1-9][0-9]*)[^\n]*errors=0 [^\n]* view_sent=([1-9][0-9]*) view_yaw=${EXPECTED_YAW_B} view_pitch=${EXPECTED_PITCH_B}"
        client_b "${production_b_trace}")
    set(client_b_applied "${CMAKE_MATCH_1}")
    set(client_b_sent "${CMAKE_MATCH_2}")
    if(client_a STREQUAL "" OR client_b STREQUAL "")
        message(FATAL_ERROR "dual client view: a client did not send its own direction\nA:\n${production_trace}\nB:\n${production_b_trace}")
    endif()
    if(NOT client_a_applied STREQUAL client_a_sent OR
       NOT client_b_applied STREQUAL client_b_sent)
        message(FATAL_ERROR "dual client view: applied/view_sent differ: A=${client_a_applied}/${client_a_sent} B=${client_b_applied}/${client_b_sent}")
    endif()
    set(final_a_slot -1)
    set(final_b_slot -1)
    foreach(slot 0 1)
        string(REGEX MATCH
            "event=network_authoritative_view slot=${slot} session=[0-9]+ level=1 yaw=0 pitch=0 direction=0.000000,0.000000,1.000000"
            initial_zero "${server_trace}")
        if(initial_zero STREQUAL "")
            message(FATAL_ERROR "dual client view: slot ${slot} never published initial +Z\n${server_trace}")
        endif()
        string(REGEX MATCHALL
            "event=network_authoritative_view slot=${slot} session=[0-9]+ level=1 yaw=[0-9]+ pitch=-?[0-9]+ direction=-?[0-9]+\\.[0-9]+,-?[0-9]+\\.[0-9]+,-?[0-9]+\\.[0-9]+"
            slot_views "${server_trace}")
        list(LENGTH slot_views slot_view_count)
        if(slot_view_count LESS 2)
            message(FATAL_ERROR "dual client view: slot ${slot} has no final merged view")
        endif()
        list(GET slot_views -1 final_view)
        set(final_a "event=network_authoritative_view slot=${slot} session=[0-9]+ level=1 yaw=${EXPECTED_YAW} pitch=${EXPECTED_PITCH} direction=${DIRECTION_A}")
        set(final_b "event=network_authoritative_view slot=${slot} session=[0-9]+ level=1 yaw=${EXPECTED_YAW_B} pitch=${EXPECTED_PITCH_B} direction=${DIRECTION_B}")
        if(final_view MATCHES "${final_a}")
            if(NOT final_a_slot EQUAL -1)
                message(FATAL_ERROR "dual client view: both slots contain client A's final direction")
            endif()
            set(final_a_slot "${slot}")
        elseif(final_view MATCHES "${final_b}")
            if(NOT final_b_slot EQUAL -1)
                message(FATAL_ERROR "dual client view: both slots contain client B's final direction")
            endif()
            set(final_b_slot "${slot}")
        else()
            message(FATAL_ERROR "dual client view: slot ${slot} has wrong final direction: '${final_view}'")
        endif()
    endforeach()
    if(final_a_slot LESS 0 OR final_b_slot LESS 0 OR final_a_slot EQUAL final_b_slot)
        message(FATAL_ERROR "dual client view: slots contaminated or incomplete: A=${final_a_slot} B=${final_b_slot}")
    endif()
    message(STATUS "dual production client view: shared PSK, initial +Z and distinct final directions passed")
    return()
endif()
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
string(REGEX MATCH "event=network_client_stats [^\n]* applied=([1-9][0-9]*)[^\n]*errors=0 [^\n]* view_sent=([1-9][0-9]*) view_yaw=([0-9]+) view_pitch=(-?[0-9]+)"
    client_view "${production_trace}")
if(client_view STREQUAL "")
    message(FATAL_ERROR "client view: the client sent no view\n${production_trace}")
endif()
set(applied "${CMAKE_MATCH_1}")
set(view_sent "${CMAKE_MATCH_2}")
set(view_yaw "${CMAKE_MATCH_3}")
set(view_pitch "${CMAKE_MATCH_4}")
if(NOT applied STREQUAL view_sent)
    message(FATAL_ERROR "client view: applied=${applied}, view_sent=${view_sent}; every presented World must send at most one full and unchanged values must not suppress it")
endif()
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
list(GET authoritative_views 0 initial_authoritative_view)
set(want_initial "event=network_authoritative_view slot=0 session=1 level=1 yaw=0 pitch=0 direction=0.000000,0.000000,1.000000")
if(NOT initial_authoritative_view STREQUAL "${want_initial}")
    message(FATAL_ERROR "client view: initial zero view was not merged as +Z: '${initial_authoritative_view}'")
endif()
list(GET authoritative_views -1 authoritative_view)
set(want_authoritative "event=network_authoritative_view slot=0 session=1 level=1 yaw=4294904776 pitch=3126 direction=0.272432,0.295235,0.915760")
if(NOT authoritative_view STREQUAL "${want_authoritative}")
    message(FATAL_ERROR "client view: want last '${want_authoritative}', got '${authoritative_view}'")
endif()
message(STATUS "production client view: sent=${view_sent} yaw=${view_yaw} pitch=${view_pitch} merged=${merged}")
