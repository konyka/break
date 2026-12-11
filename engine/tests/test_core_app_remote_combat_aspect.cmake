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
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/combat-aspect.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/combat-aspect.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-combat-aspect.trace
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH results result_count)
if(NOT result_count EQUAL 2)
    message(FATAL_ERROR "combat_aspect: missing pipeline results: ${results}\n${out}\n${err}")
endif()
list(GET results 0 peer_rc)
list(GET results 1 client_rc)
set(trace "")
if(EXISTS "${WORK_DIR}/production-combat-aspect.trace")
    file(READ "${WORK_DIR}/production-combat-aspect.trace" trace)
endif()
if(NOT peer_rc EQUAL 0 OR NOT client_rc EQUAL 0)
    message(FATAL_ERROR
        "combat_aspect: peer=${peer_rc} launcher=${client_rc}\n${out}\n${err}\n${trace}")
endif()
if(EXISTS "${WORK_DIR}/combat-aspect.port")
    message(FATAL_ERROR "combat_aspect: peer left its port file")
endif()

set(expected_combat_events
    "event=network_client_combat kind=shot event_id=1 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
    "event=network_client_combat kind=damage event_id=2 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
    "event=network_client_combat kind=damage event_id=3 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=0 dead=0 valid=1"
    "event=network_client_combat kind=death event_id=4 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=0 dead=1 valid=1"
    "event=network_client_combat kind=revive event_id=5 level=1 transaction=3 source=4294967297 target=4294967298 weapon=0 health=100 dead=0 valid=1"
    "event=network_client_combat kind=damage event_id=6 level=2 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1")
string(REGEX MATCHALL "event=network_client_combat kind=[^\n]*" combat_events "${trace}")
if(NOT "${combat_events}" STREQUAL "${expected_combat_events}")
    message(FATAL_ERROR
        "combat_aspect: incorrect BRCE sequence\nexpected=${expected_combat_events}\nactual=${combat_events}\n${trace}")
endif()

string(REGEX MATCHALL
    "event=network_client_aspect target=4294967298 epoch=[1-9][0-9]* sequence=[1-9][0-9]* health=-?[0-9]+ flags=[0-9]+ valid=[01] converged=[01]\n"
    aspect_lines "${trace}")
list(LENGTH aspect_lines aspect_count)
if(NOT aspect_count EQUAL 6)
    message(FATAL_ERROR "combat_aspect: expected six target projections, got ${aspect_count}\n${trace}")
endif()
set(expected_health 93 92 93 0 100 93)
set(expected_combat_health 93 93 93 0 100 93)
set(expected_flags 0 0 0 1 0 0)
set(expected_converged 1 0 1 1 1 1)
foreach(index RANGE 0 5)
    math(EXPR epoch "${index}+1")
    list(GET aspect_lines ${index} aspect_line)
    list(GET expected_health ${index} health)
    list(GET expected_combat_health ${index} combat_health)
    list(GET expected_flags ${index} flags)
    list(GET expected_converged ${index} converged)
    set(expected_line
        "event=network_client_aspect target=4294967298 epoch=${epoch} sequence=[1-9][0-9]* health=${health} flags=${flags} valid=1 converged=${converged}")
    if(NOT aspect_line MATCHES "^${expected_line}\n$")
        message(FATAL_ERROR
            "combat_aspect: incorrect epoch ${epoch}: ${aspect_line}\nexpected=${expected_line}\n${trace}")
    endif()
    string(REGEX REPLACE ".*sequence=([0-9]+).*" "\\1" aspect_sequence "${aspect_line}")
    string(REGEX MATCH
        "event=network_client_combat_convergence level=[12] combat_health=${combat_health} combat_sequence=[0-9]+ aspect_health=${health} aspect_sequence=${aspect_sequence} converged=${converged}\n"
        convergence_line "${trace}")
    if("${convergence_line}" STREQUAL "")
        message(FATAL_ERROR
            "combat_aspect: epoch ${epoch} lacks its convergence observation\n${trace}")
    endif()
    string(REGEX REPLACE ".*combat_sequence=([0-9]+).*" "\\1" combat_sequence "${convergence_line}")
    if(NOT aspect_sequence GREATER combat_sequence)
        message(FATAL_ERROR
            "combat_aspect: epoch ${epoch} sequence ${aspect_sequence} does not follow BRCE ${combat_sequence}")
    endif()
    string(FIND "${trace}" "${aspect_line}" aspect_at)
    string(FIND "${trace}" "${convergence_line}" convergence_at)
    if(aspect_at LESS 0 OR convergence_at LESS_EQUAL aspect_at)
        message(FATAL_ERROR "combat_aspect: epoch ${epoch} convergence preceded its projection")
    endif()
