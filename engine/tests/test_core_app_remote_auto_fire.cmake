set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO BINDINGS WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")

function(run_production_group name automatic_fire)
    set(group_dir "${WORK_DIR}/${name}")
    file(MAKE_DIRECTORY "${group_dir}")
    file(WRITE "${group_dir}/fire.report" "ready\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP} -DASSET_DIR=${ASSET_DIR}
            -DSCENARIO=${SERVER_SCENARIO} -DTRACE_FILE=${group_dir}/server.trace
            -DPORT_FILE=${group_dir}/server.port -DTLS_CERT=${TLS_CERT} -DTLS_KEY=${TLS_KEY}
            -DFIRE_REPORT=${group_dir}/fire.report
            -DPRODUCTION_READY=${group_dir}/production.ready -DCOMBAT_PROJECTILE=0
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_server_launch.cmake
        COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP} -DPORT_FILE=${group_dir}/server.port
            -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${group_dir}/production.trace
            -DSERVER_READY_FILE=${group_dir}/production.ready
            -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_BINDINGS=${BINDINGS}
            -DCLIENT_AUTO_FIRE=${automatic_fire}
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
    list(LENGTH results result_count)
    if(NOT result_count EQUAL 2)
        message(FATAL_ERROR "${name}: missing pipeline results: ${results}\n${out}\n${err}")
    endif()
    list(GET results 0 server_rc)
    list(GET results 1 client_rc)
    set(server_trace "")
    set(production_trace "")
    if(EXISTS "${group_dir}/server.trace")
        file(READ "${group_dir}/server.trace" server_trace)
    endif()
    if(EXISTS "${group_dir}/production.trace")
        file(READ "${group_dir}/production.trace" production_trace)
    endif()
    set(${name}_server_rc "${server_rc}" PARENT_SCOPE)
    set(${name}_client_rc "${client_rc}" PARENT_SCOPE)
    set(${name}_server_trace "${server_trace}" PARENT_SCOPE)
    set(${name}_production_trace "${production_trace}" PARENT_SCOPE)
    set(${name}_out "${out}" PARENT_SCOPE)
    set(${name}_err "${err}" PARENT_SCOPE)
endfunction()

run_production_group(auto ON)
run_production_group(default OFF)

execute_process(
    COMMAND "${CORE_APP}" --network --connect 127.0.0.1:1 --world-replication
        --client-ca "${TLS_CERT}" --psk-env CORE_APP_TEST_PSK
        --trace "${WORK_DIR}/missing-scenario.trace" --auto-fire
    RESULT_VARIABLE missing_scenario_rc OUTPUT_VARIABLE missing_scenario_out
    ERROR_VARIABLE missing_scenario_err TIMEOUT 30)
execute_process(
    COMMAND "${CORE_APP}" --auto-fire
    RESULT_VARIABLE without_connect_rc OUTPUT_VARIABLE without_connect_out
    ERROR_VARIABLE without_connect_err TIMEOUT 30)
unset(ENV{CORE_APP_TEST_PSK})

foreach(name IN ITEMS auto default)
    if(NOT "${${name}_server_rc}" STREQUAL "0" OR NOT "${${name}_client_rc}" STREQUAL "0")
        message(FATAL_ERROR
            "${name}: server=${${name}_server_rc} client=${${name}_client_rc}\n"
            "${${name}_out}\n${${name}_err}\n${${name}_server_trace}\n"
            "${${name}_production_trace}")
    endif()
    if(EXISTS "${WORK_DIR}/${name}/server.port")
        message(FATAL_ERROR "${name}: server left its port file")
    endif()
endforeach()

