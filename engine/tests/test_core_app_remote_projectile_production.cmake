set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
foreach(var CORE_APP NET_CLIENT ASSET_DIR SCENARIO WORK_DIR TLS_CERT TLS_KEY)
    if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
        message(FATAL_ERROR "${var} is required")
    endif()
endforeach()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
set(good_psk "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")

function(validate_lethal_convergence_arithmetic trace out_var)
    set(${out_var} FALSE PARENT_SCOPE)
    set(edge_pattern
        "event=network_client_combat_convergence level=1 combat_health=-?[0-9]+ combat_sequence=[1-9][0-9]* aspect_health=-?[0-9]+ aspect_sequence=[1-9][0-9]* converged=1\n")
    set(damage_event
        "event=network_client_combat kind=damage event_id=59 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=0 valid=1")
    set(death_event
        "event=network_client_combat kind=death event_id=60 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=1 valid=1")
    string(FIND "${trace}" "${damage_event}" damage_at)
    string(FIND "${trace}" "${death_event}" death_at)
    if(damage_at LESS 0 OR death_at LESS_EQUAL damage_at)
        return()
    endif()

    string(SUBSTRING "${trace}" 0 ${damage_at} before_damage)
    string(REGEX MATCHALL "${edge_pattern}" before_edges "${before_damage}")
    list(LENGTH before_edges before_edge_count)
    if(NOT before_edge_count EQUAL 14)
        return()
    endif()
    string(REGEX MATCHALL "${edge_pattern}" all_edges "${trace}")
    list(LENGTH all_edges all_edge_count)
    if(NOT all_edge_count EQUAL 15)
        return()
    endif()

    string(LENGTH "${damage_event}" damage_length)
    math(EXPR pair_start "${damage_at}+${damage_length}")
    math(EXPR pair_length "${death_at}-${pair_start}")
    if(pair_length LESS 0)
        return()
    endif()
    string(SUBSTRING "${trace}" ${pair_start} ${pair_length} lethal_pair)
    if(lethal_pair MATCHES "event=network_client_aspect target=4294967298 ")
        return()
    endif()
    string(REGEX MATCH "event=network_client_combat_convergence[^\n]*converged=1"
        pair_true_edge "${lethal_pair}")
    if(NOT "${pair_true_edge}" STREQUAL "")
        return()
    endif()

    string(REGEX MATCH
        "event=network_client_combat_convergence level=1 combat_health=-5 combat_sequence=([1-9][0-9]*) aspect_health=-5 aspect_sequence=([1-9][0-9]*) converged=1\n"
        lethal_edge "${trace}")
    if("${lethal_edge}" STREQUAL "")
        return()
    endif()
    set(combat_sequence "${CMAKE_MATCH_1}")
    set(aspect_sequence "${CMAKE_MATCH_2}")
    if(NOT aspect_sequence GREATER combat_sequence)
        return()
    endif()
    string(FIND "${trace}" "${lethal_edge}" lethal_edge_at)
    if(lethal_edge_at LESS_EQUAL death_at)
        return()
    endif()
    set(${out_var} TRUE PARENT_SCOPE)
endfunction()