endforeach()
string(REGEX MATCHALL
    "event=network_client_combat_convergence level=[12] combat_health=-?[0-9]+ combat_sequence=[0-9]+ aspect_health=-?[0-9]+ aspect_sequence=[0-9]+ converged=1\n"
    convergence_edges "${trace}")
list(LENGTH convergence_edges convergence_edge_count)
if(NOT convergence_edge_count EQUAL 5)
    message(FATAL_ERROR
        "combat_aspect: expected five convergence edges, got ${convergence_edge_count}\n${trace}")
endif()

foreach(marker IN ITEMS
        "event=network_client_combat_rebaseline level=2 health_valid=0"
        "event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0")
    string(FIND "${trace}" "${marker}" marker_at)
    if(marker_at LESS 0)
        message(FATAL_ERROR "combat_aspect: missing ${marker}\n${trace}")
    endif()
endforeach()
string(FIND "${trace}" "event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0"
    aspect_rebaseline_at)
string(FIND "${trace}" "event=network_client_combat kind=damage event_id=6 level=2" new_damage_at)
list(GET aspect_lines 5 sixth_aspect)
string(FIND "${trace}" "${sixth_aspect}" sixth_aspect_at)
if(aspect_rebaseline_at LESS 0 OR new_damage_at LESS_EQUAL aspect_rebaseline_at OR
   sixth_aspect_at LESS_EQUAL new_damage_at)
    message(FATAL_ERROR "combat_aspect: level-2 invalidation/BRCE/Aspect order is wrong\n${trace}")
endif()
math(EXPR new_damage_tail_length "${sixth_aspect_at}-${new_damage_at}")
string(SUBSTRING "${trace}" ${new_damage_at} ${new_damage_tail_length} new_damage_tail)
if(new_damage_tail MATCHES "event=network_client_combat_convergence[^\n]*converged=1")
    message(FATAL_ERROR "combat_aspect: new-generation DAMAGE reused stale Aspect convergence\n${trace}")
endif()

