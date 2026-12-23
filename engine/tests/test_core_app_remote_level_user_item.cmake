foreach(var CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO WORK_DIR TLS_CERT TLS_KEY)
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
        --net-poll-ms 1 --world-replication --prediction --level-users
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_LEVEL_USERS=1
        -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
    message(FATAL_ERROR "level user item: missing results: ${results}\n${out}\n${err}")
endif()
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
    message(FATAL_ERROR "level user item: server=${server_rc} client=${client_rc}\n${out}\n${err}")
endif()
string(REGEX MATCHALL
    "event=level_user_item tick=[0-9]+ generation=1 slot=0 entity=[0-9]+ entity_generation=[0-9]+ item=1 count=1"
    items "${server_trace}")
list(LENGTH items item_count)
if(NOT item_count EQUAL 1)
    message(FATAL_ERROR "level user item: expected one authoritative remote item, got ${item_count}\n${server_trace}")
endif()
string(REGEX MATCH "event=level_user_flow kind=post tick=[0-9]+ generation=1 slot=0 key=1001 status=0"
    remote_post "${server_trace}")
if(remote_post STREQUAL "")
    message(FATAL_ERROR "level user item: missing remote Flow post\n${server_trace}")
endif()
string(REGEX MATCHALL "event=item generation=" local_items "${server_trace}")
list(LENGTH local_items local_item_count)
if(NOT local_item_count EQUAL 0)
    message(FATAL_ERROR "level user item: remote user changed the local inventory: ${local_items}")
endif()
string(REGEX MATCH
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=[0-9]+ applied=[1-9][0-9]* rebased=0 acks=[1-9][0-9]* need_full=0 errors=0 "
    client_world "${production_trace}")
if(client_world STREQUAL "")
    message(FATAL_ERROR "level user item: client did not apply the level-user World\n${production_trace}")
endif()
string(REGEX MATCH
    "fire_quit_requested=1 move_last_tick=([1-9][0-9]*) .*move_acked_tick=([1-9][0-9]*) "
    client_move "${production_trace}")
if(client_move STREQUAL "")
    message(FATAL_ERROR "level user item: no drained movement inputs\n${production_trace}")
endif()
set(last_tick "${CMAKE_MATCH_1}")
set(acked_tick "${CMAKE_MATCH_2}")
if(NOT acked_tick EQUAL last_tick)
    message(FATAL_ERROR "level user item: drained ${acked_tick} of ${last_tick} inputs")
endif()
string(REGEX MATCH
    "event=network_prediction_stats opened=1 closed=1 batches=[1-9][0-9]* applied=[1-9][0-9]* rejected=0 apply_failed=0 "
    server_prediction "${server_trace}")
if(server_prediction STREQUAL "")
    message(FATAL_ERROR "level user item: server refused or failed movement batches\n${server_trace}")
endif()
message(STATUS "production level-user item: one authoritative remote item, drained=${acked_tick}")