function(prepare_lethal_scenario input out_var valid_var)
    set(${out_var} "" PARENT_SCOPE)
    set(${valid_var} FALSE PARENT_SCOPE)
    set(key_down "1 key w 1\n")
    set(key_up "150 key w 0\n")
    string(REGEX MATCHALL "(^|\n)1 key w 1\n" key_down_sites "${input}")
    list(LENGTH key_down_sites key_down_count)
    string(REGEX MATCHALL "(^|\n)150 key w 0\n" existing_key_ups "${input}")
    list(LENGTH existing_key_ups existing_key_up_count)
    if(NOT key_down_count EQUAL 1 OR NOT existing_key_up_count EQUAL 0)
        return()
    endif()

    string(REGEX MATCH "(^|\n)1 key w 1\n" key_down_match "${input}")
    string(FIND "${input}" "${key_down_match}" key_down_match_at)
    string(LENGTH "${key_down_match}" key_down_match_length)
    if(key_down_match_at LESS 0 OR key_down_match_length EQUAL 0)
        return()
    endif()
    math(EXPR insertion_at "${key_down_match_at}+${key_down_match_length}")
    string(SUBSTRING "${input}" 0 ${insertion_at} before_insertion)
    string(SUBSTRING "${input}" ${insertion_at} -1 after_insertion)
    set(prepared "${before_insertion}${key_up}${after_insertion}")

    string(REGEX MATCHALL "(^|\n)150 key w 0\n" resulting_key_ups "${prepared}")
    list(LENGTH resulting_key_ups resulting_key_up_count)
    if(NOT resulting_key_up_count EQUAL 1)
        return()
    endif()
    string(LENGTH "${input}" input_length)
    string(LENGTH "${key_up}" key_up_length)
    string(LENGTH "${prepared}" prepared_length)
    math(EXPR expected_length "${input_length}+${key_up_length}")
    if(NOT prepared_length EQUAL expected_length)
        return()
    endif()
    string(SUBSTRING "${prepared}" ${insertion_at} ${key_up_length} inserted_key_up)
    if(NOT "${inserted_key_up}" STREQUAL "${key_up}")
        return()
    endif()
    math(EXPR restored_tail_at "${insertion_at}+${key_up_length}")
    string(SUBSTRING "${prepared}" 0 ${insertion_at} restored_head)
    string(SUBSTRING "${prepared}" ${restored_tail_at} -1 restored_tail)
    set(restored "${restored_head}${restored_tail}")
    if(NOT "${restored}" STREQUAL "${input}")
        return()
    endif()

    set(${out_var} "${prepared}" PARENT_SCOPE)
    set(${valid_var} TRUE PARENT_SCOPE)
endfunction()

if(NOT DEFINED RELOAD)
    set(RELOAD 0)
endif()
if(NOT DEFINED INFLIGHT)
    set(INFLIGHT 0)
endif()
if(NOT DEFINED LETHAL)
    set(LETHAL 0)
endif()
if(NOT DEFINED ASPECT_IDENTITY)
    set(ASPECT_IDENTITY 0)
endif()
set(mode_count 0)
foreach(mode RELOAD INFLIGHT LETHAL)
    if(${mode})
        math(EXPR mode_count "${mode_count}+1")
    endif()
endforeach()
if(mode_count GREATER 1)
    message(FATAL_ERROR "RELOAD, INFLIGHT and LETHAL are mutually exclusive")
endif()
if(LETHAL)
    set(fire_mode combat-projectile-fire-only-lethal)
elseif(INFLIGHT)
    set(fire_mode combat-projectile-fire-only-inflight)
elseif(RELOAD)
    set(fire_mode combat-projectile-fire-only-reload)
else()
    set(fire_mode combat-projectile-fire-only)
endif()
set(fire_scenario "${SCENARIO}")
if(RELOAD)
    file(READ "${REMOTE_TEST_SOURCE_DIR}/data/core_app_remote_fire_view_server.scenario"
        reload_source)
    string(REPLACE "501 key w 0\n501 key s 1\n"
        "500 level\n501 key w 0\n501 key s 1\n" reload_scenario "${reload_source}")
    if("${reload_scenario}" STREQUAL "${reload_source}")
        message(FATAL_ERROR "RELOAD near fixture did not contain its level-insertion marker")
    endif()
    foreach(tick RANGE 501 530)
        string(REPLACE "${tick} key w 0\n${tick} key s 1\n"
            "${tick} key w 1\n${tick} key s 0\n" reload_scenario "${reload_scenario}")
    endforeach()
    set(fire_scenario "${WORK_DIR}/reload.scenario")
    file(WRITE "${fire_scenario}" "${reload_scenario}")