set(expected_stats_pattern
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=1 combat_damage_events=3 combat_death_events=1 combat_revive_events=1 combat_duplicates=0 combat_event_highwater=6 combat_target=4294967298 combat_health_level=2 combat_health=93 combat_dead=0 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=6 aspect_rejected_packets=0 aspect_drained_packets=6 aspect_duplicate_fragments=1 aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=6 aspect_observed_sequence=([1-9][0-9]*) aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=([1-9][0-9]*) combat_aspect_converged=1 combat_aspect_convergences=5")
string(REGEX MATCH "${expected_stats_pattern}" matched_stats "${trace}")
if("${matched_stats}" STREQUAL "")
    message(FATAL_ERROR "combat_aspect: incorrect final stats\n${trace}")
endif()
set(final_aspect_sequence "${CMAKE_MATCH_1}")
set(final_combat_sequence "${CMAKE_MATCH_2}")
if(NOT final_aspect_sequence GREATER final_combat_sequence)
    message(FATAL_ERROR
        "combat_aspect: final Aspect sequence ${final_aspect_sequence} does not follow BRCE ${final_combat_sequence}")
endif()

set(zero_aspect_stats
    "aspect_initializations=0 aspect_applied_packets=0 aspect_rejected_packets=0 aspect_drained_packets=0 aspect_duplicate_fragments=0 aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=0 aspect_record_epoch=0 aspect_observed_sequence=0 aspect_health=0 aspect_flags=0 aspect_health_valid=0 combat_health_sequence=0 combat_aspect_converged=0 combat_aspect_convergences=0")
foreach(case IN ITEMS early schema)
    if(case STREQUAL "early")
        set(peer_mode combat_aspect_before_snapshot)
        set(driver_mode aspect_early)
        set(first_result 7)
    else()
        set(peer_mode combat_aspect_schema_mismatch)
        set(driver_mode aspect_schema)
        set(first_result 1)
    endif()
    set(port "${WORK_DIR}/${case}.port")
    set(case_trace "${WORK_DIR}/production-aspect-${case}.trace")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${REMOTE_PEER}" "${port}" "${TLS_CERT}" "${TLS_KEY}" "${peer_mode}"
        COMMAND "${CMAKE_COMMAND}"
                -DCORE_APP=${CORE_APP}
                -DPORT_FILE=${port}
                -DCA_FILE=${TLS_CERT}
                -DTRACE_FILE=${case_trace}
                -DEXPECTED_RC=2
                -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
        RESULTS_VARIABLE case_results OUTPUT_VARIABLE case_out ERROR_VARIABLE case_err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(LENGTH case_results case_result_count)
    if(NOT case_result_count EQUAL 2)
        message(FATAL_ERROR "${case}: missing production results: ${case_results}")
    endif()
    list(GET case_results 0 case_peer_rc)
    list(GET case_results 1 case_client_rc)
    set(case_trace_text "")
    if(EXISTS "${case_trace}")
        file(READ "${case_trace}" case_trace_text)
    endif()
    if(NOT case_peer_rc EQUAL 0 OR NOT case_client_rc EQUAL 0)
        message(FATAL_ERROR
            "${case}: production peer=${case_peer_rc} launcher=${case_client_rc}\n"
            "${case_out}\n${case_err}\n${case_trace_text}")
    endif()
    if(EXISTS "${port}")
        message(FATAL_ERROR "${case}: production peer left its port file")
    endif()
    string(FIND "${case_trace_text}"
        "event=network_client_stats session=1 level=0 snapshot=0 tick=0 applied=0 rebased=0 acks=0 need_full=0 errors=1 entities=0 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=0 combat_damage_events=0 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=0 combat_target=0 combat_health_level=0 combat_health=0 combat_dead=0 combat_health_valid=0 ${zero_aspect_stats}"
        zero_stats_at)
    if(zero_stats_at LESS 0)
        message(FATAL_ERROR "${case}: production CLI did not preserve zero Aspect state\n${case_trace_text}")
    endif()
    if(case_trace_text MATCHES "event=network_client_aspect |event=network_client_combat_convergence |event=network_client_combat_aspect_rebaseline |event=network_client_combat kind=")
        message(FATAL_ERROR "${case}: rejected input emitted business trace\n${case_trace_text}")
    endif()

    set(component_port "${WORK_DIR}/${case}-component.port")
    set(component_report "${WORK_DIR}/${case}-component.report")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${REMOTE_PEER}" "${component_port}" "${TLS_CERT}" "${TLS_KEY}" "${peer_mode}"
        COMMAND "${REMOTE_CLIENT}" "${component_port}" "${component_report}"
                "${driver_mode}" --ca "${TLS_CERT}"
        RESULTS_VARIABLE component_results OUTPUT_VARIABLE component_out
        ERROR_VARIABLE component_err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(LENGTH component_results component_result_count)
    if(NOT component_result_count EQUAL 2)
        message(FATAL_ERROR "${case}: missing component results: ${component_results}")
    endif()
    list(GET component_results 0 component_peer_rc)
    list(GET component_results 1 component_client_rc)
    set(component_text "")
    if(EXISTS "${component_report}")
        file(READ "${component_report}" component_text)
    endif()
    if(NOT component_peer_rc EQUAL 0 OR NOT component_client_rc EQUAL 0)
        message(FATAL_ERROR
            "${case}: component peer=${component_peer_rc} client=${component_client_rc}\n"
            "${component_out}\n${component_err}\n${component_text}")
    endif()
    if(EXISTS "${component_port}")
        message(FATAL_ERROR "${case}: component peer left its port file")
    endif()
    if(case STREQUAL "early")
        set(expected_snapshots 0)
    else()
        set(expected_snapshots 1)
    endif()
    set(expected_component
        "remote_aspect_protocol mode=${driver_mode} first=${first_result} rerun=8 errors=1 snapshots=${expected_snapshots} applied=0 aspect_initializations=0 aspect_applied=0 aspect_rejected=0 aspect_drained=0 aspect_target=0 aspect_record_epoch=0 aspect_observed_sequence=0 aspect_health=0 aspect_flags=0 aspect_valid=0 combat_health_sequence=0 converged=0 convergences=0 trace_clear=1")
    string(FIND "${component_text}" "${expected_component}" component_at)
    if(component_at LESS 0)
        message(FATAL_ERROR "${case}: incorrect explicit component result\n${component_text}")
    endif()
endforeach()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/trace-failure.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_trace_failure
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/trace-failure.port"
            "${WORK_DIR}/trace-failure.report" aspect_trace_failure --ca "${TLS_CERT}"
    RESULTS_VARIABLE trace_results OUTPUT_VARIABLE trace_out ERROR_VARIABLE trace_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH trace_results trace_result_count)
