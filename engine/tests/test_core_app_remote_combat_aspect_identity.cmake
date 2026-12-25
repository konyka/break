set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP REMOTE_PEER REMOTE_CLIENT WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
set(source_identity 1234605616436508552)
set(target_identity 2464388554683811993)

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity
    COMMAND "${CMAKE_COMMAND}" -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/identity.port -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/identity.trace -DCLIENT_ASPECT_IDENTITY=ON
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE identity_results OUTPUT_VARIABLE identity_out
    ERROR_VARIABLE identity_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH identity_results identity_result_count)
if(NOT identity_result_count EQUAL 2)
    message(FATAL_ERROR "identity: missing production CLI results: ${identity_results}")
endif()
list(GET identity_results 0 identity_peer_rc)
list(GET identity_results 1 identity_client_rc)
set(identity_trace "")
if(EXISTS "${WORK_DIR}/identity.trace")
    file(READ "${WORK_DIR}/identity.trace" identity_trace)
endif()
if(NOT identity_peer_rc EQUAL 0 OR NOT identity_client_rc EQUAL 0)
    message(FATAL_ERROR
        "identity: peer=${identity_peer_rc} launcher=${identity_client_rc}\n"
        "${identity_out}\n${identity_err}\n${identity_trace}")
endif()
if(EXISTS "${WORK_DIR}/identity.port")
    message(FATAL_ERROR "identity: peer left its port file")
endif()

set(expected_combat_events
    "event=network_client_combat kind=shot event_id=1 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
    "event=network_client_combat kind=damage event_id=2 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
    "event=network_client_combat kind=damage event_id=3 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=92 dead=0 valid=1")
string(REGEX MATCHALL "event=network_client_combat kind=[^\n]*" combat_events "${identity_trace}")
if(NOT "${combat_events}" STREQUAL "${expected_combat_events}")
    message(FATAL_ERROR
        "identity: incorrect BRCE sequence\nexpected=${expected_combat_events}\nactual=${combat_events}\n${identity_trace}")
endif()
string(REGEX MATCHALL
    "event=network_client_aspect target=4294967298 epoch=[1-9][0-9]* sequence=[1-9][0-9]* health=-?[0-9]+ flags=[0-9]+ valid=[01] converged=[01]\n"
    aspect_lines "${identity_trace}")
list(LENGTH aspect_lines aspect_count)
if(NOT aspect_count EQUAL 2)
    message(FATAL_ERROR "identity: expected two target projections, got ${aspect_count}\n${identity_trace}")
endif()
set(expected_aspect_lines
    "event=network_client_aspect target=4294967298 epoch=1 sequence=[1-9][0-9]* health=92 flags=0 valid=1 converged=0"
    "event=network_client_aspect target=4294967298 epoch=2 sequence=[1-9][0-9]* health=92 flags=0 valid=1 converged=1")
foreach(index RANGE 0 1)
    list(GET aspect_lines ${index} aspect_line)
    list(GET expected_aspect_lines ${index} expected_line)
    if(NOT aspect_line MATCHES "^${expected_line}\n$")
        message(FATAL_ERROR "identity: incorrect target projection: ${aspect_line}\n${identity_trace}")
    endif()
endforeach()
string(REGEX MATCHALL
    "event=network_client_combat_convergence level=1 combat_health=92 combat_sequence=[1-9][0-9]* aspect_health=92 aspect_sequence=[1-9][0-9]* converged=1\n"
    convergence_edges "${identity_trace}")
list(LENGTH convergence_edges convergence_edge_count)
if(NOT convergence_edge_count EQUAL 1)
    message(FATAL_ERROR
        "identity: expected one convergence edge, got ${convergence_edge_count}\n${identity_trace}")
endif()
list(GET convergence_edges 0 convergence_edge)
string(REGEX REPLACE ".*combat_sequence=([0-9]+).*" "\\1" combat_sequence "${convergence_edge}")
string(REGEX REPLACE ".*aspect_sequence=([0-9]+).*" "\\1" aspect_sequence "${convergence_edge}")
if(NOT aspect_sequence GREATER combat_sequence)
    message(FATAL_ERROR "identity: final Aspect sequence does not follow BRCE")
endif()
list(GET aspect_lines 1 final_aspect)
string(FIND "${identity_trace}" "${final_aspect}" final_aspect_at)
string(FIND "${identity_trace}" "${convergence_edge}" convergence_at)
if(final_aspect_at LESS 0 OR convergence_at LESS_EQUAL final_aspect_at)
    message(FATAL_ERROR "identity: convergence preceded its final projection\n${identity_trace}")
endif()

set(expected_stats_pattern
    "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=1 applied=1 rebased=0 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=1 combat_damage_events=2 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=3 combat_target=4294967298 combat_health_level=1 combat_health=92 combat_dead=0 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=3 aspect_rejected_packets=0 aspect_drained_packets=3 aspect_duplicate_fragments=1 aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=2 aspect_observed_sequence=[1-9][0-9]* aspect_health=92 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=[1-9][0-9]* combat_aspect_converged=1 combat_aspect_convergences=1")
string(REGEX MATCH "${expected_stats_pattern}" matched_stats "${identity_trace}")
if("${matched_stats}" STREQUAL "")
    message(FATAL_ERROR "identity: incorrect final stats\n${identity_trace}")
endif()
string(FIND "${identity_trace}"
    "voice_sequence_gaps=0 voice_send_failures=0 aspect_source_identity=${source_identity} aspect_target_identity=${target_identity}"
    identity_stats_tail_at)