endif()
if(LETHAL)
    file(READ "${SCENARIO}" lethal_source)
    prepare_lethal_scenario("${lethal_source}" lethal_scenario lethal_scenario_valid)
    if(NOT lethal_scenario_valid)
        message(FATAL_ERROR
            "LETHAL requires exactly one original key-down site, zero existing key-ups, and exact content preservation")
    endif()

    string(REPLACE "1500 quit\n" "1 key w 1\n1500 quit\n"
        duplicate_site_source "${lethal_source}")
    if("${duplicate_site_source}" STREQUAL "${lethal_source}")
        message(FATAL_ERROR "LETHAL duplicate-site fixture setup failed")
    endif()
    prepare_lethal_scenario("${duplicate_site_source}" duplicate_site_output duplicate_site_valid)
    if(duplicate_site_valid)
        message(FATAL_ERROR "LETHAL scenario validator accepted duplicate insertion sites")
    endif()

    string(REPLACE "1500 quit\n" "150 key w 0\n1500 quit\n"
        preexisting_key_up_source "${lethal_source}")
    if("${preexisting_key_up_source}" STREQUAL "${lethal_source}")
        message(FATAL_ERROR "LETHAL preexisting-key-up fixture setup failed")
    endif()
    prepare_lethal_scenario("${preexisting_key_up_source}"
        preexisting_key_up_output preexisting_key_up_valid)
    if(preexisting_key_up_valid)
        message(FATAL_ERROR "LETHAL scenario validator accepted a preexisting key-up")
    endif()
    message(STATUS
        "LETHAL scenario validator negative coverage passed before production launch (fixture-only)")

    set(fire_scenario "${WORK_DIR}/lethal.scenario")
    file(WRITE "${fire_scenario}" "${lethal_scenario}")
endif()

set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DASSET_DIR=${ASSET_DIR} -DSCENARIO=${fire_scenario}
        -DTRACE_FILE=${WORK_DIR}/server.trace -DPORT_FILE=${WORK_DIR}/server.port
        -DTLS_CERT=${TLS_CERT} -DTLS_KEY=${TLS_KEY}
        -DFIRE_REPORT=${WORK_DIR}/fire.report -DPRODUCTION_READY=${WORK_DIR}/production.ready
        -DASPECT_IDENTITY=${ASPECT_IDENTITY}
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_server_launch.cmake
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DSERVER_READY_FILE=${WORK_DIR}/production.ready
        -DCLIENT_ASPECT_IDENTITY=${ASPECT_IDENTITY}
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

if(LETHAL)
    string(REGEX MATCH
        "event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=[0-9]+ applied=([1-9][0-9]*) rebased=0 acks=([1-9][0-9]*) need_full=0 errors=0 entities=[0-9]+ projectile_spawned=16 projectile_retired=16 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=1 projectile_initializations=1 projectile_rebaselines=0 combat_shots=16 combat_damage_events=15 combat_death_events=1 combat_revive_events=0 combat_duplicates=0 combat_event_highwater=63 combat_target=4294967298 combat_health_level=1 combat_health=-5 combat_dead=1 combat_health_valid=1 aspect_initializations=1 aspect_applied_packets=[1-9][0-9]* aspect_rejected_packets=0 aspect_drained_packets=[1-9][0-9]* aspect_duplicate_fragments=[0-9]+ aspect_pending_bytes=0 aspect_pending_completions=0 aspect_target=4294967298 aspect_record_epoch=[1-9][0-9]* aspect_observed_sequence=[1-9][0-9]* aspect_health=-5 aspect_flags=1 aspect_health_valid=1 combat_health_sequence=[1-9][0-9]* combat_aspect_converged=1 combat_aspect_convergences=15"
        production_stats "${production_trace}")
elseif(INFLIGHT)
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
if(ASPECT_IDENTITY)
    set(expected_aspect_identities
        "aspect_source_identity=1 aspect_target_identity=2 fire_repeats=0 fire_backpressure=0\n")
else()
    set(expected_aspect_identities
        "aspect_source_identity=0 aspect_target_identity=0 fire_repeats=0 fire_backpressure=0\n")
endif()
string(REGEX MATCH "event=network_client_stats[^\n]*\n"
    production_stats_line "${production_trace}")