if(NOT trace_result_count EQUAL 2)
    message(FATAL_ERROR "aspect_trace_failure: missing component results: ${trace_results}")
endif()
list(GET trace_results 0 trace_peer_rc)
list(GET trace_results 1 trace_client_rc)
set(trace_report "")
if(EXISTS "${WORK_DIR}/trace-failure.report")
    file(READ "${WORK_DIR}/trace-failure.report" trace_report)
endif()
if(NOT trace_peer_rc EQUAL 0 OR NOT trace_client_rc EQUAL 0)
    message(FATAL_ERROR
        "aspect_trace_failure: peer=${trace_peer_rc} client=${trace_client_rc}\n"
        "${trace_out}\n${trace_err}\n${trace_report}")
endif()
if(EXISTS "${WORK_DIR}/trace-failure.port")
    message(FATAL_ERROR "aspect_trace_failure: component peer left its port file")
endif()
string(REGEX MATCH
    "remote_aspect_trace_failure first=8 rerun=8 errors=0 applied=0 aspect_initializations=1 aspect_applied=1 aspect_rejected=0 aspect_drained=1 aspect_target=4294967298 aspect_record_epoch=1 aspect_observed_sequence=[1-9][0-9]* aspect_health=93 aspect_flags=0 aspect_valid=1 combat_health_sequence=0 converged=0 convergences=0 state_ok=1 state_target=4294967298 state_epoch=1 state_sequence=[1-9][0-9]* state_health=93 state_flags=0 state_valid=1"
    expected_trace_report "${trace_report}")
if("${expected_trace_report}" STREQUAL "")
    message(FATAL_ERROR "aspect_trace_failure: committed state was not retained\n${trace_report}")
endif()

foreach(local_case IN ITEMS oom failed)
    if(local_case STREQUAL "oom")
        set(driver_mode aspect_open_oom)
        set(first_result 4)
    else()
        set(driver_mode aspect_open_failed)
        set(first_result 8)
    endif()
    set(local_port "${WORK_DIR}/open-${local_case}.port")
    set(local_report "${WORK_DIR}/open-${local_case}.report")
    set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
    execute_process(
        COMMAND "${REMOTE_PEER}" "${local_port}" "${TLS_CERT}" "${TLS_KEY}"
                combat_aspect_trace_failure
        COMMAND "${REMOTE_CLIENT}" "${local_port}" "${local_report}"
                "${driver_mode}" --ca "${TLS_CERT}"
        RESULTS_VARIABLE local_results OUTPUT_VARIABLE local_out
        ERROR_VARIABLE local_err TIMEOUT 120)
    unset(ENV{CORE_APP_TEST_PSK})
    list(LENGTH local_results local_result_count)
    if(NOT local_result_count EQUAL 2)
        message(FATAL_ERROR "${driver_mode}: missing component results: ${local_results}")
    endif()
    list(GET local_results 0 local_peer_rc)
    list(GET local_results 1 local_client_rc)
    set(local_text "")
    if(EXISTS "${local_report}")
        file(READ "${local_report}" local_text)
    endif()
    if(NOT local_peer_rc EQUAL 0 OR NOT local_client_rc EQUAL 0)
        message(FATAL_ERROR
            "${driver_mode}: component peer=${local_peer_rc} client=${local_client_rc}\n"
            "${local_out}\n${local_err}\n${local_text}")
    endif()
    if(EXISTS "${local_port}")
        message(FATAL_ERROR "${driver_mode}: component peer left its port file")
    endif()
    set(expected_local
        "remote_aspect_open_local mode=${driver_mode} first=${first_result} rerun=8 errors=0 snapshots=1 applied=0 aspect_initializations=0 aspect_applied=0 aspect_rejected=0 aspect_drained=0 aspect_target=0 aspect_record_epoch=0 aspect_observed_sequence=0 aspect_health=0 aspect_flags=0 aspect_valid=0 combat_health_sequence=0 converged=0 convergences=0 state_ok=0 trace_clear=1")
    string(FIND "${local_text}" "${expected_local}" local_at)
    if(local_at LESS 0)
        message(FATAL_ERROR "${driver_mode}: local failure changed protocol/business state\n${local_text}")
    endif()
endforeach()
message(STATUS "core_app production BRFG/BRA1 combat Aspect convergence checks passed")