if(identity_stats_tail_at LESS 0)
    message(FATAL_ERROR "identity: incorrect learned identity stats tail\n${identity_trace}")
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity-component.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/identity-component.port"
            "${WORK_DIR}/identity-component.report" aspect_identity --ca "${TLS_CERT}"
    RESULTS_VARIABLE component_results OUTPUT_VARIABLE component_out
    ERROR_VARIABLE component_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH component_results component_result_count)
if(NOT component_result_count EQUAL 2)
    message(FATAL_ERROR "identity component: missing results: ${component_results}")
endif()
list(GET component_results 0 component_peer_rc)
list(GET component_results 1 component_client_rc)
set(component_text "")
if(EXISTS "${WORK_DIR}/identity-component.report")
    file(READ "${WORK_DIR}/identity-component.report" component_text)
endif()
if(NOT component_peer_rc EQUAL 0 OR NOT component_client_rc EQUAL 0)
    message(FATAL_ERROR
        "identity component: peer=${component_peer_rc} client=${component_client_rc}\n"
        "${component_out}\n${component_err}\n${component_text}")
endif()
if(EXISTS "${WORK_DIR}/identity-component.port")
    message(FATAL_ERROR "identity component: peer left its port file")
endif()
set(expected_component
    "remote_aspect_identity first=0 errors=0 snapshots=1 applied=1 aspect_initializations=1 aspect_applied=3 aspect_rejected=0 aspect_drained=3 duplicates=1 aspect_target=4294967298 aspect_record_epoch=2 aspect_observed_sequence=[1-9][0-9]* aspect_health=92 aspect_flags=0 aspect_valid=1 source_identity=${source_identity} target_identity=${target_identity} combat_target=4294967298 combat_health=92 converged=1 convergences=1 state_ok=1 wrong_aspect_state=0 wrong_combat_state=0\nclient failures=0")
string(REGEX MATCH "${expected_component}" matched_component "${component_text}")
if("${matched_component}" STREQUAL "")
    message(FATAL_ERROR "identity component: incorrect public API result\n${component_text}")
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/identity-disabled.port"
            "${TLS_CERT}" "${TLS_KEY}" combat_aspect_identity_before_snapshot
    COMMAND "${CMAKE_COMMAND}" -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/identity-disabled.port -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/identity-disabled.trace -DEXPECTED_RC=2
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE disabled_results OUTPUT_VARIABLE disabled_out
    ERROR_VARIABLE disabled_err TIMEOUT 120)
unset(ENV{CORE_APP_TEST_PSK})
list(LENGTH disabled_results disabled_result_count)
if(NOT disabled_result_count EQUAL 2)
    message(FATAL_ERROR "identity disabled: missing production CLI results: ${disabled_results}")
endif()
list(GET disabled_results 0 disabled_peer_rc)
list(GET disabled_results 1 disabled_client_rc)
set(disabled_trace "")
if(EXISTS "${WORK_DIR}/identity-disabled.trace")
    file(READ "${WORK_DIR}/identity-disabled.trace" disabled_trace)
endif()
if(NOT disabled_peer_rc EQUAL 0 OR NOT disabled_client_rc EQUAL 0)
    message(FATAL_ERROR
        "identity disabled: peer=${disabled_peer_rc} launcher=${disabled_client_rc}\n"
        "${disabled_out}\n${disabled_err}\n${disabled_trace}")
endif()
if(EXISTS "${WORK_DIR}/identity-disabled.port")
    message(FATAL_ERROR "identity disabled: peer left its port file")
endif()
set(zero_aspect_stats
    "aspect_initializations=0 aspect_applied_packets=0 aspect_rejected_packets=0 aspect_drained_packets=0 aspect_duplicate_fragments=0 aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=0 aspect_record_epoch=0 aspect_observed_sequence=0 aspect_health=0 aspect_flags=0 aspect_health_valid=0 combat_health_sequence=0 combat_aspect_converged=0 combat_aspect_convergences=0")
string(FIND "${disabled_trace}"
    "event=network_client_stats session=1 level=0 snapshot=0 tick=0 applied=0 rebased=0 acks=0 need_full=0 errors=1 entities=0 projectile_spawned=0 projectile_retired=0 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=0 projectile_initializations=0 projectile_rebaselines=0 combat_shots=0 combat_damage_events=0 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=0 combat_target=0 combat_health_level=0 combat_health=0 combat_dead=0 combat_health_valid=0 ${zero_aspect_stats}"
    zero_stats_at)
if(zero_stats_at LESS 0)
    message(FATAL_ERROR "identity disabled: business stats were not zero\n${disabled_trace}")
endif()
string(FIND "${disabled_trace}"
    "voice_sequence_gaps=0 voice_send_failures=0 aspect_source_identity=0 aspect_target_identity=0"
    zero_identity_tail_at)
if(zero_identity_tail_at LESS 0)
    message(FATAL_ERROR "identity disabled: identity stats were not zero\n${disabled_trace}")
endif()
if(disabled_trace MATCHES "event=network_client_aspect |event=network_client_combat |event=network_client_combat_convergence |event=network_client_combat_aspect_rebaseline |event=network_client_world |event=network_client_rebaseline |event=network_client_projectile|event=network_client_prediction|event=network_client_fire ")
    message(FATAL_ERROR "identity disabled: rejected input emitted a business event\n${disabled_trace}")
endif()
message(STATUS "core_app remote Aspect identity CLI and component checks passed")
