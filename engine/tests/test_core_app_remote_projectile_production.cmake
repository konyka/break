set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP NET_CLIENT ASSET_DIR SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")

if(NOT DEFINED RELOAD)
    set(RELOAD 0)
endif()
if(NOT DEFINED INFLIGHT)
    set(INFLIGHT 0)
endif()
if(RELOAD AND INFLIGHT)
    message(FATAL_ERROR "RELOAD and INFLIGHT are mutually exclusive")
endif()
if(INFLIGHT)
    set(fire_mode combat-projectile-fire-only-inflight)
elseif(RELOAD)
    set(fire_mode combat-projectile-fire-only-reload)
else()
    set(fire_mode combat-projectile-fire-only)
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --aspect-replication --combat --combat-projectile
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${good_psk}"
        "CORE_APP_TEST_REMOTE_COMBAT_TRACE=${WORK_DIR}/production.trace"
        "${NET_CLIENT}" "${WORK_DIR}/server.port" "${WORK_DIR}/fire.report"
        "${fire_mode}" "${WORK_DIR}/server.trace" 1
        --trace "${WORK_DIR}/fire.trace"
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})

set(server_trace "")
set(production_trace "")
set(fire_trace "")
set(fire_report "")
foreach(item IN ITEMS server.trace production.trace fire.trace fire.report)
    if(EXISTS "${WORK_DIR}/${item}")
        file(READ "${WORK_DIR}/${item}" contents)
        string(REPLACE "." "_" variable "${item}")
        set(${variable} "${contents}")
    endif()
endforeach()
list(LENGTH results result_count)
if(result_count LESS 3)
    message(FATAL_ERROR "production loopback did not return three results: ${results}\n${out}\n${err}")
endif()
list(GET results 0 server_rc)
list(GET results 1 receiver_rc)
list(GET results 2 fire_rc)
if(NOT "${server_rc}" STREQUAL "0" OR NOT "${receiver_rc}" STREQUAL "0" OR
   NOT "${fire_rc}" STREQUAL "0")
    message(FATAL_ERROR
        "production loopback: server=${server_rc} receiver=${receiver_rc} fire=${fire_rc}\n"
        "${fire_report}\n${out}\n${err}")
endif()
if(EXISTS "${WORK_DIR}/server.port")
    message(FATAL_ERROR "production loopback: server left its port file")
endif()

if(INFLIGHT)
    string(REGEX MATCH
        "event=network_client_stats session=1 level=2 snapshot=[1-9][0-9]* tick=[1-9][0-9]* applied=([1-9][0-9]*) rebased=1 acks=([1-9][0-9]*) need_full=0 errors=0 entities=[0-9]+ projectile_spawned=2 projectile_retired=1 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1 combat_shots=2 combat_damage_events=1 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=5 combat_target=4294967298 combat_health_level=2 combat_health=93 combat_dead=0 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=[1-9][0-9]* aspect_rejected_packets=0 aspect_drained_packets=[1-9][0-9]* aspect_duplicate_fragments=[0-9]+ aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=[1-9][0-9]* aspect_observed_sequence=[1-9][0-9]* aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=[1-9][0-9]* combat_aspect_converged=1 combat_aspect_convergences=[1-9][0-9]*"
        production_stats "${production_trace}")
elseif(RELOAD)
    string(REGEX MATCH
        "event=network_client_stats session=1 level=2 snapshot=[1-9][0-9]* tick=[1-9][0-9]* applied=([1-9][0-9]*) rebased=1 acks=([1-9][0-9]*) need_full=0 errors=0 entities=[0-9]+ projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1 combat_shots=2 combat_damage_events=2 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=7 combat_target=4294967298 combat_health_level=2 combat_health=93 combat_dead=0 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=[1-9][0-9]* aspect_rejected_packets=0 aspect_drained_packets=[1-9][0-9]* aspect_duplicate_fragments=[0-9]+ aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=[1-9][0-9]* aspect_observed_sequence=[1-9][0-9]* aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=[1-9][0-9]* combat_aspect_converged=1 combat_aspect_convergences=[1-9][0-9]*"
        production_stats "${production_trace}")
