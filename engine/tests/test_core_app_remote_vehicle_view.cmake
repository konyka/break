foreach(var CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO WORK_DIR TLS_CERT TLS_KEY PYTHON SUPERVISOR)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# Keep the short fixed-step server alive until the production remote drains.
if(NOT DEFINED REMOTE_VEHICLE_SUPERVISOR_TIMEOUT_MS)
    set(REMOTE_VEHICLE_SUPERVISOR_TIMEOUT_MS 120000)
endif()
if(NOT "${REMOTE_VEHICLE_SUPERVISOR_TIMEOUT_MS}" MATCHES "^[1-9][0-9]*$" OR
   REMOTE_VEHICLE_SUPERVISOR_TIMEOUT_MS GREATER 120000)
    message(FATAL_ERROR "REMOTE_VEHICLE_SUPERVISOR_TIMEOUT_MS must be 1..120000")
endif()
set(client_runner "${CORE_APP_RUNNER}")

function(run_remote_group name with_view out_trace)
    set(group_dir "${WORK_DIR}/${name}")
    file(MAKE_DIRECTORY "${group_dir}")
    set(server_args --world-replication --prediction --level-users)
    set(client_view 0)
    if(with_view)
        list(APPEND server_args --world-client-view
            --level-users-record "${group_dir}/users.log")
        set(client_view 1)
    endif()
    execute_process(
        COMMAND "${PYTHON}" "${SUPERVISOR}"
            --pid-prefix "${group_dir}/process"
            --timeout-ms "${REMOTE_VEHICLE_SUPERVISOR_TIMEOUT_MS}" --
            ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
            --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
            --trace "${group_dir}/server.trace"
            --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
            --psk-env CORE_APP_TEST_PSK --port-file "${group_dir}/server.port"
            --net-poll-ms 1 ${server_args}
        COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP} "-DCORE_APP_RUNNER=${client_runner}" -DPORT_FILE=${group_dir}/server.port
            -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${group_dir}/client.trace
            -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_LEVEL_USERS=1
            -DCLIENT_WORLD_CLIENT_VIEW=${client_view}
            -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 150)
    list(LENGTH results result_count)
    if(NOT result_count EQUAL 2)
        message(FATAL_ERROR "${name}: missing server/client results: ${results}\n${out}\n${err}")
    endif()
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    set(server_trace "")
    set(client_trace "")
    if(EXISTS "${group_dir}/server.trace")
        file(READ "${group_dir}/server.trace" server_trace)
    endif()
    if(EXISTS "${group_dir}/client.trace")
        file(READ "${group_dir}/client.trace" client_trace)
    endif()
    if(NOT "${server_rc}" STREQUAL "0" OR NOT "${client_rc}" STREQUAL "0")
        message(FATAL_ERROR "${name}: server=${server_rc} client=${client_rc}\n${out}\n${err}")
    endif()
    if(NOT server_trace MATCHES "event=network_prediction_stats opened=1 closed=1 batches=[1-9][0-9]* applied=[1-9][0-9]* rejected=0 apply_failed=0 ")
        message(FATAL_ERROR "${name}: the server did not merge remote prediction inputs\n${server_trace}")
    endif()
    if(NOT client_trace MATCHES "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=[0-9]+ applied=[1-9][0-9]* rebased=0 acks=[1-9][0-9]* need_full=0 errors=0 entities=10 ")
        message(FATAL_ERROR "${name}: the production remote did not apply the World\n${client_trace}")
    endif()
    if(with_view)
        if(NOT server_trace MATCHES "event=network_client_view_stats merged=[1-9][0-9]* rejected=0" OR
           NOT client_trace MATCHES " view_sent=[1-9][0-9]* ")
            message(FATAL_ERROR "view: no client view reached the server\n${server_trace}\n${client_trace}")
        endif()
        # The initial 0/0 full is now a valid +Z view. The scenario turns
        # away before the first enter, back to the target for the second,
        # and away again for the last; the rejection expectations stay exact.
        set(expected_kinds enter enter exit enter)
        set(expected_results 0 1 1 0)
    else()
        if(server_trace MATCHES "event=network_client_view " OR
           NOT client_trace MATCHES " view_sent=0 ")
            message(FATAL_ERROR "legacy: unexpected client view traffic\n${server_trace}\n${client_trace}")
        endif()
        set(expected_kinds enter exit enter exit)
        set(expected_results 1 1 1 1)
    endif()
    string(REGEX MATCHALL "COREAPPTRACE version=1 event=level_user_vehicle_(enter|exit) [^\n]*\n"
        events "${server_trace}")
    list(LENGTH events event_count)
    if(NOT event_count EQUAL 4)
        message(FATAL_ERROR "${name}: got ${event_count} vehicle events; traces in ${group_dir}")
    endif()
    foreach(index RANGE 3)
        list(GET events ${index} event)
        list(GET expected_kinds ${index} expected_kind)
        list(GET expected_results ${index} expected_result)
        string(STRIP "${event}" event_line)
        if(NOT event_line MATCHES "^COREAPPTRACE version=1 event=level_user_vehicle_${expected_kind} tick=[0-9]+ generation=1 slot=0 ok=${expected_result}$")
            message(FATAL_ERROR "${name}: event ${index} is '${event_line}', want ${expected_kind} ok=${expected_result}; traces in ${group_dir}")
        endif()
    endforeach()
    set(${out_trace} "${server_trace}" PARENT_SCOPE)
