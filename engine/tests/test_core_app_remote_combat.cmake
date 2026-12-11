set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP REMOTE_PEER REMOTE_CLIENT WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/combat.port"
            "${TLS_CERT}" "${TLS_KEY}" combat
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/combat.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-combat.trace
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(trace "")
if(EXISTS "${WORK_DIR}/production-combat.trace")
    file(READ "${WORK_DIR}/production-combat.trace" trace)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "combat: peer=${peer_rc} launcher=${client_rc}\n${out}\n${err}\n${trace}")
endif()
if(EXISTS "${WORK_DIR}/combat.port")
    message(FATAL_ERROR "combat: peer left its port file")
endif()
set(expected_events
    "event=network_client_combat kind=shot event_id=1 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
    "event=network_client_combat kind=damage event_id=2 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
    "event=network_client_combat kind=damage event_id=3 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=0 dead=0 valid=1"
    "event=network_client_combat kind=death event_id=4 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=0 dead=1 valid=1"
    "event=network_client_combat kind=revive event_id=5 level=1 transaction=3 source=4294967297 target=4294967298 weapon=0 health=100 dead=0 valid=1"
    "event=network_client_combat_rebaseline level=2 health_valid=0"
    "event=network_client_combat kind=damage event_id=6 level=2 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1")
string(REGEX MATCHALL "event=network_client_combat[^\n]*" combat_events "${trace}")
if(NOT "${combat_events}" STREQUAL "${expected_events}")
    message(FATAL_ERROR
        "combat: incorrect business event sequence\nexpected=${expected_events}\nactual=${combat_events}\n${trace}")
endif()
set(expected_stats_pattern
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=1 combat_damage_events=3 combat_death_events=1 combat_revive_events=1 combat_duplicates=1 combat_event_highwater=6 combat_target=4294967298 combat_health_level=2 combat_health=93 combat_dead=0 combat_health_valid=1")
string(REGEX MATCH "${expected_stats_pattern}" matched_stats "${trace}")
if("${matched_stats}" STREQUAL "")
    message(FATAL_ERROR "combat: incorrect final stats\n${trace}")
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/combat_before_snapshot.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_before_snapshot
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/combat_before_snapshot.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-combat-before-snapshot.trace
            -DEXPECTED_RC=2
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE early_results OUTPUT_VARIABLE early_out ERROR_VARIABLE early_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET early_results 0 early_peer_rc)
list(GET early_results 1 early_client_rc)
set(early_trace "")
if(EXISTS "${WORK_DIR}/production-combat-before-snapshot.trace")
    file(READ "${WORK_DIR}/production-combat-before-snapshot.trace" early_trace)
endif()
if(NOT early_peer_rc EQUAL 0 OR NOT early_client_rc EQUAL 0)
    message(FATAL_ERROR
        "combat_before_snapshot: peer=${early_peer_rc} launcher=${early_client_rc}\n"
        "${early_out}\n${early_err}\n${early_trace}")
endif()
if(EXISTS "${WORK_DIR}/combat_before_snapshot.port")
    message(FATAL_ERROR "combat_before_snapshot: peer left its port file")
endif()
set(expected_early_stats
    "event=network_client_stats session=1 level=0 snapshot=0 tick=0 applied=0 rebased=0 acks=0 need_full=0 errors=1 entities=0 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=0 combat_damage_events=0 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=0 combat_target=0 combat_health_level=0 combat_health=0 combat_dead=0 combat_health_valid=0")
string(FIND "${early_trace}" "${expected_early_stats}" early_stats_at)
if(early_stats_at LESS 0)
    message(FATAL_ERROR
        "combat_before_snapshot: BRCE before CSNP was not rejected with zero combat state\n${early_trace}")
endif()
if(early_trace MATCHES "event=network_client_combat ")
    message(FATAL_ERROR
        "combat_before_snapshot: rejected BRCE emitted a business trace\n${early_trace}")
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/combat_conflicting_replay.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_conflicting_replay
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/combat_conflicting_replay.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-combat-conflicting-replay.trace
            -DEXPECTED_RC=2
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE conflict_results OUTPUT_VARIABLE conflict_out ERROR_VARIABLE conflict_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET conflict_results 0 conflict_peer_rc)
list(GET conflict_results 1 conflict_client_rc)
set(conflict_trace "")
if(EXISTS "${WORK_DIR}/production-combat-conflicting-replay.trace")
    file(READ "${WORK_DIR}/production-combat-conflicting-replay.trace" conflict_trace)
endif()
if(NOT conflict_peer_rc EQUAL 0 OR NOT conflict_client_rc EQUAL 0)
    message(FATAL_ERROR
        "combat_conflicting_replay: peer=${conflict_peer_rc} launcher=${conflict_client_rc}\n"
        "${conflict_out}\n${conflict_err}\n${conflict_trace}")
endif()
if(EXISTS "${WORK_DIR}/combat_conflicting_replay.port")
    message(FATAL_ERROR "combat_conflicting_replay: peer left its port file")