else()
    string(REGEX MATCH
        "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=[0-9]+ applied=([1-9][0-9]*) rebased=0 acks=([1-9][0-9]*) need_full=0 errors=0 entities=[0-9]+ projectile_spawned=1 projectile_retired=1 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=1 projectile_initializations=1 projectile_rebaselines=0 combat_shots=1 combat_damage_events=1 combat_death_events=0 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=3 combat_target=4294967298 combat_health_level=1 combat_health=93 combat_dead=0 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=[1-9][0-9]* aspect_rejected_packets=0 aspect_drained_packets=[1-9][0-9]* aspect_duplicate_fragments=[0-9]+ aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=[1-9][0-9]* aspect_observed_sequence=[1-9][0-9]* aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=[1-9][0-9]* combat_aspect_converged=1 combat_aspect_convergences=[1-9][0-9]*"
        production_stats "${production_trace}")
endif()
if("${production_stats}" STREQUAL "")
    message(FATAL_ERROR "production receiver has incorrect final stats\n${production_trace}")
endif()
set(applied "${CMAKE_MATCH_1}")
set(acks "${CMAKE_MATCH_2}")
if(NOT applied EQUAL acks)
    message(FATAL_ERROR "production receiver applied=${applied} but acks=${acks}\n${production_stats}")
endif()
if(RELOAD OR INFLIGHT)
    if(applied LESS 2 OR acks LESS 2)
        message(FATAL_ERROR "production receiver applied=${applied} acks=${acks}, expected at least 2\n${production_stats}")
    endif()
endif()
string(REGEX MATCH
    "aspect_applied_packets=([1-9][0-9]*) aspect_rejected_packets=0 aspect_drained_packets=([1-9][0-9]*)"
    aspect_counts "${production_stats}")
if("${aspect_counts}" STREQUAL "")
    message(FATAL_ERROR "production receiver lacks actual Aspect apply/drain counts\n${production_stats}")
endif()
set(aspect_applied "${CMAKE_MATCH_1}")
set(aspect_drained "${CMAKE_MATCH_2}")
if(NOT aspect_applied EQUAL aspect_drained)
    message(FATAL_ERROR
        "production receiver Aspect applied=${aspect_applied} but drained=${aspect_drained}\n${production_stats}")
endif()
string(REGEX MATCH
    "aspect_observed_sequence=([1-9][0-9]*) aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=([1-9][0-9]*)"
    aspect_sequences "${production_stats}")
if("${aspect_sequences}" STREQUAL "")
    message(FATAL_ERROR "production receiver lacks final Aspect/BRCE sequences\n${production_stats}")
endif()
set(aspect_sequence "${CMAKE_MATCH_1}")
set(combat_sequence "${CMAKE_MATCH_2}")
if(NOT aspect_sequence GREATER combat_sequence)
    message(FATAL_ERROR
        "production receiver Aspect sequence ${aspect_sequence} does not follow BRCE ${combat_sequence}")
endif()
if(RELOAD OR INFLIGHT)
    set(expected_convergence_level 2)
else()
    set(expected_convergence_level 1)
endif()
string(REGEX MATCH
    "event=network_client_combat_convergence level=${expected_convergence_level} combat_health=93 combat_sequence=[1-9][0-9]* aspect_health=93 aspect_sequence=[1-9][0-9]* converged=1\n"
    final_convergence "${production_trace}")
if("${final_convergence}" STREQUAL "")
    message(FATAL_ERROR "production receiver lacks its final-level convergence edge\n${production_trace}")
endif()
if(INFLIGHT)
    set(expected_events
        "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1"
        "event=network_client_combat kind=shot event_id=2 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
        "event=network_client_projectile_rebaseline level=2 active=0"
        "event=network_client_combat_rebaseline level=2 health_valid=0"
        "event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0"
        "event=network_client_projectile kind=spawn event_id=3 projectile=1 level=2 active=1"
        "event=network_client_combat kind=shot event_id=4 level=2 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
        "event=network_client_combat kind=damage event_id=5 level=2 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
        "event=network_client_projectile kind=retire event_id=6 projectile=1 level=2 active=0")
elseif(RELOAD)
    set(expected_events
        "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1"
        "event=network_client_combat kind=shot event_id=2 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
        "event=network_client_combat kind=damage event_id=3 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
        "event=network_client_projectile kind=retire event_id=4 projectile=1 level=1 active=0"
        "event=network_client_projectile_rebaseline level=2 active=0"
        "event=network_client_combat_rebaseline level=2 health_valid=0"
        "event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0"
        "event=network_client_projectile kind=spawn event_id=5 projectile=1 level=2 active=1"
        "event=network_client_combat kind=shot event_id=6 level=2 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
        "event=network_client_combat kind=damage event_id=7 level=2 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
        "event=network_client_projectile kind=retire event_id=8 projectile=1 level=2 active=0")