endfunction()

set(ENV{CORE_APP_TEST_PSK} "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
run_remote_group(legacy FALSE legacy_trace)
run_remote_group(view TRUE view_trace)
unset(ENV{CORE_APP_TEST_PSK})

set(record "${WORK_DIR}/view/users.log")
if(NOT EXISTS "${record}")
    message(FATAL_ERROR "view: the server wrote no level-users record")
endif()
file(STRINGS "${record}" record_lines)
list(LENGTH record_lines record_line_count)
if(record_line_count LESS 2)
    message(FATAL_ERROR "view: the level-users record has no data lines")
endif()
list(GET record_lines 0 record_header)
if(NOT record_header STREQUAL "core-app-level-users 1")
    message(FATAL_ERROR "view: unexpected record header '${record_header}'")
endif()
list(REMOVE_AT record_lines 0)
foreach(data_line IN LISTS record_lines)
    string(REGEX MATCHALL "[^ ]+" fields "${data_line}")
    list(LENGTH fields field_count)
    if(NOT field_count EQUAL 12)
        message(FATAL_ERROR "view: record line has ${field_count} fields, want 12: '${data_line}'")
    endif()
endforeach()

set(replay_dir "${WORK_DIR}/replay")
file(MAKE_DIRECTORY "${replay_dir}")
execute_process(
    COMMAND ${CORE_APP_RUNNER} "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
        --level-users-replay "${record}" --trace "${replay_dir}/server.trace"
    RESULT_VARIABLE replay_rc OUTPUT_VARIABLE replay_out ERROR_VARIABLE replay_err TIMEOUT 120)
set(replay_trace "")
if(EXISTS "${replay_dir}/server.trace")
    file(READ "${replay_dir}/server.trace" replay_trace)
endif()
if(NOT replay_rc EQUAL 0)
    message(FATAL_ERROR "replay: rc=${replay_rc}\n${replay_out}\n${replay_err}")
endif()
string(REGEX MATCHALL "COREAPPTRACE version=1 event=level_user_vehicle_(enter|exit) [^\n]*\n"
    network_events "${view_trace}")
string(REGEX MATCHALL "COREAPPTRACE version=1 event=level_user_vehicle_(enter|exit) [^\n]*\n"
    replay_events "${replay_trace}")
if(NOT "${network_events}" STREQUAL "${replay_events}")
    message(FATAL_ERROR "replay: complete event lines differ\nnetwork=${network_events}\nreplay=${replay_events}")
endif()
message(STATUS "remote vehicle view: legacy enter1/exit1/enter1/exit1; view enter0/enter1/exit1/enter0; 12-field record and exact replay")