endif()
set(expected_conflict_stats
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=1 applied=1 rebased=0 acks=1 need_full=0 errors=1 entities=1 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=0 combat_damage_events=1 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=1 combat_target=4294967298 combat_health_level=1 combat_health=93 combat_dead=0 combat_health_valid=1")
string(REGEX MATCH "${expected_conflict_stats}" conflict_stats "${conflict_trace}")
if("${conflict_stats}" STREQUAL "")
    message(FATAL_ERROR
        "combat_conflicting_replay: conflict changed committed stats\n${conflict_trace}")
endif()
if(conflict_trace MATCHES
   "event=network_client_combat kind=damage event_id=1 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=92")
    message(FATAL_ERROR
        "combat_conflicting_replay: conflicting health=92 was traced as committed\n${conflict_trace}")
endif()

set(expected_invalid_report
    "remote_combat_invalid first=1 second=8 applied=0 errors=1 shots=0 damage=0 death=0 revive=0 duplicates=0 highwater=0 target=0 health_level=0 health=0 dead=0 valid=0 state_ok=1 state_target=4294967298 state_level=0 state_transaction=0 state_health=0 state_valid=0 state_dead=0 trace_clear=1")
foreach(invalid_case IN ITEMS combat_wrong_outer_version combat_truncated
        combat_trailing_zero combat_illegal_field)
    set(invalid_port "${WORK_DIR}/${invalid_case}.port")
    set(invalid_trace "${WORK_DIR}/production-${invalid_case}.trace")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${REMOTE_PEER}" "${invalid_port}" "${TLS_CERT}" "${TLS_KEY}" "${invalid_case}"
        COMMAND "${CMAKE_COMMAND}"
                -DCORE_APP=${CORE_APP}
                -DPORT_FILE=${invalid_port}
                -DCA_FILE=${TLS_CERT}
                -DTRACE_FILE=${invalid_trace}
                -DEXPECTED_RC=2
                -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
        RESULTS_VARIABLE invalid_results OUTPUT_VARIABLE invalid_out ERROR_VARIABLE invalid_err
        TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET invalid_results 0 invalid_peer_rc)
    list(GET invalid_results 1 invalid_client_rc)
    set(invalid_trace_text "")
    if(EXISTS "${invalid_trace}")
        file(READ "${invalid_trace}" invalid_trace_text)
    endif()
    if(NOT invalid_peer_rc EQUAL 0 OR NOT invalid_client_rc EQUAL 0)
        message(FATAL_ERROR
            "${invalid_case}: production peer=${invalid_peer_rc} launcher=${invalid_client_rc}\n"
            "${invalid_out}\n${invalid_err}\n${invalid_trace_text}")
    endif()
    if(EXISTS "${invalid_port}")
        message(FATAL_ERROR "${invalid_case}: production peer left its port file")
    endif()
    string(FIND "${invalid_trace_text}" "${expected_early_stats}" invalid_stats_at)
    if(invalid_stats_at LESS 0)
        message(FATAL_ERROR
            "${invalid_case}: invalid BRCE did not preserve zero combat state\n${invalid_trace_text}")
    endif()
    if(invalid_trace_text MATCHES "event=network_client_combat ")
        message(FATAL_ERROR
            "${invalid_case}: invalid BRCE emitted a production business trace\n${invalid_trace_text}")
    endif()

    set(component_port "${WORK_DIR}/${invalid_case}-component.port")
    set(component_report "${WORK_DIR}/${invalid_case}-component.report")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${REMOTE_PEER}" "${component_port}" "${TLS_CERT}" "${TLS_KEY}" "${invalid_case}"
        COMMAND "${REMOTE_CLIENT}" "${component_port}" "${component_report}"
                combat_invalid --ca "${TLS_CERT}"
        RESULTS_VARIABLE component_results OUTPUT_VARIABLE component_out
        ERROR_VARIABLE component_err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(GET component_results 0 component_peer_rc)
    list(GET component_results 1 component_client_rc)
    set(component_report_text "")
    if(EXISTS "${component_report}")
        file(READ "${component_report}" component_report_text)
    endif()
    if(NOT component_peer_rc EQUAL 0 OR NOT component_client_rc EQUAL 0)
        message(FATAL_ERROR
            "${invalid_case}: component peer=${component_peer_rc} client=${component_client_rc}\n"
            "${component_out}\n${component_err}\n${component_report_text}")
    endif()
    if(EXISTS "${component_port}")
        message(FATAL_ERROR "${invalid_case}: component peer left its port file")
    endif()
    string(FIND "${component_report_text}" "${expected_invalid_report}" component_report_at)
    if(component_report_at LESS 0)
        message(FATAL_ERROR
            "${invalid_case}: component report did not prove INVALID/sticky-FAILED/zero state\n"
            "${component_report_text}")
    endif()
endforeach()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/combat_trace_failure.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_trace_failure
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/combat_trace_failure.port"
            "${WORK_DIR}/combat-trace-failure.report" combat_trace_failure
            --ca "${TLS_CERT}"
    RESULTS_VARIABLE trace_results OUTPUT_VARIABLE trace_out ERROR_VARIABLE trace_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(GET trace_results 0 trace_peer_rc)
list(GET trace_results 1 trace_client_rc)
set(trace_report "")
if(EXISTS "${WORK_DIR}/combat-trace-failure.report")
    file(READ "${WORK_DIR}/combat-trace-failure.report" trace_report)
endif()
if(NOT trace_peer_rc EQUAL 0 OR NOT trace_client_rc EQUAL 0)
    message(FATAL_ERROR
        "combat_trace_failure: peer=${trace_peer_rc} client=${trace_client_rc}\n"
        "${trace_out}\n${trace_err}\n${trace_report}")
endif()
if(EXISTS "${WORK_DIR}/combat_trace_failure.port")
    message(FATAL_ERROR "combat_trace_failure: peer left its port file")
endif()
message(STATUS "core_app BRCE production CLI and component trace-failure checks passed")
