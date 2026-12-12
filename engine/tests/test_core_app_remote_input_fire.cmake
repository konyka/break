set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
if(DEFINED PEER_MODE AND NOT "${PEER_MODE}" STREQUAL "")
    foreach(var REMOTE_PEER REMOTE_CLIENT SCENARIO BINDINGS WORK_DIR TLS_CERT TLS_KEY)
        if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
            message(FATAL_ERROR "${var} is required")
        endif()
    endforeach()
    if(NOT PEER_MODE MATCHES "^fire(_reload|_timeout|_eof|_trace_sent|_stale|_zero_frame)?$")
        message(FATAL_ERROR "unknown PEER_MODE=${PEER_MODE}")
    endif()
    file(REMOVE_RECURSE "${WORK_DIR}")
    file(MAKE_DIRECTORY "${WORK_DIR}")
    set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${REMOTE_PEER}" "${WORK_DIR}/peer.port" "${TLS_CERT}" "${TLS_KEY}"
                "${PEER_MODE}"
        COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/peer.port" "${WORK_DIR}/peer.report"
                "${PEER_MODE}" --ca "${TLS_CERT}" --scenario "${SCENARIO}"
                --input-bindings "${BINDINGS}"
        RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 60)
    unset(ENV{CORE_APP_TEST_PSK})
    list(LENGTH results result_count)
    if(NOT result_count EQUAL 2)
        message(FATAL_ERROR "canonical ${PEER_MODE}: missing results: ${results}\n${out}\n${err}")
    endif()
    list(GET results 0 peer_rc)
    list(GET results 1 client_rc)
    set(report "")
    if(EXISTS "${WORK_DIR}/peer.report")
        file(READ "${WORK_DIR}/peer.report" report)
    endif()
    if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
        message(FATAL_ERROR
            "canonical ${PEER_MODE}: peer=${peer_rc} client=${client_rc}\n${report}\n${out}\n${err}")
    endif()
    if(EXISTS "${WORK_DIR}/peer.port")
        message(FATAL_ERROR "canonical ${PEER_MODE}: peer left its port file")
    endif()
    if(PEER_MODE MATCHES "^fire_(trace_sent|stale|zero_frame)$")
        if(PEER_MODE STREQUAL "fire_trace_sent")
            set(result_pattern "8")
            set(snapshots 1)
            set(errors 0)
        elseif(PEER_MODE STREQUAL "fire_stale")
            set(result_pattern "6")
            set(snapshots 2)
            set(errors 1)
        else()
            set(result_pattern "1")
            set(snapshots 2)
            set(errors 1)
        endif()
        set(expected_report
            "remote_fire mode=${PEER_MODE} result=${result_pattern} welcomes=1 snapshots=${snapshots} level=1 tick=1 applied=1 rebased=0 acks=1 errors=${errors} edges=1 sent=1 shot_acks=0 view_waits=[0-9]+ timeouts=0 pending=1 quit=0 duplicates=0 shots=0 highwater=0")
        if(NOT report MATCHES "${expected_report}" OR NOT report MATCHES "client failures=0")
            message(FATAL_ERROR "canonical ${PEER_MODE}: incorrect final stats\n${report}")
        endif()
        message(STATUS "canonical ${PEER_MODE} sent fire request failed with exact stats")
        return()
    endif()
    if(PEER_MODE STREQUAL "fire_timeout" OR PEER_MODE STREQUAL "fire_eof")
        if(PEER_MODE STREQUAL "fire_timeout")
            set(result_pattern "5")
            set(timeouts 1)
        else()
            set(result_pattern "(2|8)")
            set(timeouts 0)
        endif()
        set(expected_report
            "remote_fire mode=${PEER_MODE} result=${result_pattern} welcomes=1 snapshots=2 level=1 tick=1 applied=1 rebased=0 acks=1 errors=0 edges=1 sent=1 shot_acks=0 view_waits=[0-9]+ timeouts=${timeouts} pending=1 quit=1 duplicates=0 shots=0 highwater=0")
        if(NOT report MATCHES "${expected_report}" OR NOT report MATCHES "client failures=0")
            message(FATAL_ERROR "canonical ${PEER_MODE}: incorrect final stats\n${report}")
        endif()
        message(STATUS "canonical ${PEER_MODE} unacknowledged fire request failed closed")
        return()
    endif()
    if(PEER_MODE STREQUAL "fire_reload")
        set(expected 2)
        set(snapshots 3)
        set(rebased 1)
        set(duplicates 0)
    else()
        set(expected 1)
        set(snapshots 2)
        set(rebased 0)
        set(duplicates 1)
    endif()
    set(expected_report
        "remote_fire mode=${PEER_MODE} result=0 welcomes=1 snapshots=${snapshots} level=${expected} tick=${expected} applied=${expected} rebased=${rebased} acks=${expected} errors=0 edges=${expected} sent=${expected} shot_acks=${expected} view_waits=[0-9]+ timeouts=0 pending=0 quit=1 duplicates=${duplicates} shots=2 highwater=2")
    if(NOT report MATCHES "${expected_report}" OR NOT report MATCHES "client failures=0")
        message(FATAL_ERROR "canonical ${PEER_MODE}: incorrect final stats\n${report}")
    endif()
    message(STATUS "canonical ${PEER_MODE} authoritative fire request/ack passed")
    return()