string(FIND "${production_stats_line}" "${production_stats}" production_stats_at)
string(FIND "${production_stats_line}" "${expected_aspect_identities}" aspect_identities_at)
if("${production_stats_line}" STREQUAL "" OR production_stats_at LESS 0 OR
   aspect_identities_at LESS 0)
    message(FATAL_ERROR
        "incorrect production Aspect identities: ${expected_aspect_identities}\n${production_trace}")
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
if(LETHAL)
    set(expected_aspect_sequences
        "aspect_observed_sequence=([1-9][0-9]*) aspect_health=-5 aspect_flags=1 aspect_health_valid=1 combat_health_sequence=([1-9][0-9]*)")
else()
    set(expected_aspect_sequences
        "aspect_observed_sequence=([1-9][0-9]*) aspect_health=93 aspect_flags=0 aspect_health_valid=1 combat_health_sequence=([1-9][0-9]*)")
endif()
string(REGEX MATCH "${expected_aspect_sequences}" aspect_sequences "${production_stats}")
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
if(LETHAL)
    set(expected_final_convergence
        "event=network_client_combat_convergence level=1 combat_health=-5 combat_sequence=[1-9][0-9]* aspect_health=-5 aspect_sequence=[1-9][0-9]* converged=1\n")
else()
    set(expected_final_convergence
        "event=network_client_combat_convergence level=${expected_convergence_level} combat_health=93 combat_sequence=[1-9][0-9]* aspect_health=93 aspect_sequence=[1-9][0-9]* converged=1\n")
endif()
string(REGEX MATCH "${expected_final_convergence}" final_convergence "${production_trace}")
if("${final_convergence}" STREQUAL "")
    message(FATAL_ERROR "production receiver lacks its final-level convergence edge\n${production_trace}")
endif()
if(LETHAL)
    validate_lethal_convergence_arithmetic("${production_trace}" convergence_arithmetic_valid)
    if(NOT convergence_arithmetic_valid)
        message(FATAL_ERROR
            "production receiver violates 14 ordinary + one coalesced lethal convergence arithmetic\n${production_trace}")
    endif()

    set(validator_damage_line
        "COREAPPTRACE version=1 event=network_client_combat kind=damage event_id=59 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=0 valid=1")
    set(validator_death_line
        "COREAPPTRACE version=1 event=network_client_combat kind=death event_id=60 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=1 valid=1")
    set(validator_aspect_line
        "COREAPPTRACE version=1 event=network_client_aspect target=4294967298 epoch=999 sequence=999999 health=2 flags=0 valid=1 converged=0\n")
    string(REPLACE "${validator_death_line}"
        "${validator_aspect_line}${validator_death_line}"
        validator_intervening_aspect "${production_trace}")
    if("${validator_intervening_aspect}" STREQUAL "${production_trace}")
        message(FATAL_ERROR "LETHAL validator intervening-Aspect setup failed")
    endif()
    validate_lethal_convergence_arithmetic("${validator_intervening_aspect}"
        validator_intervening_valid)
    if(validator_intervening_valid)
        message(FATAL_ERROR
            "LETHAL validator accepted a target Aspect between DAMAGE 59 and DEATH 60")
    endif()

    string(REGEX MATCH
        "COREAPPTRACE version=1 event=network_client_combat_convergence[^\n]*converged=1\n"
        validator_first_edge "${production_trace}")
    if("${validator_first_edge}" STREQUAL "")
        message(FATAL_ERROR "LETHAL validator pre-59 setup lacks an ordinary edge")
    endif()
    string(FIND "${production_trace}" "${validator_first_edge}" validator_first_edge_at)
    string(FIND "${production_trace}" "${validator_damage_line}" validator_damage_at)
    string(LENGTH "${validator_first_edge}" validator_first_edge_length)
    if(validator_first_edge_at LESS 0 OR validator_first_edge_at GREATER_EQUAL validator_damage_at)
        message(FATAL_ERROR "LETHAL validator pre-59 relocation setup failed")
    endif()
    string(SUBSTRING "${production_trace}" 0 ${validator_first_edge_at}
        validator_before_first_edge)
    math(EXPR validator_after_first_edge_at
        "${validator_first_edge_at}+${validator_first_edge_length}")
    string(SUBSTRING "${production_trace}" ${validator_after_first_edge_at} -1
        validator_after_first_edge)
    set(validator_moved_pre_damage_edge
        "${validator_before_first_edge}${validator_after_first_edge}${validator_first_edge}")
    if("${validator_moved_pre_damage_edge}" STREQUAL "${production_trace}")
        message(FATAL_ERROR "LETHAL validator pre-59 relocation did not change the trace")
    endif()
    validate_lethal_convergence_arithmetic("${validator_moved_pre_damage_edge}"
        validator_pre_count_valid)
    if(validator_pre_count_valid)
        message(FATAL_ERROR
            "LETHAL validator accepted 13 pre-59 edges with the total still at 15")
    endif()
    message(STATUS
        "LETHAL convergence validator negative coverage passed (validator-only, not production evidence)")
    set(expected_events
        "event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1"
        "event=network_client_combat kind=shot event_id=2 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0"
        "event=network_client_combat kind=damage event_id=3 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1"
        "event=network_client_projectile kind=retire event_id=4 projectile=1 level=1 active=0"
        "event=network_client_combat kind=damage event_id=59 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=0 valid=1"
        "event=network_client_combat kind=death event_id=60 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=1 valid=1"
        "event=network_client_projectile kind=retire event_id=61 projectile=15 level=1 active=0"
        "event=network_client_projectile kind=spawn event_id=62 projectile=16 level=1 active=1"
        "event=network_client_combat kind=shot event_id=63 level=1 transaction=16 source=4294967297 target=0 weapon=1 health=-5 dead=1 valid=1"
        "event=network_client_projectile kind=retire event_id=64 projectile=16 level=1 active=0")