else()
    set(expected_events
        "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1"
        "event=network_client_combat kind=shot event_id=2 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
        "event=network_client_combat kind=damage event_id=3 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
        "event=network_client_projectile kind=retire event_id=4 projectile=1 level=1 active=0")
endif()
set(previous_event -1)
foreach(expected_event IN LISTS expected_events)
    string(FIND "${production_trace}" "${expected_event}" event_at)
    if(event_at LESS 0 OR event_at LESS_EQUAL previous_event)
        message(FATAL_ERROR
            "production receiver missing or out-of-order event: ${expected_event}\n${production_trace}")
    endif()
    set(previous_event "${event_at}")
endforeach()

if(RELOAD OR INFLIGHT)
    string(FIND "${production_trace}"
        "event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0"
        aspect_rebaseline_at)
    if(RELOAD)
        set(new_damage_marker
            "event=network_client_combat kind=damage event_id=7 level=2 transaction=1")
    else()
        set(new_damage_marker
            "event=network_client_combat kind=damage event_id=5 level=2 transaction=1")
    endif()
    string(FIND "${production_trace}" "${new_damage_marker}" new_damage_at)
    string(FIND "${production_trace}" "${final_convergence}" final_convergence_at)
    if(aspect_rebaseline_at LESS 0 OR new_damage_at LESS_EQUAL aspect_rebaseline_at OR
       final_convergence_at LESS_EQUAL new_damage_at)
        message(FATAL_ERROR
            "production receiver did not observe level-2 invalidation, new BRCE, then reconvergence\n${production_trace}")
    endif()
endif()

if(RELOAD OR INFLIGHT)
    if(NOT fire_report MATCHES
       "fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1(\n|$)")
        message(FATAL_ERROR "fire-only endpoint has incorrect final report\n${fire_report}")
    endif()
else()
    if(NOT fire_report MATCHES
       "fire_only session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1(\n|$)")
        message(FATAL_ERROR "fire-only endpoint has incorrect final report\n${fire_report}")
    endif()
endif()
if(NOT fire_trace MATCHES "event=network_session_welcome session=2(\n|$)")
    message(FATAL_ERROR "fire-only endpoint has no session=2 welcome\n${fire_trace}")
endif()
if(fire_trace MATCHES "event=network_client_stats")
    message(FATAL_ERROR "fire-only endpoint emitted receiver stats\n${fire_trace}")
endif()

string(REGEX MATCHALL
    "event=network_session result=authenticated session=[1-9][0-9]* tick=[0-9]+"
    auth_lines "${server_trace}")
list(LENGTH auth_lines auth_count)
if(NOT auth_count EQUAL 2)
    message(FATAL_ERROR "server did not authenticate exactly two sessions\n${server_trace}")
endif()
set(auth_sessions "")
foreach(auth_line IN LISTS auth_lines)
    string(REGEX REPLACE ".*session=([1-9][0-9]*) tick=[0-9]+" "\\1" session "${auth_line}")
    if("${session}" IN_LIST auth_sessions)
        message(FATAL_ERROR "server authenticated session ${session} twice\n${server_trace}")
    endif()
    list(APPEND auth_sessions "${session}")
endforeach()
if(NOT "1" IN_LIST auth_sessions OR NOT "2" IN_LIST auth_sessions)
    message(FATAL_ERROR "authenticated sessions do not match receiver=1 and fire=2: ${auth_sessions}")
endif()
string(REGEX MATCH "event=network_stats[^\n]*" network_stats "${server_trace}")
if("${network_stats}" STREQUAL "")
    message(FATAL_ERROR "server did not report network_stats\n${server_trace}")
endif()
foreach(pair IN ITEMS opened=2 closed=2 authenticated=2 session_welcomes_sent=2)
    if(NOT network_stats MATCHES " ${pair}( |$)")
        message(FATAL_ERROR "network_stats lacks ${pair}\n${network_stats}")
    endif()
endforeach()
if(INFLIGHT)
    set(expected_combat_stats
        "event=network_combat_stats accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=6 projectile_send_failed=0")
elseif(RELOAD)
    set(expected_combat_stats
        "event=network_combat_stats accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0")
else()
    set(expected_combat_stats
        "event=network_combat_stats accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=1 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=4 projectile_send_failed=0")
endif()
string(FIND "${server_trace}" "${expected_combat_stats}" combat_stats_at)
if(combat_stats_at LESS 0)
    message(FATAL_ERROR "server has incorrect combat/projectile stats\n${server_trace}")
endif()
message(STATUS "production core_app receiver and independent fire-only projectile loopback passed")