endif()
foreach(var CORE_APP ASSET_DIR SERVER_SCENARIO SCENARIO BINDINGS WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(server_spread_args)
if(SERVER_SPREAD)
    if(NOT DEFINED PYTHON OR "${PYTHON}" STREQUAL "")
        message(FATAL_ERROR "PYTHON is required with SERVER_SPREAD")
    endif()
    set(server_spread_args --combat-weapon-spread --combat-weapon-spread-seed=394)
endif()
set(spread_check_args)
if(SPREAD_IN_AIR)
    set(spread_check_args --in-air)
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --aspect-replication --combat --combat-projectile
        ${server_spread_args}
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_BINDINGS=${BINDINGS}
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})

list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
    message(FATAL_ERROR "remote input fire: missing two-process results: ${results}\n${out}\n${err}")
endif()
list(GET results 0 server_rc)
list(GET results 1 client_rc)
set(server_trace "")
set(production_trace "")
foreach(item IN ITEMS server.trace production.trace)
    if(EXISTS "${WORK_DIR}/${item}")
        file(READ "${WORK_DIR}/${item}" contents)
        string(REPLACE "." "_" variable "${item}")
        set(${variable} "${contents}")
    endif()
endforeach()
if(NOT "${server_rc}" STREQUAL "0" OR NOT "${client_rc}" STREQUAL "0")
    message(FATAL_ERROR
        "remote input fire: server=${server_rc} client=${client_rc}\n"
        "${out}\n${err}\n${server_trace}\n${production_trace}")
endif()
if(EXISTS "${WORK_DIR}/server.port")
    message(FATAL_ERROR "remote input fire: server left its port file")
endif()

string(REGEX MATCH
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=[0-9]+ applied=([1-9][0-9]*) rebased=0 acks=([1-9][0-9]*) need_full=0 errors=0 entities=2 projectile_spawned=1 projectile_retired=1 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=1 projectile_initializations=1 projectile_rebaselines=0 combat_shots=1 combat_damage_events=1 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=3 combat_target=4294967298 combat_health_level=1 combat_health=93 combat_dead=0 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=[1-9][0-9]* aspect_rejected_packets=0 aspect_drained_packets=[1-9][0-9]* aspect_duplicate_fragments=[0-9]+ aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=[1-9][0-9]* aspect_observed_sequence=[1-9][0-9]* aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=[1-9][0-9]* combat_aspect_converged=1 combat_aspect_convergences=[1-9][0-9]* fire_edges=1 fire_requests_sent=1 fire_shot_acks=1 fire_view_waits=[0-9]+ fire_timeouts=0 fire_pending=0 fire_quit_requested=1"
    production_stats "${production_trace}")
if("${production_stats}" STREQUAL "")
    message(FATAL_ERROR "remote input fire: incorrect production client stats\n${production_trace}")
endif()
set(applied "${CMAKE_MATCH_1}")
set(acks "${CMAKE_MATCH_2}")
if(NOT applied EQUAL acks)
    message(FATAL_ERROR "remote input fire: applied=${applied} but acks=${acks}")
endif()

set(expected_events
    "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1"
    "event=network_client_combat kind=shot event_id=2 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
    "event=network_client_combat kind=damage event_id=3 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
    "event=network_client_projectile kind=retire event_id=4 projectile=1 level=1 active=0")
set(previous_event -1)
foreach(expected_event IN LISTS expected_events)
    string(FIND "${production_trace}" "${expected_event}" event_at)
    if(event_at LESS 0 OR event_at LESS_EQUAL previous_event)
        message(FATAL_ERROR
            "remote input fire: missing or out-of-order event: ${expected_event}\n${production_trace}")
    endif()
    set(previous_event "${event_at}")
endforeach()

set(expected_combat_stats
    "event=network_combat_stats accepted=1 rejected=0 duplicates=0 events_sent=2 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=1 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=2 projectile_send_failed=0")
string(FIND "${server_trace}" "${expected_combat_stats}" combat_stats_at)
if(combat_stats_at LESS 0)
    message(FATAL_ERROR "remote input fire: incorrect single-receiver server stats\n${server_trace}")
endif()
string(REGEX MATCH "event=network_stats[^\n]*" network_stats "${server_trace}")
foreach(pair IN ITEMS opened=1 closed=1 authenticated=1 session_welcomes_sent=1)
    if("${network_stats}" STREQUAL "" OR NOT network_stats MATCHES " ${pair}( |$)")
        message(FATAL_ERROR "remote input fire: network_stats lacks ${pair}\n${network_stats}")
    endif()
endforeach()
if(SERVER_SPREAD)
    execute_process(
        COMMAND "${PYTHON}" "${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_fire_spread.py"
            "${WORK_DIR}/server.trace" "${WORK_DIR}/production.trace" ${spread_check_args}
        RESULT_VARIABLE spread_rc OUTPUT_VARIABLE spread_out ERROR_VARIABLE spread_err)
    message(STATUS "${spread_out}")
    if(NOT spread_rc EQUAL 0)
        message(FATAL_ERROR "remote input fire: spread check failed\n${spread_out}\n${spread_err}")
    endif()
endif()
message(STATUS "production core_app server/client authoritative fire loopback passed")