elseif(INFLIGHT)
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

if(LETHAL)
    foreach(kind IN ITEMS shot damage death)
        string(REGEX MATCHALL "event=network_client_combat kind=${kind} "
            combat_kind_lines "${production_trace}")
        list(LENGTH combat_kind_lines combat_kind_count)
        if(kind STREQUAL "shot")
            set(expected_kind_count 16)
        elseif(kind STREQUAL "damage")
            set(expected_kind_count 15)
        else()
            set(expected_kind_count 1)
        endif()
        if(NOT combat_kind_count EQUAL expected_kind_count)
            message(FATAL_ERROR
                "production receiver expected ${expected_kind_count} ${kind} events, got ${combat_kind_count}\n${production_trace}")
        endif()
    endforeach()
    foreach(kind IN ITEMS spawn retire)
        string(REGEX MATCHALL "event=network_client_projectile kind=${kind} "
            projectile_kind_lines "${production_trace}")
        list(LENGTH projectile_kind_lines projectile_kind_count)
        if(NOT projectile_kind_count EQUAL 16)
            message(FATAL_ERROR
                "production receiver expected 16 projectile ${kind} events, got ${projectile_kind_count}\n${production_trace}")
        endif()
    endforeach()
    set(death_event
        "event=network_client_combat kind=death event_id=60 level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=1 valid=1")
    string(FIND "${production_trace}" "${death_event}" death_event_at)
    string(LENGTH "${death_event}" death_event_length)
    math(EXPR death_tail_at "${death_event_at}+${death_event_length}")
    string(SUBSTRING "${production_trace}" ${death_tail_at} -1 death_tail)
    if(death_event_at LESS 0 OR death_tail MATCHES "event=network_client_combat kind=(damage|death) ")
        message(FATAL_ERROR
            "production receiver emitted damage/death after event 60\n${production_trace}")
    endif()
endif()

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

if(LETHAL)
    if(NOT fire_report MATCHES
       "fire_only session=2 fire_sent=16 closed=1 protocol_errors=0 launcher_eof=1(\n|$)")
        message(FATAL_ERROR "fire-only endpoint has incorrect final report\n${fire_report}")
    endif()
elseif(RELOAD OR INFLIGHT)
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
if(LETHAL)
    set(expected_combat_stats
        "event=network_combat_stats accepted=16 rejected=0 duplicates=0 events_sent=64 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=16 projectile_impacts=16 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=64 projectile_send_failed=0")
elseif(INFLIGHT)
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