function(check_production_group name expected_shots expected_repeats)
    set(trace "${${name}_production_trace}")
    set(server_trace "${${name}_server_trace}")
    string(REGEX MATCHALL "event=network_client_stats [^\n]*\n" stats_lines "${trace}")
    list(LENGTH stats_lines stats_count)
    if(stats_count EQUAL 0)
        message(FATAL_ERROR "${name}: missing final client stats\n${trace}")
    endif()
    list(GET stats_lines -1 stats)
    foreach(pair IN ITEMS
            "combat_shots=${expected_shots}"
            "combat_damage_events=${expected_shots}"
            "fire_edges=1"
            "fire_requests_sent=${expected_shots}"
            "fire_shot_acks=${expected_shots}"
            "fire_timeouts=0"
            "fire_pending=0"
            "fire_quit_requested=1")
        string(FIND "${stats}" " ${pair} " pair_at)
        if(pair_at LESS 0)
            message(FATAL_ERROR "${name}: stats lack ${pair}\n${stats}\n${trace}")
        endif()
    endforeach()
    if(NOT stats MATCHES
       "aspect_source_identity=[0-9]+ aspect_target_identity=[0-9]+ fire_repeats=${expected_repeats} fire_backpressure=0\n$")
        message(FATAL_ERROR
            "${name}: automatic-fire stats are missing, misplaced, or incorrect\n${stats}\n${trace}")
    endif()

    string(REGEX MATCHALL "event=network_client_combat kind=shot [^\n]*\n"
        shot_lines "${trace}")
    string(REGEX MATCHALL "event=network_client_combat kind=damage [^\n]*\n"
        damage_lines "${trace}")
    list(LENGTH shot_lines shot_count)
    list(LENGTH damage_lines damage_count)
    if(NOT shot_count EQUAL expected_shots OR NOT damage_count EQUAL expected_shots)
        message(FATAL_ERROR
            "${name}: BRCE SHOT=${shot_count} DAMAGE=${damage_count}, expected ${expected_shots} each\n${trace}")
    endif()

    string(REGEX MATCHALL "event=network_client_fire phase=send [^\n]*\n"
        send_lines "${trace}")
    list(LENGTH send_lines send_count)
    if(NOT send_count EQUAL expected_shots)
        message(FATAL_ERROR
            "${name}: fire sends=${send_count}, expected ${expected_shots}\n${trace}")
    endif()
    set(previous_view_tick 0)
    foreach(sequence RANGE 1 ${expected_shots})
        math(EXPR send_index "${sequence}-1")
        list(GET send_lines ${send_index} send_line)
        string(REGEX MATCH "phase=send sequence=([0-9]+) level=1 view_tick=([0-9]+) "
            send_match "${send_line}")
        if("${send_match}" STREQUAL "")
            message(FATAL_ERROR "${name}: malformed fire send\n${send_line}\n${trace}")
        endif()
        set(actual_sequence "${CMAKE_MATCH_1}")
        set(view_tick "${CMAKE_MATCH_2}")
        if(NOT actual_sequence EQUAL sequence)
            message(FATAL_ERROR
                "${name}: send sequence=${actual_sequence}, expected ${sequence}\n${trace}")
        endif()
        if(view_tick LESS previous_view_tick)
            message(FATAL_ERROR
                "${name}: view_tick=${view_tick} moves backwards after ${previous_view_tick}\n${trace}")
        endif()
        set(previous_view_tick "${view_tick}")
    endforeach()

    math(EXPR expected_events "${expected_shots}*2")
    set(expected_server_stats
        "event=network_combat_stats accepted=${expected_shots} rejected=0 duplicates=0 events_sent=${expected_events} send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=0 projectile_impacts=0 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=0 projectile_send_failed=0")
    string(FIND "${server_trace}" "${expected_server_stats}" server_stats_at)
    if(server_stats_at LESS 0)
        message(FATAL_ERROR "${name}: incorrect authoritative hitscan stats\n${server_trace}")
    endif()
    message(STATUS
        "${name}: shots=${expected_shots} edges=1 repeats=${expected_repeats} requests=ACK=${expected_shots} pending=0 backpressure=0")
endfunction()

check_production_group(auto 5 4)
check_production_group(default 1 0)

if(NOT missing_scenario_rc EQUAL 2 OR
   NOT missing_scenario_err MATCHES "--auto-fire requires --scenario")
    message(FATAL_ERROR
        "auto-fire without scenario: rc=${missing_scenario_rc}\n${missing_scenario_out}\n${missing_scenario_err}")
endif()
if(NOT without_connect_rc EQUAL 2 OR
   NOT without_connect_err MATCHES "client options require --connect")
    message(FATAL_ERROR
        "auto-fire without connect: rc=${without_connect_rc}\n${without_connect_out}\n${without_connect_err}")
endif()
message(STATUS "core_app automatic-fire production CLI and five-shot/default loopback passed")
